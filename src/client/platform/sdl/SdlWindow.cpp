#include "util/AndroidPerformance.hpp"
#include "util/BuildTitle.hpp"
#include <algorithm>
#include "client/platform/sdl/AppPlatform_SDL.hpp"
#include "client/platform/sdl/DesktopEntry.hpp"
#include "client/platform/sdl/CursorCapturePolicy.hpp"
#ifdef PERLIN_UWP
#include "client/platform/sdl/UwpInputPolicy.hpp"
#endif
#include "client/systems/renderer/gpu/RenderContext_rhi.hpp"
#include "client/systems/renderer/gpu/GpuCore.hpp"
#include "client/systems/renderer/gpu/SafeMode.hpp"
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
#include <fstream>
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

void AppPlatform_SDL::SetFullscreen(bool fullscreen, perlin::display::FullscreenMode mode) {
#if defined(PERLIN_UWP)
    (void)mode;
    uwpFullscreenRequest.store(fullscreen ? 1 : 0, std::memory_order_release);
    if (SDL_IsMainThread())
        SyncUwpFullscreen();
#elif defined(PERLIN_MOBILE) || defined(__EMSCRIPTEN__)
    (void)fullscreen;
    (void)mode;
#else
    if (!window || args.hidden || args.headless)
        return;
    std::lock_guard lock(fullscreenMutex);
    fullscreenRequest = {fullscreen, perlin::display::Normalize(mode)};
    fullscreenPending = true;
#endif
}

bool AppPlatform_SDL::IsFullscreen() const {
#ifdef PERLIN_UWP
    return uwpFullscreen.load(std::memory_order_acquire);
#elif defined(PERLIN_MOBILE) || defined(__EMSCRIPTEN__)
    return false;
#else
    return desktopFullscreen.load(std::memory_order_acquire);
#endif
}

perlin::display::FullscreenModes AppPlatform_SDL::GetFullscreenModes() const {
#if !defined(PERLIN_UWP) && !defined(PERLIN_MOBILE) && !defined(__EMSCRIPTEN__)
    std::lock_guard lock(fullscreenMutex);
    return fullscreenModes;
#else
    return {};
#endif
}

#if !defined(PERLIN_UWP) && !defined(PERLIN_MOBILE) && !defined(__EMSCRIPTEN__)
namespace {
    perlin::display::FullscreenMode DisplayModeKey(const SDL_DisplayMode& mode) {
        const double hz =
            mode.refresh_rate_numerator > 0 && mode.refresh_rate_denominator > 0
                ? static_cast<double>(mode.refresh_rate_numerator) / mode.refresh_rate_denominator
                : mode.refresh_rate;
        return perlin::display::FromDisplayMode(mode.w, mode.h, mode.pixel_density, hz);
    }
}

void AppPlatform_SDL::SyncDesktopFullscreen() {
    if (!window || args.hidden || args.headless || !SDL_IsMainThread())
        return;
    desktopFullscreen.store((SDL_GetWindowFlags(window) & SDL_WINDOW_FULLSCREEN) != 0,
                            std::memory_order_release);
    const SDL_DisplayID display = SDL_GetDisplayForWindow(window);
    const char* driver = SDL_GetCurrentVideoDriver();
    const bool canSelectMode = driver && perlin::display::CanSelectNativeMode(driver);
    const bool displayChanged = display != fullscreenDisplay;
    FullscreenRequest request;
    bool pending;
    {
        std::lock_guard lock(fullscreenMutex);
        pending = fullscreenPending;
        request = fullscreenRequest;
        fullscreenPending = false;
    }
    if (displayChanged || fullscreenModesDirty) {
        fullscreenDisplay = display;
        fullscreenModesDirty = false;
        perlin::display::FullscreenModes next;
        if (display) {
            if (const SDL_DisplayMode* desktop = SDL_GetDesktopDisplayMode(display))
                next.desktop = DisplayModeKey(*desktop);
            if (canSelectMode) {
                int count = 0;
                SDL_DisplayMode** available = SDL_GetFullscreenDisplayModes(display, &count);
                for (int i = 0; available && i < count; ++i)
                    if (available[i])
                        next.modes.push_back(DisplayModeKey(*available[i]));
                SDL_free(available);
            }
        }
        next.Canonicalize();
        std::lock_guard lock(fullscreenMutex);
        fullscreenModes = std::move(next);
    }
    // Re-resolve the saved mode if a fullscreen window moves to another display.
    if (!pending && !(displayChanged && desktopFullscreen.load() && request.fullscreen))
        return;
    if (!request.fullscreen) {
        if (desktopFullscreen.load() && !SDL_SetWindowFullscreen(window, false))
            perlin::Log("sdl", "leave fullscreen failed: {}", SDL_GetError());
    } else {
        const SDL_DisplayMode* chosen = nullptr;
        SDL_DisplayMode** available = nullptr;
        if (display && canSelectMode && request.mode.Valid()) {
            int count = 0;
            available = SDL_GetFullscreenDisplayModes(display, &count);
            for (int i = 0; available && i < count; ++i) {
                if (available[i] && DisplayModeKey(*available[i]) == request.mode) {
                    chosen = available[i];
                    break;
                }
            }
            if (!chosen)
                perlin::Log("sdl", "saved fullscreen resolution unavailable; using desktop mode");
        }
        const SDL_DisplayMode* current = SDL_GetWindowFullscreenMode(window);
        const bool changeMode = (chosen == nullptr) != (current == nullptr) ||
                                (chosen && current && DisplayModeKey(*chosen) != DisplayModeKey(*current));
        if (changeMode && !SDL_SetWindowFullscreenMode(window, chosen)) {
            perlin::Log("sdl", "fullscreen mode selection failed: {}; using desktop mode", SDL_GetError());
            if (!SDL_SetWindowFullscreenMode(window, nullptr)) {
                perlin::Log("sdl", "desktop fullscreen fallback failed: {}", SDL_GetError());
                SDL_free(available);
                return;
            }
        }
        SDL_free(available);
        if (!desktopFullscreen.load() && !SDL_SetWindowFullscreen(window, true))
            perlin::Log("sdl", "enter fullscreen failed: {}", SDL_GetError());
    }
    // SDL may apply the requested mode asynchronously. Normal resize events update
    // framebuffer dimensions and let the renderer rebuild the swapchain safely.
    desktopFullscreen.store((SDL_GetWindowFlags(window) & SDL_WINDOW_FULLSCREEN) != 0,
                            std::memory_order_release);
    SyncWindowMetrics(true);
}
#endif

