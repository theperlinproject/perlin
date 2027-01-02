#include "client/ui/StartupScreen.hpp"
#include "util/AndroidPerformance.hpp"
#include "util/BuildTitle.hpp"
#include "util/Platform.hpp"
#include <algorithm>
#include "client/platform/sdl/SdlAppPlatform.hpp"
#include "client/platform/WindowSize.hpp"
#include "client/platform/sdl/DesktopEntry.hpp"
#include "client/platform/sdl/CursorCapturePolicy.hpp"
#include "client/platform/sdl/StartupWindowPolicy.hpp"
#ifdef PERLIN_UWP
#include "client/platform/sdl/UwpInputPolicy.hpp"
#endif
#include "client/systems/renderer/gpu/context/RenderContextRhi.hpp"
#include "client/systems/renderer/gpu/device/GpuCore.hpp"
#include "client/systems/renderer/gpu/device/SafeMode.hpp"
#include "client/systems/input/Input.hpp"
#include "client/systems/bindings/Keys.hpp"
#include "client/systems/bindings/KeyMapping.hpp"

#include <SDL3/SDL.h>
#if defined(__ANDROID__)
#include <jni.h>
#include <android/native_window.h>
#endif

#ifdef _WIN32
#include <windows.h>
#ifdef PERLIN_UWP
#include <winrt/Windows.Foundation.h>
#include <winrt/Windows.Graphics.Display.h>
#include <winrt/Windows.System.Profile.h>
#include <winrt/Windows.UI.Core.h>
#endif
#endif

#include <atomic>
#include <chrono>
#include <cmath>
#include <cstdio>
#include "util/Env.hpp"
#include "util/GamePerformance.hpp"
#include <filesystem>
#include "util/Paths.hpp"
#include "util/Resources.hpp"
#include "util/ResourcePaths.hpp"
#include "client/systems/resources/TextureLoader.hpp"
#include <iterator>
#include <cstdlib>
#include <memory>
#include <iostream>
#include <thread>
#include "util/Log.hpp"
#ifdef PERLIN_MOBILE
#include "client/platform/sdl/MobileImport.hpp"
#endif
#include "util/FileIo.hpp"
#ifdef PERLIN_IOS
#include "client/platform/ios/DocumentPicker.hpp"
#endif

#ifdef __EMSCRIPTEN__
#include <emscripten.h>
#include <emscripten/html5.h>
#include <miniz.h>
#endif

namespace {
    void ApplyWindowIcon(SDL_Window* window) {
#if !defined(PERLIN_MOBILE) && !defined(__EMSCRIPTEN__)
        std::string png;
        perlin::Texture icon;
        if (!window || !perlin::resources::Read(perlin::resources::path::kAppIcon, png) ||
            !perlin::LoadTextureMemory(reinterpret_cast<const unsigned char*>(png.data()), png.size(),
                                       icon) ||
            icon.width <= 0 || icon.height <= 0)
            return;
        if (SDL_Surface* surface = SDL_CreateSurfaceFrom(icon.width, icon.height, SDL_PIXELFORMAT_RGBA32,
                                                         icon.pixels.data(), icon.width * 4)) {
            SDL_SetWindowIcon(window, surface);
            SDL_DestroySurface(surface);
        }
#else
        (void)window;
#endif
    }

}

#ifdef __EMSCRIPTEN__

// clang-format off
EM_JS(void, perlin_js_viewport, (int* result), {
    var dimensions;
    if (Module['perlinCanvasViewport']) dimensions = Module['perlinCanvasViewport']();
    else {
        var rect = Module.canvas.getBoundingClientRect(), dpr = window.devicePixelRatio || 1;
        dimensions = [Math.round(rect.width), Math.round(rect.height), Math.round(rect.width*dpr), Math.round(rect.height*dpr)];
    }
    var i = result >> 2;
    for (var n = 0; n < 4; ++n) HEAP32[i+n] = Math.max(0, dimensions[n]);
});
// clang-format on

#endif
std::unique_ptr<perlin::RenderContext> AppPlatform_SDL::CreateRenderContext() {
    return std::make_unique<perlin::RenderContext_rhi>();
}

#ifdef SDL_PLATFORM_ANDROID
void AppPlatform_SDL::RetainAndroidWindow(void* handle) {
    std::lock_guard lock(androidWindowMutex);
    if (androidWindow.get() == handle)
        return;
    if (handle)
        ANativeWindow_acquire(static_cast<ANativeWindow*>(handle));
    androidWindow = std::shared_ptr<void>(handle, [](void* p) {
        if (p)
            ANativeWindow_release(static_cast<ANativeWindow*>(p));
    });
}
#endif

perlin::NativeWindowInfo AppPlatform_SDL::GetNativeWindowInfo() {
#ifdef SDL_PLATFORM_ANDROID
    std::lock_guard lock(androidWindowMutex);
    if (!androidSurface.Ready())
        return {};
    return {androidWindow.get(), native.display, native.wayland, androidWindow};
#else
    return native;
#endif
}

bool AppPlatform_SDL::TakeSurfaceChanged() {
#ifdef SDL_PLATFORM_ANDROID
    const bool replaced = androidSurface.TakeChanged();
    return surfaceChanged.exchange(false) || replaced;
#else
    return surfaceChanged.exchange(false);
#endif
}

void AppPlatform_SDL::GetFramebufferSize(int& width, int& height) {
    const auto pixels = FramebufferExtent();
    width = pixels.width;
    height = pixels.height;
#if defined(SDL_PLATFORM_WIN32) && !defined(PERLIN_UWP)
    // SDL's last resize event can precede the native render child's resize. Use the extent
    // of the HWND the swapchain actually presents to (not the outer window bounds).
    if (native.window && !WindowMinimized()) {
        RECT rect{};
        if (GetClientRect(static_cast<HWND>(native.window), &rect) && rect.right > 0 && rect.bottom > 0) {
            width = rect.right;
            height = rect.bottom;
        }
    }
#endif
}

void AppPlatform_SDL::SetTitle(const std::string& title) {
    if (args.headless)
        return;
    std::lock_guard lock(titleMutex);
    pendingTitle = title;
    titleDirty = true;
}

bool AppPlatform_SDL::WindowFocused() const {
#ifdef PERLIN_UWP
    return !backgrounded.load() && uwpFocused.load();
#elif defined(PERLIN_MOBILE)
    return mobileFocused.load() && !WindowMinimized();
#elif defined(SDL_PLATFORM_WIN32)
    const auto state = desktopWindowState.load(std::memory_order_acquire);
    return (state & (Visible | Focused | Minimized)) == (Visible | Focused);
#else
    return window && (SDL_GetWindowFlags(window) & SDL_WINDOW_INPUT_FOCUS) != 0;
#endif
}

bool AppPlatform_SDL::WindowMinimized() const {
#ifdef PERLIN_UWP
    return backgrounded.load() || uwpMinimized.load();
#elif defined(SDL_PLATFORM_ANDROID)
    return !args.headless && (!androidSurface.Ready() || !FramebufferExtent().Valid());
#elif defined(PERLIN_IOS)
    return !args.headless && (backgrounded.load() || mobileMinimized.load() || !FramebufferExtent().Valid());
#elif defined(SDL_PLATFORM_WIN32)
    if (args.hidden || args.headless)
        return false;
    const auto state = desktopWindowState.load(std::memory_order_acquire);
    return (state & (Visible | Minimized)) != Visible;
#else
    return window && (SDL_GetWindowFlags(window) & SDL_WINDOW_MINIMIZED) != 0;
#endif
}

double AppPlatform_SDL::DisplayRefreshHz() {
    return refreshHz.load(std::memory_order_relaxed);
}

namespace {
    // --size, else PERLIN_WINDOW_SIZE, else 1280x720.
    perlin::WindowSize StartSize(const perlin::LaunchArgs& args) {
        if (args.width > 0 && args.height > 0)
            return {args.width, args.height};
        if (const char* env = PERLIN_ENV("PERLIN_WINDOW_SIZE")) {
            const perlin::WindowSize size = perlin::ParseWindowSize(env);
            if (size.Valid())
                return size;
        }
        return {1280, 720};
    }
}

void AppPlatform_SDL::ReleaseStartupSurface() {
#if !defined(PERLIN_MOBILE) && !defined(PERLIN_UWP) && !defined(__EMSCRIPTEN__)
    if (window && SDL_WindowHasSurface(window))
        SDL_DestroyWindowSurface(window);
#endif
}

void AppPlatform_SDL::StartupProgress(perlin::ui::StartupStage stage) {
#if !defined(PERLIN_MOBILE) && !defined(PERLIN_UWP) && !defined(__EMSCRIPTEN__)
    if (!window || args.hidden || args.headless)
        return;
    // Use native software framebuffers only. Creating an SDL renderer here
    // can replace the native surface expected by Conduit.
    const char* driver = SDL_GetCurrentVideoDriver();
    if (!driver || (SDL_strcmp(driver, "windows") && SDL_strcmp(driver, "x11")))
        return;
    const char* hint = SDL_GetHint(SDL_HINT_FRAMEBUFFER_ACCELERATION);
    const std::string previous = hint ? hint : "";
    if (!SDL_SetHint(SDL_HINT_FRAMEBUFFER_ACCELERATION, "0")) {
        if (stage == perlin::ui::StartupStage::Window)
            perlin::Log("ui", "software splash unavailable, waiting for GPU");
        return;
    }
    SDL_Surface* target = SDL_GetWindowSurface(window);
    if (previous.empty())
        SDL_ResetHint(SDL_HINT_FRAMEBUFFER_ACCELERATION);
    else
        SDL_SetHint(SDL_HINT_FRAMEBUFFER_ACCELERATION, previous.c_str());
    if (!target) {
        perlin::Log("ui", "startup surface unavailable: {}", SDL_GetError());
        return;
    }
    const auto paint = [&](perlin::ui::StartupRect r, uint32_t top, uint32_t bottom) {
        SDL_Rect rect{r.x, r.y, r.w, r.h};
        if (top == bottom) {
            SDL_FillSurfaceRect(target, &rect,
                                SDL_MapSurfaceRGB(target, Uint8(top >> 16), Uint8(top >> 8), Uint8(top)));
            return;
        }
        rect.h = 1;
        const int span = std::max(1, r.h - 1);
        for (int i = 0; i < r.h; ++i) {
            const auto channel = [&](int shift) {
                const int a = (top >> shift) & 255, b = (bottom >> shift) & 255;
                return Uint8((a * (span - i) + b * i + span / 2) / span);
            };
            rect.y = r.y + i;
            SDL_FillSurfaceRect(target, &rect,
                                SDL_MapSurfaceRGB(target, channel(16), channel(8), channel(0)));
        }
    };
    perlin::ui::StartupScreen(target->w, target->h, stage, paint);
    if (!SDL_UpdateWindowSurface(window))
        perlin::Log("ui", "startup surface update failed: {}", SDL_GetError());
    else if (stage == perlin::ui::StartupStage::Window)
        perlin::Log("ui", "native splash presented on {}", driver);
    SDL_PumpEvents();
#else
    (void)stage;
#endif
}