void AppPlatform_SDL::SetCursorCaptured(bool captured) {
    if (args.hidden) {
        const bool want = captured && args.controlPort != 0;
        if (game)
            game->GetInput().SetCaptured(want);
        return;
    }
#ifdef PERLIN_UWP
    // Screens and mods request capture on the render thread. CoreWindow and
    // SDL video calls must run on the window-owning thread, without blocking
    // rendering or reporting success before native capture is applied.
    uwpCaptureRequested.store(captured, std::memory_order_release);
    if (SDL_IsMainThread())
        SyncUwpCursor();
#else
    cursorRequested.store(captured, std::memory_order_release);
    if (SDL_IsMainThread())
        ApplyNativeCursorRequest();
#endif
}

#ifndef PERLIN_UWP
void AppPlatform_SDL::ApplyNativeCursorRequest() {
    if (!window || !game || args.hidden || !SDL_IsMainThread())
        return;
    auto& input = game->GetInput();
    const bool want = perlin::platform::WantsNativeCapture(
        cursorRequested.load(std::memory_order_acquire), WindowFocused(), WindowMinimized(), input.TextMode(),
        touchMode, input.FreeCursor(), input.FocusPausePending());
    if (want != SDL_GetWindowRelativeMouseMode(window))
        SDL_SetWindowRelativeMouseMode(window, want);
    SyncNativeCursorCapture();
}

void AppPlatform_SDL::SyncNativeCursorCapture() {
    if (!window || args.hidden)
        return;
    const bool nativeCaptured = SDL_GetWindowRelativeMouseMode(window);
    if (cursorCaptured != nativeCaptured) {
        cursorCaptured = nativeCaptured;
        if (game) {
            float dx, dy;
            game->GetInput().TakeMouseDelta(dx, dy);
        }
    }
    if (game)
        game->GetInput().SetCaptured(touchMode || cursorCaptured);
}
#endif

#ifdef PERLIN_UWP
void AppPlatform_SDL::SyncUwpRefresh() {
    const auto now = std::chrono::steady_clock::now();
    if (!window || !SDL_IsMainThread() || now - uwpRefreshChecked < std::chrono::seconds(2))
        return;
    uwpRefreshChecked = now;
    const auto display = SDL_GetDisplayForWindow(window);
    if (const SDL_DisplayMode* mode = display ? SDL_GetCurrentDisplayMode(display) : nullptr) {
        double hz = mode->refresh_rate;
        if (hz <= 0 && mode->refresh_rate_denominator > 0)
            hz = static_cast<double>(mode->refresh_rate_numerator) / mode->refresh_rate_denominator;
        if (hz > 0)
            uwpRefreshHz = hz;
    }
}

void AppPlatform_SDL::SyncUwpWindowState() {
    if (!window || !SDL_IsMainThread())
        return;
    const auto flags = SDL_GetWindowFlags(window);
    uwpFocused = (flags & SDL_WINDOW_INPUT_FOCUS) != 0 && SDL_GetKeyboardFocus() == window;
    uwpMinimized = (flags & (SDL_WINDOW_MINIMIZED | SDL_WINDOW_HIDDEN)) != 0;
    uwpFullscreen = (flags & SDL_WINDOW_FULLSCREEN) != 0;
}

void AppPlatform_SDL::SyncUwpFullscreen() {
    if (!window || args.hidden || !SDL_IsMainThread() || !WindowFocused() || WindowMinimized())
        return;
    const int request = uwpFullscreenRequest.exchange(-1, std::memory_order_acq_rel);
    if (request < 0 || (request != 0) == uwpFullscreen.load())
        return;
    if (!SDL_SetWindowFullscreen(window, request != 0))
        perlin::Log("uwp", "fullscreen request {} failed: {}", request, SDL_GetError());
    SyncUwpWindowState();
}

void AppPlatform_SDL::SyncUwpCursor() {
    if (!window || !game || args.hidden || !SDL_IsMainThread())
        return;
    SyncUwpWindowState();
    auto& input = game->GetInput();
    const bool active = WindowFocused() && !WindowMinimized();
    const bool want = perlin::uwp::WantsRelative(
        uwpCaptureRequested.load(std::memory_order_acquire), active,
        input.TextMode() || input.FreeCursor() || input.FocusPausePending(), touchMode);
    if (want != uwpPreviousWant) {
        uwpPreviousWant = want;
        uwpCaptureRetry = {};
    }
    const bool relative = SDL_GetWindowRelativeMouseMode(window);
    const auto now = std::chrono::steady_clock::now();
    if (want != relative && now >= uwpCaptureRetry) {
        float dx, dy;
        input.TakeMouseDelta(dx, dy);
        if (!SDL_SetWindowRelativeMouseMode(window, want)) {
            perlin::Log("uwp", "relative mouse mode {} failed: {}", want, SDL_GetError());
            uwpCaptureRetry = now + std::chrono::milliseconds(250);
        } else {
            uwpCaptureRetry = {};
            uwpRelativeChangeTimestamp = SDL_GetTicksNS();
            perlin::Log("uwp", "relative mouse mode {}", want ? "enabled" : "disabled");
        }
    }
    const bool wasCaptured = cursorCaptured;
    cursorCaptured = want && SDL_GetWindowRelativeMouseMode(window);
    // Gamepads do not need a system mouse capture. A physical mouse must
    // never be treated as captured if SDL refused the request.
    input.SetCaptured(perlin::uwp::LogicalCaptured(
        want, cursorCaptured, input.ActiveDevice() == perlin::InputDevice::Gamepad, touchMode, active));
    if (wasCaptured != cursorCaptured) {
        float dx, dy;
        input.TakeMouseDelta(dx, dy);
        if (!cursorCaptured) {
            float x, y;
            SDL_GetMouseState(&x, &y);
            SyncPointer(x, y, input);
        }
    }
    if (cursorCaptured) {
        pointerShown = false;
        if (SDL_CursorVisible())
            SDL_HideCursor();
    } else if (!want && active) {
        // The controller draws its own pointer; a hardware mouse uses the
        // native one. Do not ask WinRT to warp a physical cursor.
        const bool controllerPointer = pointerShown && input.ActiveDevice() == perlin::InputDevice::Gamepad;
        if (controllerPointer && SDL_CursorVisible())
            SDL_HideCursor();
        else if (!controllerPointer && !SDL_CursorVisible())
            SDL_ShowCursor();
    }
}

void AppPlatform_SDL::DetectUwpDisplay() {
    // Preserve the Xbox SDL fork's negotiated HDMI extent and console limits.
    try {
        uwpDesktop = winrt::Windows::System::Profile::AnalyticsInfo::VersionInfo().DeviceFamily() ==
                     L"Windows.Desktop";
    } catch (const winrt::hresult_error&) {
        uwpDesktop = false;
    }
}

perlin::display::Extent AppPlatform_SDL::UwpDesktopPixels() const {
    if (!uwpDesktop)
        return {};
    try {
        const auto core = winrt::Windows::UI::Core::CoreWindow::GetForCurrentThread();
        if (core) {
            const auto bounds = core.Bounds();
            const auto display = winrt::Windows::Graphics::Display::DisplayInformation::GetForCurrentView();
            return perlin::display::PixelsFromDips(bounds.Width, bounds.Height, display.LogicalDpi());
        }
    } catch (const winrt::hresult_error&) {
        // CoreWindow can be temporarily unavailable when suspended.
    }
    return {};
}
#endif