bool AppPlatform_SDL::Initialize() {
    if (args.headless) {
        // The offscreen target has no window to follow: its extent is fixed for the whole run.
        const perlin::WindowSize size = StartSize(args);
        windowMetrics = {{size.width, size.height}, {size.width, size.height}, 1.0f};
        framebuffer.store(perlin::display::Pack({size.width, size.height}), std::memory_order_release);
        // No SDL video subsystem, native window or display server.
        if (!SDL_Init(SDL_INIT_EVENTS)) {
            perlin::Log("sdl", "headless SDL_Init failed: {}", SDL_GetError());
            return false;
        }
        perlin::Log("sdl", "headless: no native window; using a {}x{} offscreen render target", size.width,
                    size.height);
        native = {};
        game = createApplication(args);
        if (!game || !game->Initialize(this))
            return false;
        if (args.controlPort)
            SetCursorCaptured(true);
        return true;
    }
#ifdef __EMSCRIPTEN__
    SDL_SetHint(SDL_HINT_EMSCRIPTEN_ASYNCIFY, "0");
    perlin::Log("web", "engine presentation bridge v3");
#endif
#ifdef PERLIN_MOBILE
    touchMode = true;
    SDL_SetHint(SDL_HINT_ORIENTATIONS, "LandscapeLeft LandscapeRight");
#endif
#ifdef SDL_PLATFORM_ANDROID
    SDL_SetHint(SDL_HINT_ANDROID_TRAP_BACK_BUTTON, "1");
    // Native device-code polling and main-thread callbacks must keep running
    // when the system browser backgrounds the SDL activity.
    SDL_SetHint(SDL_HINT_ANDROID_BLOCK_ON_PAUSE, "0");
#endif
#ifdef PERLIN_IOS
    SDL_SetHint(SDL_HINT_IOS_HIDE_HOME_INDICATOR, "2");
#endif
    SDL_SetHint(SDL_HINT_TOUCH_MOUSE_EVENTS, "0");
    SDL_SetHint(SDL_HINT_MOUSE_TOUCH_EVENTS, "0");
#ifdef PERLIN_UWP
    // Use the same unscaled relative motion convention as desktop mouselook.
    SDL_SetHint(SDL_HINT_MOUSE_RELATIVE_SYSTEM_SCALE, "0");
    // The Xbox fork already consumes system BackRequested, while we
    // receive controller B via SDL_GAMEPAD_BUTTON events.
    SDL_SetHint(SDL_HINT_WINRT_HANDLE_BACK_BUTTON, "1");
    SDL_SetHint(SDL_HINT_ENABLE_SCREEN_KEYBOARD, "auto");
#endif
    if (const char* t = std::getenv("PERLIN_TOUCH"))
        touchMode = touchMode || std::atoi(t) != 0;
    SDL_SetAppMetadata("Perlin", nullptr, "io.perlin.client");
    SDL_SetAppMetadataProperty(SDL_PROP_APP_METADATA_TYPE_STRING, "game");
    if (!SDL_Init(SDL_INIT_VIDEO | SDL_INIT_EVENTS | SDL_INIT_GAMEPAD)) {
        perlin::Log("sdl", "SDL_Init failed: {}", SDL_GetError());
        return false;
    }
#ifdef PERLIN_MOBILE
    virtualPointer = true;
#endif
#ifdef __EMSCRIPTEN__

    virtualPointer = true;
#endif
#ifdef SDL_PLATFORM_ANDROID

    tvMode = SDL_IsTV();
    if (tvMode || SDL_IsChromebook() || SDL_IsDeXMode()) {
        touchMode = false;
        perlin::Log("sdl", "{}: mouse, keyboard and controller first",
                    tvMode ? "TV" : "desktop-class Android");
    }
#endif

#ifdef PERLIN_UWP
    virtualPointer = true;
    tvMode = true;
    touchMode = false;
#endif
    perlin::Log("window", "launch mode: hidden={} headless={}", args.hidden, args.headless);
    SDL_PropertiesID props = SDL_CreateProperties();
    const std::string windowTitle =
        perlin::build::WindowTitle(PERLIN_VERSION, PERLIN_BUILD_CHANNEL, PERLIN_TITLE_COMMIT);
    SDL_SetStringProperty(props, SDL_PROP_WINDOW_CREATE_TITLE_STRING, windowTitle.c_str());
    const perlin::WindowSize startSize = StartSize(args);
    int startW = startSize.width, startH = startSize.height;
#ifdef __EMSCRIPTEN__
    // The HTML shell owns the CSS extent. Do not enter SDL fill-document
    // mode, which reparents overlays and takes control of backing size.
    int initialViewport[4]{};
    perlin_js_viewport(initialViewport);
    if (initialViewport[0] > 0 && initialViewport[1] > 0) {
        startW = initialViewport[0];
        startH = initialViewport[1];
    }
#endif
    SDL_SetNumberProperty(props, SDL_PROP_WINDOW_CREATE_WIDTH_NUMBER, startW);
    SDL_SetNumberProperty(props, SDL_PROP_WINDOW_CREATE_HEIGHT_NUMBER, startH);
    SDL_SetBooleanProperty(props, SDL_PROP_WINDOW_CREATE_RESIZABLE_BOOLEAN, true);
    SDL_SetBooleanProperty(props, SDL_PROP_WINDOW_CREATE_HIDDEN_BOOLEAN, args.hidden);
    SDL_SetBooleanProperty(props, SDL_PROP_WINDOW_CREATE_HIGH_PIXEL_DENSITY_BOOLEAN, true);
#if defined(PERLIN_MOBILE) || defined(PERLIN_UWP)
    SDL_SetBooleanProperty(props, SDL_PROP_WINDOW_CREATE_FULLSCREEN_BOOLEAN, true);
#endif
#ifdef SDL_PLATFORM_APPLE
    SDL_SetBooleanProperty(props, SDL_PROP_WINDOW_CREATE_METAL_BOOLEAN, true);
#endif
    window = SDL_CreateWindowWithProperties(props);
    SDL_DestroyProperties(props);
    if (!window) {
        perlin::Log("sdl", "window creation failed: {}", SDL_GetError());
        return false;
    }
#if defined(SDL_PLATFORM_WIN32) && !defined(PERLIN_UWP)
    EnsureStartupWindowVisible("created", true);
#endif
    StartupProgress(perlin::ui::StartupStage::Window);
    ApplyWindowIcon(window);
    perlin::gpu::CrashDiagnostics() =
        perlin::gpu::CountedResets(perlin::paths::DataDir()) > 0 || SDL_getenv("PERLIN_GPU_DIAG") != nullptr;
    perlin::gpu::GpuLostHandler() = [] {
        perlin::gpu::RecordReset(perlin::paths::DataDir());
        SDL_ShowSimpleMessageBox(
            SDL_MESSAGEBOX_ERROR, "Perlin",
            "Perlin lost access to the graphics device.\nPerlin will close. The next launch uses "
            "safer rendering settings automatically.",
            nullptr);
    };
#if defined(SDL_PLATFORM_WIN32) && !defined(PERLIN_UWP)
    if (HWND hwnd = static_cast<HWND>(SDL_GetPointerProperty(SDL_GetWindowProperties(window),
                                                             SDL_PROP_WINDOW_WIN32_HWND_POINTER, nullptr))) {
        using SetAttribute = HRESULT(WINAPI*)(HWND, DWORD, LPCVOID, DWORD);
        if (HMODULE dwm = LoadLibraryW(L"dwmapi.dll")) {
            if (auto set = reinterpret_cast<SetAttribute>(
                    reinterpret_cast<void*>(GetProcAddress(dwm, "DwmSetWindowAttribute")))) {
                const BOOL dark = TRUE;
                if (FAILED(set(hwnd, 20, &dark, sizeof dark)))
                    set(hwnd, 19, &dark, sizeof dark);
                const COLORREF caption = RGB(24, 24, 27);
                set(hwnd, 35, &caption, sizeof caption);
            }
        }
        if (HDC dc = GetDC(hwnd)) {
            RECT r{};
            GetClientRect(hwnd, &r);
            HBRUSH brush = CreateSolidBrush(RGB(19, 20, 22));
            FillRect(dc, &r, brush);
            DeleteObject(brush);
            ReleaseDC(hwnd, dc);
        }
    }
#endif
    perlin::platform::RegisterDesktopEntry();

    SDL_PropertiesID wp = SDL_GetWindowProperties(window);
    const char* driver = SDL_GetCurrentVideoDriver();
    std::string drv = driver ? driver : "";
#if defined(SDL_PLATFORM_EMSCRIPTEN)
    native.window = const_cast<char*>("#canvas");
#elif defined(PERLIN_UWP)
    native.window = SDL_GetPointerProperty(wp, SDL_PROP_WINDOW_WINRT_WINDOW_POINTER, nullptr);
#elif defined(SDL_PLATFORM_WIN32)
    native.window = SDL_GetPointerProperty(wp, SDL_PROP_WINDOW_WIN32_HWND_POINTER, nullptr);
#elif defined(SDL_PLATFORM_APPLE)

    metalView = SDL_Metal_CreateView(window);
    native.window = metalView ? SDL_Metal_GetLayer(static_cast<SDL_MetalView>(metalView)) : nullptr;
#elif defined(SDL_PLATFORM_ANDROID)
    // The render thread waits for the event pump to publish the first drawable.
    androidSurface.Initialize(nullptr);
#else
    if (drv == "wayland") {
        native.wayland = true;
        native.display = SDL_GetPointerProperty(wp, SDL_PROP_WINDOW_WAYLAND_DISPLAY_POINTER, nullptr);
        native.window = SDL_GetPointerProperty(wp, SDL_PROP_WINDOW_WAYLAND_SURFACE_POINTER, nullptr);
    } else {
        native.display = SDL_GetPointerProperty(wp, SDL_PROP_WINDOW_X11_DISPLAY_POINTER, nullptr);
        native.window = reinterpret_cast<void*>(
            (uintptr_t)SDL_GetNumberProperty(wp, SDL_PROP_WINDOW_X11_WINDOW_NUMBER, 0));
    }
#endif
#ifndef SDL_PLATFORM_ANDROID
    if (!native.window) {
        perlin::Log("sdl", "no native window handle for video driver '{}'", drv);
        return false;
    }
#endif
    perlin::Log("sdl", "video driver: {}", drv);
#ifdef PERLIN_MOBILE
    framebuffer = 0;
#endif

#ifdef PERLIN_UWP
    DetectUwpDisplay();
    if (!args.hidden && !SDL_ShowWindow(window))
        perlin::Log("uwp", "SDL_ShowWindow failed: {}", SDL_GetError());
    SDL_PumpEvents();
    SyncUwpWindowState();
    SyncWindowMetrics(true);
    const auto pixels = FramebufferExtent();
    perlin::Log("uwp", "window ready: {}x{} flags={} native={}", pixels.width, pixels.height,
                static_cast<uint64_t>(SDL_GetWindowFlags(window)), native.window);
#else
    SyncWindowMetrics(true);
#if !defined(PERLIN_MOBILE) && !defined(__EMSCRIPTEN__)
    SyncDesktopFullscreen();
#endif
#endif
    game = createApplication(args);
    if (!game->Initialize(this))
        return false;
    if (touchMode)
        game->GetInput().SetCaptured(true);
    if (args.hidden && args.controlPort)
        SetCursorCaptured(true);
#ifndef __EMSCRIPTEN__
#if !defined(SDL_PLATFORM_WIN32) || defined(PERLIN_UWP)
    if (!args.hidden)
        SDL_RaiseWindow(window);
#endif
#ifdef PERLIN_UWP
    if (!args.hidden)
        SyncUwpCursor();
#endif
#endif
    return true;
}

#if defined(SDL_PLATFORM_WIN32) && !defined(PERLIN_UWP)
void AppPlatform_SDL::SyncDesktopWindowState(const char* stage) {
    if (!window || !SDL_IsMainThread())
        return;
    const auto flags = SDL_GetWindowFlags(window);
    const HWND hwnd = static_cast<HWND>(
        SDL_GetPointerProperty(SDL_GetWindowProperties(window), SDL_PROP_WINDOW_WIN32_HWND_POINTER, nullptr));
    const bool visible = hwnd && IsWindowVisible(hwnd);
    const bool minimized = hwnd && IsIconic(hwnd);
    const bool focused = (flags & SDL_WINDOW_INPUT_FOCUS) != 0;
    const uint32_t state = (visible ? Visible : 0u) | (focused ? Focused : 0u) | (minimized ? Minimized : 0u);
    const auto previous = desktopWindowState.exchange(state, std::memory_order_acq_rel);
    if (stage || ((previous ^ state) & (Visible | Minimized))) {
        RECT bounds{};
        if (hwnd)
            GetWindowRect(hwnd, &bounds);
        perlin::Log("window",
                    "{} hwnd={} visible={} minimized={} focused={} flags={} bounds=({}, {})-({}, {})",
                    stage ? stage : "state changed", hwnd, visible, minimized, focused,
                    static_cast<uint64_t>(flags), bounds.left, bounds.top, bounds.right, bounds.bottom);
    }
}

void AppPlatform_SDL::EnsureStartupWindowVisible(const char* stage, bool firstAttempt) {
    if (!window || !SDL_IsMainThread())
        return;
    const HWND hwnd = static_cast<HWND>(
        SDL_GetPointerProperty(SDL_GetWindowProperties(window), SDL_PROP_WINDOW_WIN32_HWND_POINTER, nullptr));
    if (!hwnd) {
        perlin::Log("window", "{}: no native HWND", stage);
        return;
    }
    using namespace perlin::display;
    const StartupWindowObservation state{IsWindowVisible(hwnd) != FALSE, IsIconic(hwnd) != FALSE,
                                         MonitorFromWindow(hwnd, MONITOR_DEFAULTTONULL) != nullptr};
    const auto plan = PlanStartupWindow(args.hidden, args.headless, startupWindowShown, firstAttempt, state);
    if (plan.restore && !SDL_RestoreWindow(window))
        perlin::Log("window", "SDL_RestoreWindow failed: {}", SDL_GetError());
    if (plan.center && !SDL_SetWindowPosition(window, SDL_WINDOWPOS_CENTERED, SDL_WINDOWPOS_CENTERED))
        perlin::Log("window", "SDL_SetWindowPosition failed: {}", SDL_GetError());
    if (plan.show && !SDL_ShowWindow(window))
        perlin::Log("window", "SDL_ShowWindow failed: {}", SDL_GetError());
    if (plan.show || plan.restore || plan.center) {
        // SDL can already consider a window shown even when the native show
        // command inherited from the launcher left the HWND hidden.
        if (IsIconic(hwnd))
            ShowWindow(hwnd, SW_RESTORE);
        if (!IsWindowVisible(hwnd) &&
            !SetWindowPos(hwnd, nullptr, 0, 0, 0, 0,
                          SWP_SHOWWINDOW | SWP_NOACTIVATE | SWP_NOMOVE | SWP_NOSIZE | SWP_NOZORDER))
            perlin::Log("window", "native show failed: {}", GetLastError());
        if (firstAttempt && IsWindowVisible(hwnd) && !IsIconic(hwnd) && !SDL_RaiseWindow(window))
            perlin::Log("window", "SDL_RaiseWindow failed: {}", SDL_GetError());
        SDL_PumpEvents();
    }
    const bool shown =
        IsWindowVisible(hwnd) && !IsIconic(hwnd) && MonitorFromWindow(hwnd, MONITOR_DEFAULTTONULL) != nullptr;
    startupWindowShown |= shown;
    SyncDesktopWindowState(stage);
    if (!args.hidden && !args.headless && !shown && !IsIconic(hwnd))
        perlin::Log("window", "{}: interactive window is not visible on a display", stage);
}
#endif

void AppPlatform_SDL::SyncWindowMetrics(bool force) {
    if (!window || !SDL_IsMainThread())
        return;
    const auto now = std::chrono::steady_clock::now();
    // Window events handle normal resizing immediately; poll for DPI-only
    // changes, delayed native surface resizes and mobile resume as a fallback.
#ifndef __EMSCRIPTEN__
    if (!force && now - metricsChecked < std::chrono::milliseconds(100))
        return;
#endif
    metricsChecked = now;
    SyncDisplayRefresh();
    perlin::display::Metrics next;
    if (!SDL_GetWindowSize(window, &next.logical.width, &next.logical.height) ||
        !SDL_GetWindowSizeInPixels(window, &next.pixels.width, &next.pixels.height)) {
#ifdef PERLIN_MOBILE
        framebuffer = 0;
#endif
        return;
    }
#ifdef __EMSCRIPTEN__
    int viewport[4]{};
    perlin_js_viewport(viewport);
    if (viewport[0] <= 0 || viewport[1] <= 0 || viewport[2] <= 0 || viewport[3] <= 0)
        return;
    // SDL logical size is needed for input. The canvas backing size, not
    // SDL's possibly stale pixel-size event, is the authority for rendering.
    if (next.logical.width != viewport[0] || next.logical.height != viewport[1])
        SDL_SetWindowSize(window, viewport[0], viewport[1]);
    int canvasW = 0, canvasH = 0;
    if (emscripten_get_canvas_element_size("#canvas", &canvasW, &canvasH) != EMSCRIPTEN_RESULT_SUCCESS)
        return;
    if (canvasW != viewport[2] || canvasH != viewport[3]) {
        // Even an equal-size canvas assignment clears its contents. Only
        // resize when needed, before the renderer acquires the next image.
        if (emscripten_set_canvas_element_size("#canvas", viewport[2], viewport[3]) !=
                EMSCRIPTEN_RESULT_SUCCESS ||
            emscripten_get_canvas_element_size("#canvas", &canvasW, &canvasH) != EMSCRIPTEN_RESULT_SUCCESS)
            return;
    }
    if (canvasW <= 0 || canvasH <= 0)
        return;
    next.logical = {viewport[0], viewport[1]};
    next.pixels = {canvasW, canvasH};
    next.contentScale = float(canvasH) / float(viewport[1]);
#else
    next.contentScale = SDL_GetWindowDisplayScale(window);
#endif
    if (!std::isfinite(next.contentScale) || next.contentScale <= 0.0f)
        next.contentScale = 1.0f;
#ifdef PERLIN_UWP
    if (const auto physical = UwpDesktopPixels(); physical.Valid())
        next.pixels = physical;
#elif defined(SDL_PLATFORM_WIN32)
    ResizeRenderSurface();
    RECT rect{};
    if (native.window && !WindowMinimized() && GetClientRect(static_cast<HWND>(native.window), &rect) &&
        rect.right > 0 && rect.bottom > 0)
        next.pixels = {static_cast<int>(rect.right), static_cast<int>(rect.bottom)};
#endif
    if (!next.Valid()) {
#ifdef PERLIN_MOBILE
        framebuffer = 0;
        if (game)
            touch.Cancel(game->GetInput());
#endif
        return;
    }
#if defined(PERLIN_IOS)
    constexpr float pointsPerInch = 163;
#elif defined(PERLIN_MOBILE)
    constexpr float pointsPerInch = 160;
#else
    constexpr float pointsPerInch = 96;
#endif
    touch.SetPixelsPerInch(pointsPerInch * next.contentScale);
#ifdef PERLIN_MOBILE
    SDL_Rect safe{};
    if (SDL_GetWindowSafeArea(window, &safe) && safe.w > 0 && safe.h > 0 && safe.x >= 0 && safe.y >= 0 &&
        safe.x + safe.w <= next.logical.width && safe.y + safe.h <= next.logical.height) {
        const perlin::Input::Insets insets{next.X(safe.x), next.Y(safe.y),
                                           next.X(next.logical.width - safe.x - safe.w),
                                           next.Y(next.logical.height - safe.y - safe.h)};
        touch.SetSafeInsets(insets.left, insets.top, insets.right, insets.bottom);
        if (game)
            game->GetInput().SetSafeInsets(insets);
    }
#endif
    const auto old = windowMetrics;
    if (next == old && game && FramebufferExtent().Valid())
        return;
    windowMetrics = next;
    framebuffer.store(perlin::display::Pack(next.pixels), std::memory_order_release);
    if (next.pixels != old.pixels && pointerShown) {
        pointerX =
            std::clamp(perlin::display::PixelCoordinate(pointerX.load(), old.pixels.width, next.pixels.width),
                       0.0f, static_cast<float>(next.pixels.width - 1));
        pointerY = std::clamp(
            perlin::display::PixelCoordinate(pointerY.load(), old.pixels.height, next.pixels.height), 0.0f,
            static_cast<float>(next.pixels.height - 1));
        if (game)
            game->GetInput().OnMouseMove(pointerX, pointerY);
    }
    if (next != old || !game)
        perlin::Log("display", "logical {}x{}, framebuffer {}x{}, content scale {}, pixel scale {}x{}",
                    next.logical.width, next.logical.height, next.pixels.width, next.pixels.height,
                    next.contentScale, next.X(1.0f), next.Y(1.0f));
}

void AppPlatform_SDL::PumpFrame() {
#ifdef PERLIN_UWP
    SyncUwpCursor();
    SDL_PumpEvents();
    SyncUwpWindowState();
    SyncUwpFullscreen();
    SDL_Event events[64];
    // Do not pump CoreDispatcher on every dequeue. A high-polling mouse
    // should not starve controller sampling or window/keyboard work.
    for (int batch = 0; batch < 16; ++batch) {
        const int count = SDL_PeepEvents(events, 64, SDL_GETEVENT, SDL_EVENT_FIRST, SDL_EVENT_LAST);
        for (int i = 0; i < count; ++i)
            HandleEvent(events[i]);
        if (count < 64 || !isRunning)
            break;
    }
#else
    SyncNativeCursorCapture();
    SDL_Event e;
    while (SDL_PollEvent(&e))
        HandleEvent(e);
#endif
#if defined(SDL_PLATFORM_WIN32) && !defined(PERLIN_UWP)
    if (window && isRunning && !startupWindowChecked) {
        startupWindowChecked = true;
        EnsureStartupWindowVisible("first event pump", false);
    }
    if (window && isRunning && !startupRendererWindowChecked &&
        startupRendererReady.load(std::memory_order_acquire)) {
        startupRendererWindowChecked = true;
        EnsureStartupWindowVisible("renderer ready", false);
    }
    SyncDesktopWindowState();
#endif
#ifdef PERLIN_MOBILE
    if (window) {
        const auto flags = SDL_GetWindowFlags(window);
        mobileFocused = (flags & SDL_WINDOW_INPUT_FOCUS) != 0;
        mobileMinimized = (flags & SDL_WINDOW_MINIMIZED) != 0;
    }
#endif
#ifdef PERLIN_IOS
    if (backgrounded && isRunning) {
        perlin::performance::SetForeground(false);
        if (SDL_WaitEventTimeout(&e, 50))
            HandleEvent(e);
        return;
    }
#endif
    if (args.headless)
        return;
#if !defined(PERLIN_UWP) && !defined(PERLIN_MOBILE) && !defined(__EMSCRIPTEN__)
    SyncDesktopFullscreen();
#endif
#ifdef SDL_PLATFORM_ANDROID
    // SDL clears this property on the Java UI thread before releasing its
    // ANativeWindow. Keep it locked until we hold our own reference.
    const SDL_PropertiesID props = SDL_GetWindowProperties(window);
    if (SDL_LockProperties(props)) {
        void* handle = SDL_GetPointerProperty(props, SDL_PROP_WINDOW_ANDROID_WINDOW_POINTER, nullptr);
        bool locked = true;
        const bool changed = androidSurface.Publish(handle, [this, handle, props, &locked] {
            RetainAndroidWindow(handle);
            SDL_UnlockProperties(props);
            locked = false;
            SyncWindowMetrics(true);
        });
        if (locked)
            SDL_UnlockProperties(props);
        if (changed)
            perlin::Log("sdl", "Android surface ready; rebuilding swapchain");
    } else {
        androidSurface.Publish(nullptr, [] {});
    }
    if (!androidSurface.Ready()) {
        perlin::performance::SetForeground(false);
        return;
    }
#endif
    perlin::performance::SetForeground(!args.hidden && WindowFocused() && !WindowMinimized());
    SyncWindowMetrics();
    exportWindow.Update();
#if defined(PERLIN_UWP) || defined(PERLIN_MOBILE)
    if (WindowFocused() && !WindowMinimized()) {
        PumpGamepad();
    } else
        padLast = {};
#else
    PumpGamepad();
#endif

#if defined(SDL_PLATFORM_WIN32) && !defined(PERLIN_UWP)
    auto pendingSurface = SurfaceRequest::Pending;
    if (surfaceRequest.compare_exchange_strong(pendingSurface, SurfaceRequest::Running)) {
        RenewRenderSurface();
        surfaceRequest.store(SurfaceRequest::Idle);
    }
    if (renderSurface)
        ResizeRenderSurface();
#endif

    {
        std::lock_guard lock(titleMutex);
        if (titleDirty) {
            SDL_SetWindowTitle(window, pendingTitle.c_str());
            titleDirty = false;
        }
    }

    devices.Pump(window, gamepad, game ? &game->GetInput() : nullptr, windowMetrics);
    if (game) {
        perlin::FingerEvent finger;
        while (game->GetInput().TakeFinger(finger))
            ApplyFinger(finger, game->GetInput());
        touch.Update(game->GetInput());
        // A captured mouse always aims at the crosshair, also while a key mapper sends touches.
        game->GetInput().SetTouchInteract(touchMode && !cursorCaptured && touch.TouchInteraction());
    }

    if (game) {
        perlin::Input& in = game->GetInput();
        const bool text = in.TextMode() || devices.WantsText();
        if (text != textActive) {
            textActive = text;
            if (!text)
                ReleasePadClick(in);
#ifdef PERLIN_UWP
            // Keep the most recent screen/gameplay capture request. Ending
            // text entry in a menu must not forcibly grab the physical mouse.
            SyncUwpCursor();
#elif !defined(PERLIN_MOBILE)
            if (!touchMode) {
                if (text)
                    SDL_StartTextInput(window);
                else
                    SDL_StopTextInput(window);
            }
#endif
        }

#ifndef PERLIN_UWP
        ApplyNativeCursorRequest();
#endif
        // A menu opened in the background waits, so the pointer is not pulled out of another window.
        if (WindowFocused() && in.TakeCursorCenter() && !cursorCaptured && !touchMode && !args.hidden) {
#ifdef PERLIN_UWP
            // WinRT does not implement pointer warping. Center only the
            // controller's virtual pointer; keep physical coordinates honest.
            if (in.ActiveDevice() == perlin::InputDevice::Gamepad) {
                const auto pixels = FramebufferExtent();
                pointerX = static_cast<float>(pixels.width) * 0.5f;
                pointerY = static_cast<float>(pixels.height) * 0.5f;
                pointerShown = true;
                in.OnMouseMove(pointerX, pointerY);
            }
#else
            int w = 0, h = 0;
            SDL_GetWindowSize(window, &w, &h);
            SDL_WarpMouseInWindow(window, static_cast<float>(w) * 0.5f, static_cast<float>(h) * 0.5f);
#endif
        }
#if defined(PERLIN_UWP) || defined(PERLIN_MOBILE)
        // Keep hardware text entry enabled in menus and chat; request the
        // screen keyboard only for a focused editable field.
        bool wantText = (in.TextMode() || in.Keyboard()) && WindowFocused() && !WindowMinimized();
#ifdef PERLIN_MOBILE
        const bool wantSoft = wantText && in.Keyboard() &&
                              (touchMode || tvMode || in.ActiveDevice() == perlin::InputDevice::Gamepad);
#ifdef PERLIN_IOS
        // iOS shows its keyboard for any text input unless a real one is attached.
        wantText = wantText && (wantSoft || SDL_HasKeyboard());
        if (const bool bottom = in.TextAtBottom(); bottom != textAtBottom) {
            textAtBottom = bottom;
            const auto size = windowMetrics.logical;
            constexpr int lineHeight = 30;
            const SDL_Rect line{0, std::max(0, size.height - lineHeight), size.width, lineHeight};
            SDL_SetTextInputArea(window, bottom ? &line : nullptr, 0);
        }
#endif
#else
        const bool wantSoft = wantText && in.Keyboard() && in.ActiveDevice() != perlin::InputDevice::Mouse;
#endif
        if (keyboardRequested && (!wantText || wantSoft != softKeyboard)) {
            SDL_StopTextInput(window);
            keyboardRequested = false;
            keyboardShown = false;
        }
        if (wantText && !keyboardRequested) {
            SDL_SetHint(SDL_HINT_ENABLE_SCREEN_KEYBOARD, wantSoft ? "1" : "0");
            keyboardRequested = SDL_StartTextInput(window);
            softKeyboard = wantSoft;
            keyboardShown = keyboardRequested && SDL_ScreenKeyboardShown(window);
        }
        const bool mobileTouchKeyboard =
            perlin::platform::kMobile && touchMode && in.ActiveDevice() == perlin::InputDevice::Touch;
        in.SetKeyboardInset(mobileTouchKeyboard && softKeyboard ? KeyboardInsetFraction() : 0.0f);
#else
        if (touchMode) {
            const bool keyboard = in.Keyboard();
            if (!keyboard) {
                keyboardPending = 0;
                if (keyboardShown) {
                    keyboardShown = false;
                    SDL_StopTextInput(window);
                }
            } else if (keyboardPending > 0 && --keyboardPending == 0) {
                keyboardShown = true;
                SDL_StartTextInput(window);
            }
        }
        in.SetKeyboardInset(0.0f);
#endif
        in.SetScreenKeyboardShown(keyboardShown);
    }

#ifdef PERLIN_UWP
    SyncUwpCursor();
#endif
}

float AppPlatform_SDL::KeyboardInsetFraction() const {
#if defined(__ANDROID__)
    auto* env = static_cast<JNIEnv*>(SDL_GetAndroidJNIEnv());
    if (!env)
        return 0.0f;
    if (env->PushLocalFrame(8) < 0) {
        env->ExceptionClear();
        return 0.0f;
    }
    float fraction = 0.0f;
    auto activity = static_cast<jobject>(SDL_GetAndroidActivity());
    if (activity && !env->ExceptionCheck()) {
        jclass cls = env->GetObjectClass(activity);
        jmethodID method = cls ? env->GetMethodID(cls, "perlinKeyboardHeightFraction", "()F") : nullptr;
        if (method && !env->ExceptionCheck())
            fraction = env->CallFloatMethod(activity, method);
    }
    if (env->ExceptionCheck()) {
        env->ExceptionClear();
        fraction = 0.0f;
    }
    env->PopLocalFrame(nullptr);
    return std::clamp(fraction, 0.0f, 0.9f);
#else
    return 0.0f;
#endif
}

void AppPlatform_SDL::Run() {
    // Events wake SDL immediately. These bound idle touch and controller polling independently of rendering.
#if defined(PERLIN_UWP)
    constexpr int pollMs = 1, minimizedMs = 1; // keeps the CoreWindow dispatcher responsive
#elif defined(SDL_PLATFORM_ANDROID)
    const int pollMs = perlin::platform::LowMemoryAndroid() ? 8 : 2;
    constexpr int minimizedMs = 50;
#elif defined(PERLIN_IOS)
    constexpr int pollMs = 2, minimizedMs = 2;
#else
    constexpr int pollMs = 2, minimizedMs = 50;
#endif
    while (isRunning) {
        PumpFrame();
        // A gaming mouse moves up to 8000 times per second. Every movement turns the view at once, but the
        // window, the cursor and the controllers need a look only once per millisecond.
        const Uint64 nextPump = SDL_GetTicksNS() + SDL_NS_PER_MS;
        SDL_Event e;
        while (isRunning && SDL_WaitEventTimeout(&e, WindowMinimized() ? minimizedMs : pollMs)) {
            HandleEvent(e);
            if (e.type != SDL_EVENT_MOUSE_MOTION || SDL_GetTicksNS() >= nextPump)
                break;
        }
    }
}

void AppPlatform_SDL::Shutdown() {
    exportWindow.Close();
    if (game) {
        game->Shutdown();
        game.reset();
    }
#ifdef SDL_PLATFORM_ANDROID
    RetainAndroidWindow(nullptr);
#endif
    if (metalView) {
        SDL_Metal_DestroyView(static_cast<SDL_MetalView>(metalView));
        metalView = nullptr;
    }
    devices.Close();
    if (gamepad) {
        SDL_CloseGamepad(gamepad);
        gamepad = nullptr;
    }
    if (window) {
#ifdef PERLIN_UWP
        SDL_SetWindowRelativeMouseMode(window, false);
#endif
        SDL_DestroyWindow(window);
        window = nullptr;
    }
    SDL_Quit();
}
