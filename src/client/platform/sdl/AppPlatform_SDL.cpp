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

namespace {
    int KeyFromScancode(SDL_Scancode sc) {
        namespace K = perlin::Key;
        if (sc >= SDL_SCANCODE_A && sc <= SDL_SCANCODE_Z)
            return 'A' + (sc - SDL_SCANCODE_A);
        if (sc >= SDL_SCANCODE_1 && sc <= SDL_SCANCODE_9)
            return '1' + (sc - SDL_SCANCODE_1);
        if (sc == SDL_SCANCODE_0)
            return '0';
        if (sc >= SDL_SCANCODE_F1 && sc <= SDL_SCANCODE_F12)
            return K::F1 + (sc - SDL_SCANCODE_F1);
        if (sc >= SDL_SCANCODE_F13 && sc <= SDL_SCANCODE_F24)
            return K::F1 + 12 + (sc - SDL_SCANCODE_F13);
        if (sc >= SDL_SCANCODE_KP_1 && sc <= SDL_SCANCODE_KP_9)
            return K::Keypad0 + 1 + (sc - SDL_SCANCODE_KP_1);
        switch (sc) {
        case SDL_SCANCODE_KP_0:
            return K::Keypad0;
        case SDL_SCANCODE_KP_MULTIPLY:
            return K::KeypadMultiply;
        case SDL_SCANCODE_KP_PLUS:
            return K::KeypadAdd;
        case SDL_SCANCODE_KP_MINUS:
            return K::KeypadSubtract;
        case SDL_SCANCODE_KP_PERIOD:
            return K::KeypadDecimal;
        case SDL_SCANCODE_KP_DIVIDE:
            return K::KeypadDivide;
        case SDL_SCANCODE_KP_ENTER:
            return K::Enter;
        case SDL_SCANCODE_NUMLOCKCLEAR:
            return K::NumLock;
        case SDL_SCANCODE_SCROLLLOCK:
            return K::ScrollLock;
        case SDL_SCANCODE_PAUSE:
            return K::Pause;
        case SDL_SCANCODE_CAPSLOCK:
            return K::CapsLock;
        case SDL_SCANCODE_PRINTSCREEN:
            return K::PrintScreen;
        case SDL_SCANCODE_INSERT:
            return K::Insert;
        case SDL_SCANCODE_LGUI:
            return K::LeftWin;
        case SDL_SCANCODE_RGUI:
            return K::RightWin;
        case SDL_SCANCODE_APPLICATION:
            return K::Menu;
        case SDL_SCANCODE_SEMICOLON:
            return K::Semicolon;
        case SDL_SCANCODE_EQUALS:
            return K::Equal;
        case SDL_SCANCODE_COMMA:
            return K::Comma;
        case SDL_SCANCODE_MINUS:
            return K::Minus;
        case SDL_SCANCODE_PERIOD:
            return K::Period;
        case SDL_SCANCODE_GRAVE:
            return K::Grave;
        case SDL_SCANCODE_LEFTBRACKET:
            return K::LeftBracket;
        case SDL_SCANCODE_BACKSLASH:
            return K::Backslash;
        case SDL_SCANCODE_RIGHTBRACKET:
            return K::RightBracket;
        case SDL_SCANCODE_APOSTROPHE:
            return K::Apostrophe;
        case SDL_SCANCODE_NONUSBACKSLASH:
            return K::World2;
        case SDL_SCANCODE_SPACE:
            return K::Space;
        case SDL_SCANCODE_LSHIFT:
        case SDL_SCANCODE_RSHIFT:
            return K::Shift;
        case SDL_SCANCODE_LCTRL:
        case SDL_SCANCODE_RCTRL:
            return K::Control;
        case SDL_SCANCODE_LALT:
        case SDL_SCANCODE_RALT:
            return K::Alt;
        case SDL_SCANCODE_ESCAPE:
        case SDL_SCANCODE_AC_BACK:
            return K::Escape;
        case SDL_SCANCODE_RETURN:
            return K::Enter;
        case SDL_SCANCODE_TAB:
            return K::Tab;
        case SDL_SCANCODE_BACKSPACE:
            return K::Backspace;
        case SDL_SCANCODE_PAGEUP:
            return K::PageUp;
        case SDL_SCANCODE_PAGEDOWN:
            return K::PageDown;
        case SDL_SCANCODE_HOME:
            return K::Home;
        case SDL_SCANCODE_END:
            return K::End;
        case SDL_SCANCODE_DELETE:
            return K::Delete;
        case SDL_SCANCODE_SLASH:
            return K::Slash;
        case SDL_SCANCODE_LEFT:
            return K::Left;
        case SDL_SCANCODE_UP:
            return K::Up;
        case SDL_SCANCODE_RIGHT:
            return K::Right;
        case SDL_SCANCODE_DOWN:
            return K::Down;
        default:
            return 0;
        }
    }

    int ButtonIndex(Uint8 button) {
        switch (button) {
        case SDL_BUTTON_LEFT:
            return 0;
        case SDL_BUTTON_RIGHT:
            return 1;
        case SDL_BUTTON_MIDDLE:
            return 2;
        case SDL_BUTTON_X1:
            return 3;
        case SDL_BUTTON_X2:
            return 4;
        default:
            return -1;
        }
    }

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

// clang-format off
EM_JS(int, perlin_js_confirm, (const char* title, const char* message), {
    return confirm(UTF8ToString(title) + "\n\n" + UTF8ToString(message)) ? 1 : 0;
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
    if (args.headless) return;
    std::lock_guard lock(titleMutex);
    pendingTitle = title;
    titleDirty = true;
}

#if defined(__ANDROID__)
namespace {
    bool CallActivity(const char* name, const std::string* arg) {
        auto* env = static_cast<JNIEnv*>(SDL_GetAndroidJNIEnv());
        auto activity = static_cast<jobject>(SDL_GetAndroidActivity());
        if (!env || !activity)
            return false;
        jclass cls = env->GetObjectClass(activity);
        jmethodID method = env->GetMethodID(cls, name, arg ? "(Ljava/lang/String;)Z" : "()Z");
        bool ok = false;
        if (method) {
            if (arg) {
                jstring s = env->NewStringUTF(arg->c_str());
                ok = env->CallBooleanMethod(activity, method, s);
                env->DeleteLocalRef(s);
            } else {
                ok = env->CallBooleanMethod(activity, method);
            }
        }
        if (env->ExceptionCheck()) {
            env->ExceptionClear();
            ok = false;
        }
        env->DeleteLocalRef(cls);
        env->DeleteLocalRef(activity);
        return ok;
    }
}
#endif

void AppPlatform_SDL::ShowSignInCode(const std::string& url, const std::string& code) {
    if (args.headless) { perlin::Log("login", "Open {} and enter {}", url, code); return; }
    struct Job {
        std::string url, code;
    };
    SDL_RunOnMainThread(
        [](void* data) {
            std::unique_ptr<Job> job(static_cast<Job*>(data));
            SDL_SetClipboardText(job->code.c_str());
#if defined(__ANDROID__)
            if (CallActivity("showSignIn", &job->url))
                return;
#endif
            SDL_OpenURL(job->url.c_str());
        },
        new Job{url + (!url.contains('?') ? "?otc=" : "&otc=") + code, code}, false);
}

void AppPlatform_SDL::CloseSignIn() {
#if defined(__ANDROID__)
    SDL_RunOnMainThread([](void*) { CallActivity("closeSignIn", nullptr); }, nullptr, false);
#endif
}

void AppPlatform_SDL::SetClipboard(const std::string& text) {
    if (args.headless) return;
    SDL_RunOnMainThread(
        [](void* data) {
            std::unique_ptr<std::string> t(static_cast<std::string*>(data));
            SDL_SetClipboardText(t->c_str());
        },
        new std::string(text), false);
}

std::string AppPlatform_SDL::GetClipboard() {
    if (args.headless) return {};
    std::string text;
    SDL_RunOnMainThread(
        [](void* data) {
            if (char* clip = SDL_GetClipboardText()) {
                *static_cast<std::string*>(data) = clip;
                SDL_free(clip);
            }
        },
        &text, true);
    return text;
}

void AppPlatform_SDL::Vibrate(int milliseconds) {
    if (gamepad)
        SDL_RumbleGamepad(gamepad, 0xFFFF, 0xFFFF, static_cast<Uint32>(milliseconds));
}

bool AppPlatform_SDL::WindowFocused() const {
#ifdef PERLIN_UWP
    return !backgrounded.load() && uwpFocused.load();
#elif defined(PERLIN_MOBILE)
    return mobileFocused.load() && !WindowMinimized();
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
#else
    return window && (SDL_GetWindowFlags(window) & SDL_WINDOW_MINIMIZED) != 0;
#endif
}

double AppPlatform_SDL::DisplayRefreshHz() {
    if (args.headless) return 0;
#ifdef PERLIN_UWP
    return uwpRefreshHz.load(std::memory_order_relaxed);
#else
    static double cached = 0.0;
    static auto checked = std::chrono::steady_clock::time_point{};
    const auto now = std::chrono::steady_clock::now();
    if (now - checked < std::chrono::seconds(2))
        return cached;
    checked = now;
    struct Query {
        SDL_Window* window;
        double hz;
    } query{window, 0.0};
    SDL_RunOnMainThread(
        [](void* data) {
            auto* q = static_cast<Query*>(data);
            const SDL_DisplayID display =
                q->window ? SDL_GetDisplayForWindow(q->window) : SDL_GetPrimaryDisplay();
            if (const SDL_DisplayMode* mode = display ? SDL_GetCurrentDisplayMode(display) : nullptr)
                q->hz = static_cast<double>(mode->refresh_rate);
        },
        &query, true);
    cached = query.hz;
    return cached;
#endif
}

#ifdef __EMSCRIPTEN__

// clang-format off
EM_JS(void, perlin_js_offer_download, (const char* name, const void* data, size_t size), {
    var bytes = HEAPU8.slice(data, data + size);
    if (Module.perlinOfferDownload) Module.perlinOfferDownload(UTF8ToString(name), bytes);
});
// clang-format on

namespace {

    void OfferDownload(const std::string& name, const void* data, size_t size) {
        perlin_js_offer_download(name.c_str(), data, size);
    }

    bool DownloadLocalPath(std::string path) {
        namespace fs = std::filesystem;
        std::error_code ec;
        if (!fs::exists(path, ec))
            return false;
        if (fs::is_regular_file(path, ec)) {
            std::ifstream in(path, std::ios::binary);
            std::string bytes;
            perlin::file::ReadRest(in, bytes);
            OfferDownload(fs::path(path).filename().string(), bytes.data(), bytes.size());
            return true;
        }
        mz_zip_archive zip{};
        if (!mz_zip_writer_init_heap(&zip, 0, 1 << 20))
            return false;
        size_t files = 0;
        for (const fs::directory_entry& e : fs::recursive_directory_iterator(path, ec)) {
            if (!e.is_regular_file(ec))
                continue;
            const std::string rel = fs::relative(e.path(), path, ec).generic_string();
            std::ifstream in(e.path(), std::ios::binary);
            std::string bytes;
            perlin::file::ReadRest(in, bytes);
            if (mz_zip_writer_add_mem(&zip, rel.c_str(), bytes.data(), bytes.size(), MZ_DEFAULT_COMPRESSION))
                files++;
        }
        void* out = nullptr;
        size_t size = 0;
        const bool ok = files > 0 && mz_zip_writer_finalize_heap_archive(&zip, &out, &size);
        if (ok)
            OfferDownload(fs::path(path).filename().string() + ".zip", out, size);
        mz_zip_writer_end(&zip);
        return ok;
    }
}
#endif

void AppPlatform_SDL::OpenUrl(const std::string& url) {
    if (args.headless) { perlin::Log("headless", "URL requested: {}", url); return; }
#ifdef __EMSCRIPTEN__
    if (url.starts_with("file://")) {
        std::string path = url.substr(7);
        while (path.starts_with("//"))
            path.erase(0, 1);
        if (!path.starts_with("/"))
            path.insert(0, "/");
        DownloadLocalPath(path);
        return;
    }
#endif
    SDL_RunOnMainThread(
        [](void* data) {
            std::unique_ptr<std::string> u(static_cast<std::string*>(data));
            SDL_OpenURL(u->c_str());
        },
        new std::string(url), false);
}

namespace {

#ifdef SDL_PLATFORM_ANDROID
    std::string DocumentExtension(const char* source) {
        std::string ext;
        auto* env = static_cast<JNIEnv*>(SDL_GetAndroidJNIEnv());
        if (std::string_view(source).starts_with("content://") && env) {
            if (env->PushLocalFrame(8) < 0) {
                env->ExceptionClear();
                return {};
            }
            auto activity = static_cast<jobject>(SDL_GetAndroidActivity());
            jclass cls = activity ? env->GetObjectClass(activity) : nullptr;
            jmethodID method =
                cls ? env->GetMethodID(cls, "documentExtension", "(Ljava/lang/String;)Ljava/lang/String;")
                    : nullptr;
            jstring uri = method ? env->NewStringUTF(source) : nullptr;
            auto result = uri ? static_cast<jstring>(env->CallObjectMethod(activity, method, uri)) : nullptr;
            if (!env->ExceptionCheck() && result) {
                if (const char* chars = env->GetStringUTFChars(result, nullptr)) {
                    ext = chars;
                    env->ReleaseStringUTFChars(result, chars);
                }
            }
            if (env->ExceptionCheck())
                env->ExceptionClear();
            env->PopLocalFrame(nullptr);
        }
        return ext.empty() ? std::filesystem::path(source).extension().string() : ext;
    }
#endif

    std::string ImportDir() {
        const std::string dir = perlin::paths::DataDir() + "/imports";
        std::error_code ec;
        std::filesystem::create_directories(dir, ec);
        return dir;
    }

#ifdef __EMSCRIPTEN__
    AppPlatform_SDL* gWebPicker = nullptr;
#endif
}

#ifdef __EMSCRIPTEN__

// clang-format off
EM_JS(void, perlin_js_pick_file, (const char* accept, const char* dir, const char* prefix), {
    const input = document.createElement("input");
    input.type = "file";
    input.accept = UTF8ToString(accept);
    const folder = UTF8ToString(dir), pre = UTF8ToString(prefix);
    input.onchange = async () => {
        const file = input.files && input.files[0];
        if (!file) return;
        const data = new Uint8Array(await file.arrayBuffer());
        const dot = file.name.lastIndexOf(".");
        const path = folder + "/" + pre + Date.now() + (dot >= 0 ? file.name.substring(dot).toLowerCase() : "");
        FS.writeFile(path, data);
        const size = lengthBytesUTF8(path) + 1, ptr = _malloc(size);
        stringToUTF8(path, ptr, size);
        _perlin_web_file_picked(ptr);
        _free(ptr);
    };
    input.click();
});
// clang-format on

extern "C" EMSCRIPTEN_KEEPALIVE void perlin_web_file_picked(const char* path) {
    if (gWebPicker && path)
        gWebPicker->PushDropped(path);
}
#endif

bool AppPlatform_SDL::PickFile(const std::string& kind) {
    if (args.headless) return false;
    const bool image = kind == "skin" || kind == "cape";
#if defined(PERLIN_IOS)
    return perlin::ios::PickDocument(kind, [this, kind](const char* source) {
        const auto path = perlin::platform::StageMobileImport(
            ImportDir(), source, kind, std::filesystem::path(source).extension().string());
        if (!path.empty())
            PushDropped(path.string());
    });
#elif defined(__EMSCRIPTEN__)
    gWebPicker = this;
    const std::string prefix = kind == "cape" ? "cape_" : kind == "skin" ? "skin_" : "import_";
    perlin_js_pick_file(kind == "replay_media" ? "image/*,audio/*,video/*" : image ? "image/png" : ".zip,.mcpack,.mcaddon,.mcworld,.mctemplate,.wasm,.png",
                        ImportDir().c_str(), prefix.c_str());
    return true;
#elif defined(SDL_PLATFORM_ANDROID)
    struct Request {
        AppPlatform_SDL* self;
        std::string kind;
        bool image;
    };
    SDL_RunOnMainThread(
        [](void* data) {
            std::unique_ptr<Request> request(static_cast<Request*>(data));
            static const SDL_DialogFileFilter kImages[] = {{"PNG image", "png"}};
            SDL_PropertiesID props = SDL_CreateProperties();
            static const SDL_DialogFileFilter kMedia[] = {{"Replay media", "png;jpg;jpeg;bmp;webp;mp4;mkv;mov;webm;avi;gif;mp3;wav;ogg;flac;m4a;aac;opus"}};
            if (request->kind == "replay_media") {
                SDL_SetPointerProperty(props, SDL_PROP_FILE_DIALOG_FILTERS_POINTER, const_cast<SDL_DialogFileFilter*>(kMedia));
                SDL_SetNumberProperty(props, SDL_PROP_FILE_DIALOG_NFILTERS_NUMBER, 1);
            } else if (request->image) {
                SDL_SetPointerProperty(props, SDL_PROP_FILE_DIALOG_FILTERS_POINTER,
                                       const_cast<SDL_DialogFileFilter*>(kImages));
                SDL_SetNumberProperty(props, SDL_PROP_FILE_DIALOG_NFILTERS_NUMBER, 1);
            }
            SDL_SetBooleanProperty(props, SDL_PROP_FILE_DIALOG_MANY_BOOLEAN, false);
            SDL_ShowFileDialogWithProperties(
                SDL_FILEDIALOG_OPENFILE,
                [](void* userdata, const char* const* files, int) {
                    std::unique_ptr<Request> req(static_cast<Request*>(userdata));
                    if (!files)
                        return;
                    for (const char* const* f = files; *f; f++) {
                        const auto path = perlin::platform::StageMobileImport(ImportDir(), *f, req->kind,
                                                                              DocumentExtension(*f));
                        if (!path.empty())
                            req->self->PushDropped(path.string());
                    }
                },
                new Request(*request), props);
            SDL_DestroyProperties(props);
        },
        new Request{this, kind, image}, false);
    return true;
#elif !defined(PERLIN_UWP)
    if (kind != "replay_media") return false;
    SDL_RunOnMainThread([](void* userdata) {
        static const SDL_DialogFileFilter filters[] = {{"Replay media", "png;jpg;jpeg;bmp;webp;mp4;mkv;mov;webm;avi;gif;mp3;wav;ogg;flac;m4a;aac;opus"}};
        SDL_ShowOpenFileDialog([](void* context, const char* const* files, int) {
            if (!files) return;
            auto* self = static_cast<AppPlatform_SDL*>(context);
            for (auto f = files; *f; ++f) self->PushDropped(*f);
        }, userdata, nullptr, filters, 1, nullptr, true);
    }, this, false);
    return true;
#else
    (void)image;
    return false;
#endif
}

bool AppPlatform_SDL::ConfirmDialog(const std::string& title, const std::string& message) {
    if (args.headless) { perlin::Log("headless", "Noninteractive dialog declined: {}: {}", title, message); return false; }
#ifdef __EMSCRIPTEN__
    return perlin_js_confirm(title.c_str(), message.c_str()) == 1;
#else
    SDL_MessageBoxButtonData buttons[2] = {};
    buttons[0].flags = SDL_MESSAGEBOX_BUTTON_RETURNKEY_DEFAULT;
    buttons[0].buttonID = 1;
    buttons[0].text = "Yes";
    buttons[1].flags = SDL_MESSAGEBOX_BUTTON_ESCAPEKEY_DEFAULT;
    buttons[1].buttonID = 0;
    buttons[1].text = "No";
    SDL_MessageBoxData data = {};
    data.flags = SDL_MESSAGEBOX_INFORMATION;
    data.window = window;
    data.title = title.c_str();
    data.message = message.c_str();
    data.numbuttons = 2;
    data.buttons = buttons;
    int pressed = 0;
    if (!SDL_ShowMessageBox(&data, &pressed))
        return false;
    return pressed == 1;
#endif
}

void AppPlatform_SDL::SetTouchState(const perlin::TouchState& state) {
    touch.SetState(state);
}

bool AppPlatform_SDL::TakeTouchLayout(std::map<std::string, perlin::TouchPlace>& out) {
    return touch.TakeEditResult(out);
}

void AppPlatform_SDL::SetTouchMode(bool on) {
    if (on == touchMode)
        return;
    if (game)
        touch.Cancel(game->GetInput());
    touchMode = on;
#ifdef PERLIN_UWP
    SyncUwpCursor();
    if (!on) {
        keyboardRequested = false;
        keyboardShown = false;
        SDL_StopTextInput(window);
    }
#else
    if (on) {
        if (window && SDL_GetWindowRelativeMouseMode(window))
            SDL_SetWindowRelativeMouseMode(window, false);
        SyncNativeCursorCapture();
        if (game)
            game->GetInput().SetCaptured(true);
    } else {
        if (game)
            game->GetInput().SetCaptured(false);
#ifndef PERLIN_MOBILE
        keyboardShown = false;
        SDL_StopTextInput(window);
#endif
    }
#endif
}

void AppPlatform_SDL::MovePointer(float dx, float dy) {
    if (!game)
        return;
    const auto pixels = FramebufferExtent();
    const float w = static_cast<float>(pixels.width), h = static_cast<float>(pixels.height);
    if (!pointerShown) {
        perlin::Input& in = game->GetInput();
        pointerX = in.MouseX() > 0 ? in.MouseX() : w * 0.5f;
        pointerY = in.MouseY() > 0 ? in.MouseY() : h * 0.5f;
        pointerShown = true;
    }
    pointerX = std::clamp(pointerX.load() + dx, 0.0f, std::max(0.0f, w - 1.0f));
    pointerY = std::clamp(pointerY.load() + dy, 0.0f, std::max(0.0f, h - 1.0f));
    game->GetInput().OnMouseMove(pointerX, pointerY);
}

void AppPlatform_SDL::DrawPointerOverlay(perlin::RenderContext& renderer) {
    if (!pointerShown || !game || !game->GetInput().TextMode())
        return;
    if (!pointerTexture) {

        static const char* const kArrow[19] = {"X...........", "XX..........", "XWX.........", "XWWX........",
                                               "XWWWX.......", "XWWWWX......", "XWWWWWX.....", "XWWWWWWX....",
                                               "XWWWWWWWX...", "XWWWWWWWWX..", "XWWWWWWWWWX.", "XWWWWWWXXXXX",
                                               "XWWWXWWX....", "XWWX.XWWX...", "XWX..XWWX...", "XX....XWWX..",
                                               "X.....XWWX..", ".......XWWX.", "........XX.."};
        std::vector<uint8_t> px(12 * 19 * 4, 0);
        for (int y = 0; y < 19; y++)
            for (int x = 0; x < 12; x++) {
                uint8_t* p = &px[static_cast<size_t>(y * 12 + x) * 4];
                const char c = kArrow[y][x];
                const uint8_t v = c == 'W' ? 255 : 0;
                p[0] = p[1] = p[2] = v;
                p[3] = c == '.' ? 0 : 255;
            }
        pointerTexture = renderer.UiCreateTexture(12, 19, px.data(), false);
    }
    const float s = std::max(1.0f, std::round(static_cast<float>(FramebufferExtent().height) / 360.0f));
    const float x0 = pointerX, y0 = pointerY, x1 = x0 + 12.0f * s, y1 = y0 + 19.0f * s;
    const perlin::UiVertex v[4] = {{x0, y0, 0.0f, 0xFFFFFFFFu, 0.0f, 0.0f},
                                   {x1, y0, 0.0f, 0xFFFFFFFFu, 1.0f, 0.0f},
                                   {x1, y1, 0.0f, 0xFFFFFFFFu, 1.0f, 1.0f},
                                   {x0, y1, 0.0f, 0xFFFFFFFFu, 0.0f, 1.0f}};
    const uint32_t idx[6] = {0, 1, 2, 0, 2, 3};
    if (const uint32_t mesh = renderer.UiCreateFrameMesh(v, 4, idx, 6)) {
        perlin::UiDraw draw;
        draw.mesh = mesh;
        draw.texture = pointerTexture;
        draw.premultiplied = true;
        renderer.UiSubmit(perlin::UiLayer::Top, draw);
        renderer.UiDestroyMesh(mesh);
    }
}

void AppPlatform_SDL::DrawTouchOverlay(perlin::RenderContext& renderer) {
    if ((!touchMode && !touch.Editing()) || !game)
        return;
    const auto pixels = FramebufferExtent();
    touch.SetViewport(pixels.width, pixels.height);
    touch.Draw(renderer, touch.Gameplay(game->GetInput()));
}

bool AppPlatform_SDL::Initialize() {
    if (args.headless) {
        // No SDL video subsystem, native window or display server.
        if (!SDL_Init(SDL_INIT_EVENTS)) {
            perlin::Log("sdl", "headless SDL_Init failed: {}", SDL_GetError());
            return false;
        }
        perlin::Log("sdl", "headless: no native window; using an offscreen render target");
        native = {};
        game = createApplication(args);
        if (!game || !game->Initialize(this)) return false;
        if (args.controlPort) SetCursorCaptured(true);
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
    SDL_PropertiesID props = SDL_CreateProperties();
    const std::string windowTitle = perlin::build::WindowTitle(PERLIN_VERSION, PERLIN_BUILD_CHANNEL, PERLIN_TITLE_COMMIT);
    SDL_SetStringProperty(props, SDL_PROP_WINDOW_CREATE_TITLE_STRING, windowTitle.c_str());
    int startW = 1280, startH = 720;
    if (const char* size = PERLIN_ENV("PERLIN_WINDOW_SIZE"))
        if (std::sscanf(size, "%dx%d", &startW, &startH) != 2 || startW < 64 || startH < 64)
            startW = 1280, startH = 720;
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
    ApplyWindowIcon(window);
    {
        std::ifstream marker(perlin::paths::DataDir() + "/gpu-hang.txt");
        perlin::gpu::CrashDiagnostics() = marker.good() || SDL_getenv("PERLIN_GPU_DIAG") != nullptr;
    }
    perlin::gpu::GpuLostHandler() = [] {
        const std::string path = perlin::paths::DataDir() + "/gpu-hang.txt";
        int count = 0;
        {
            std::ifstream in(path);
            in >> count;
        }
        std::ofstream(path, std::ios::trunc) << (count + 1);
        SDL_ShowSimpleMessageBox(
            SDL_MESSAGEBOX_ERROR, "Perlin",
            "The graphics driver stopped responding and reset the GPU.\nPerlin will close. The next launch uses "
            "safer rendering settings automatically.",
            nullptr);
    };
#if defined(SDL_PLATFORM_WIN32) && !defined(PERLIN_UWP)
    if (HWND hwnd = static_cast<HWND>(
            SDL_GetPointerProperty(SDL_GetWindowProperties(window), SDL_PROP_WINDOW_WIN32_HWND_POINTER, nullptr))) {
        using SetAttribute = HRESULT(WINAPI*)(HWND, DWORD, LPCVOID, DWORD);
        if (HMODULE dwm = LoadLibraryW(L"dwmapi.dll")) {
            if (auto set = reinterpret_cast<SetAttribute>(reinterpret_cast<void*>(GetProcAddress(dwm, "DwmSetWindowAttribute")))) {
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
    SyncUwpRefresh();
    SyncWindowMetrics(true);
    const auto pixels = FramebufferExtent();
    perlin::Log("uwp", "window ready: {}x{} flags={} native={}",
                pixels.width, pixels.height,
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
    if (!args.hidden)
        SDL_RaiseWindow(window);
#ifdef PERLIN_UWP
    if (!args.hidden)
        SyncUwpCursor();
#endif
#endif
    return true;
}

void AppPlatform_SDL::SetFullscreen(bool fullscreen, perlin::display::FullscreenMode mode) {
#if defined(PERLIN_UWP)
    (void)mode;
    uwpFullscreenRequest.store(fullscreen ? 1 : 0, std::memory_order_release);
    if (SDL_IsMainThread()) SyncUwpFullscreen();
#elif defined(PERLIN_MOBILE) || defined(__EMSCRIPTEN__)
    (void)fullscreen;
    (void)mode;
#else
    if (!window || args.hidden || args.headless) return;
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
        const double hz = mode.refresh_rate_numerator > 0 && mode.refresh_rate_denominator > 0
                              ? static_cast<double>(mode.refresh_rate_numerator) / mode.refresh_rate_denominator
                              : mode.refresh_rate;
        return perlin::display::FromDisplayMode(mode.w, mode.h, mode.pixel_density, hz);
    }
}

void AppPlatform_SDL::SyncDesktopFullscreen() {
    if (!window || args.hidden || args.headless || !SDL_IsMainThread()) return;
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
                    if (available[i]) next.modes.push_back(DisplayModeKey(*available[i]));
                SDL_free(available);
            }
        }
        next.Canonicalize();
        std::lock_guard lock(fullscreenMutex);
        fullscreenModes = std::move(next);
    }
    // Re-resolve the saved mode if a fullscreen window moves to another display.
    if (!pending && !(displayChanged && desktopFullscreen.load() && request.fullscreen)) return;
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
        cursorRequested.load(std::memory_order_acquire), WindowFocused(), WindowMinimized(),
        input.TextMode(), touchMode, input.FreeCursor(), input.FocusPausePending());
    if (want != SDL_GetWindowRelativeMouseMode(window))
        SDL_SetWindowRelativeMouseMode(window, want);
    SyncNativeCursorCapture();
}

void AppPlatform_SDL::SyncNativeCursorCapture() {
    if (!window || args.hidden) return;
    const bool nativeCaptured = SDL_GetWindowRelativeMouseMode(window);
    if (cursorCaptured != nativeCaptured) {
        cursorCaptured = nativeCaptured;
        if (game) {
            float dx, dy;
            game->GetInput().TakeMouseDelta(dx, dy);
        }
    }
    if (game) game->GetInput().SetCaptured(touchMode || cursorCaptured);
}
#endif

#ifdef PERLIN_UWP
void AppPlatform_SDL::SyncUwpRefresh() {
    const auto now = std::chrono::steady_clock::now();
    if (!window || !SDL_IsMainThread() || now - uwpRefreshChecked < std::chrono::seconds(2)) return;
    uwpRefreshChecked = now;
    const auto display = SDL_GetDisplayForWindow(window);
    if (const SDL_DisplayMode* mode = display ? SDL_GetCurrentDisplayMode(display) : nullptr) {
        double hz = mode->refresh_rate;
        if (hz <= 0 && mode->refresh_rate_denominator > 0)
            hz = static_cast<double>(mode->refresh_rate_numerator) / mode->refresh_rate_denominator;
        if (hz > 0) uwpRefreshHz = hz;
    }
}

void AppPlatform_SDL::SyncUwpWindowState() {
    if (!window || !SDL_IsMainThread()) return;
    const auto flags = SDL_GetWindowFlags(window);
    uwpFocused = (flags & SDL_WINDOW_INPUT_FOCUS) != 0 && SDL_GetKeyboardFocus() == window;
    uwpMinimized = (flags & (SDL_WINDOW_MINIMIZED | SDL_WINDOW_HIDDEN)) != 0;
    uwpFullscreen = (flags & SDL_WINDOW_FULLSCREEN) != 0;
}

void AppPlatform_SDL::SyncUwpFullscreen() {
    if (!window || args.hidden || !SDL_IsMainThread() || !WindowFocused() || WindowMinimized()) return;
    const int request = uwpFullscreenRequest.exchange(-1, std::memory_order_acq_rel);
    if (request < 0 || (request != 0) == uwpFullscreen.load()) return;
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
    const bool want = perlin::uwp::WantsRelative(uwpCaptureRequested.load(std::memory_order_acquire),
                                                active, input.TextMode() || input.FreeCursor() || input.FocusPausePending(), touchMode);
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
    input.SetCaptured(perlin::uwp::LogicalCaptured(want, cursorCaptured,
        input.ActiveDevice() == perlin::InputDevice::Gamepad, touchMode, active));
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
        if (SDL_CursorVisible()) SDL_HideCursor();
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
        uwpDesktop = winrt::Windows::System::Profile::AnalyticsInfo::VersionInfo().DeviceFamily() == L"Windows.Desktop";
    } catch (const winrt::hresult_error&) {
        uwpDesktop = false;
    }
}

perlin::display::Extent AppPlatform_SDL::UwpDesktopPixels() const {
    if (!uwpDesktop) return {};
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

void AppPlatform_SDL::SyncWindowMetrics(bool force) {
    if (!window || !SDL_IsMainThread()) return;
    const auto now = std::chrono::steady_clock::now();
    // Window events handle normal resizing immediately; poll for DPI-only
    // changes, delayed native surface resizes and mobile resume as a fallback.
#ifndef __EMSCRIPTEN__
    if (!force && now - metricsChecked < std::chrono::milliseconds(100)) return;
#endif
    metricsChecked = now;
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
    if (viewport[0] <= 0 || viewport[1] <= 0 || viewport[2] <= 0 || viewport[3] <= 0) return;
    // SDL logical size is needed for input. The canvas backing size, not
    // SDL's possibly stale pixel-size event, is the authority for rendering.
    if (next.logical.width != viewport[0] || next.logical.height != viewport[1])
        SDL_SetWindowSize(window, viewport[0], viewport[1]);
    int canvasW = 0, canvasH = 0;
    if (emscripten_get_canvas_element_size("#canvas", &canvasW, &canvasH) != EMSCRIPTEN_RESULT_SUCCESS) return;
    if (canvasW != viewport[2] || canvasH != viewport[3]) {
        // Even an equal-size canvas assignment clears its contents. Only
        // resize when needed, before the renderer acquires the next image.
        if (emscripten_set_canvas_element_size("#canvas", viewport[2], viewport[3]) != EMSCRIPTEN_RESULT_SUCCESS ||
            emscripten_get_canvas_element_size("#canvas", &canvasW, &canvasH) != EMSCRIPTEN_RESULT_SUCCESS) return;
    }
    if (canvasW <= 0 || canvasH <= 0) return;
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
#ifdef PERLIN_MOBILE
    SDL_Rect safe{};
    if (SDL_GetWindowSafeArea(window, &safe) && safe.w > 0 && safe.h > 0 && safe.x >= 0 && safe.y >= 0 &&
        safe.x + safe.w <= next.logical.width && safe.y + safe.h <= next.logical.height) {
        touch.SetSafeInsets(next.X(safe.x), next.Y(safe.y), next.X(next.logical.width - safe.x - safe.w),
                            next.Y(next.logical.height - safe.y - safe.h));
    }
#endif
    const auto old = windowMetrics;
    if (next == old && game && FramebufferExtent().Valid())
        return;
    windowMetrics = next;
    framebuffer.store(perlin::display::Pack(next.pixels), std::memory_order_release);
    if (next.pixels != old.pixels && pointerShown) {
        pointerX = std::clamp(perlin::display::PixelCoordinate(pointerX.load(), old.pixels.width, next.pixels.width),
                              0.0f, static_cast<float>(next.pixels.width - 1));
        pointerY = std::clamp(perlin::display::PixelCoordinate(pointerY.load(), old.pixels.height, next.pixels.height),
                              0.0f, static_cast<float>(next.pixels.height - 1));
        if (game) game->GetInput().OnMouseMove(pointerX, pointerY);
    }
    if (next != old || !game)
        perlin::Log("display", "logical {}x{}, framebuffer {}x{}, content scale {}, pixel scale {}x{}",
                    next.logical.width, next.logical.height, next.pixels.width, next.pixels.height,
                    next.contentScale, next.X(1.0f), next.Y(1.0f));
}

void AppPlatform_SDL::SyncPointer(float x, float y, perlin::Input& input) {
    input.OnMouseMove(windowMetrics.X(x), windowMetrics.Y(y));
}

float AppPlatform_SDL::PointerStep() const {
    const auto pixels = FramebufferExtent();
    return static_cast<float>(std::min(pixels.width, pixels.height)) / 18.0f;
}

void AppPlatform_SDL::OnFocusLost(const SDL_Event& e, perlin::Input* input) {
    if (args.hidden)
        return;
    if (input && input->pauseOnLostFocus && !input->TextMode() && !input->FreeCursor() &&
#ifdef PERLIN_UWP
        uwpCaptureRequested.load(std::memory_order_acquire))
#else
        cursorRequested.load(std::memory_order_acquire))
#endif
        input->RequestFocusPause();
    (void)e;
    if (input) {
        input->ReleaseAll();
        float dx, dy;
        input->TakeMouseDelta(dx, dy);
        input->TakeWheel();
        input->SetTouchHold(false);
        input->TakeTouchTaps();
        touch.Cancel(*input);
    }
#if defined(PERLIN_UWP) || defined(PERLIN_MOBILE)
    padLast = {};
    padUiClick = false;
    std::fill(std::begin(padState), std::end(padState), false);
    padScroll = 0.0f;
    pointerShown = false;
#endif
#ifdef PERLIN_MOBILE
    mobileFocused = false;
    tvClick = 0;
    keyboardRequested = keyboardShown = false;
    if (window)
        SDL_StopTextInput(window);
#endif
#ifdef PERLIN_UWP
    SyncUwpCursor();
#else
    if (window && SDL_GetWindowRelativeMouseMode(window))
        SDL_SetWindowRelativeMouseMode(window, false);
    SyncNativeCursorCapture();
#endif
}

void AppPlatform_SDL::OnGamepadAdded(const SDL_Event& e, perlin::Input* input) {
    if (!gamepad && (gamepad = SDL_OpenGamepad(e.gdevice.which)) && input)
        input->SetPadConnected(true);
}

void AppPlatform_SDL::OnGamepadRemoved(const SDL_Event& e, perlin::Input* input) {
    if (!gamepad || SDL_GetGamepadID(gamepad) != e.gdevice.which)
        return;
    SDL_CloseGamepad(gamepad);
    gamepad = nullptr;
    if (!input)
        return;
#if defined(PERLIN_UWP) || defined(PERLIN_MOBILE)
    if (padUiClick) {
        input->OnMouseUp(0, false);
        padUiClick = false;
    }
#endif
    input->SetPadConnected(false);
    input->SetPadMove(0, 0);
    input->SetPadLook(0, 0);
    for (int c = 0; c < 64; c++)
        if (padState[c]) {
            padState[c] = false;
            input->OnPadUp(c);
        }
}

void AppPlatform_SDL::OnGamepadButton(const SDL_Event& e, perlin::Input* input) {
    if (!input || !gamepad || SDL_GetGamepadID(gamepad) != e.gbutton.which)
        return;
    const bool pressed = e.type == SDL_EVENT_GAMEPAD_BUTTON_DOWN;
#if defined(PERLIN_UWP) || defined(PERLIN_MOBILE)
    if (!WindowFocused())
        return;
#endif
    const int code = e.gbutton.button;
    if (code < 0 || code >= 15)
        return;
    if (pressed)
        input->NoteDevice(perlin::InputDevice::Gamepad);
    if (pressed && touchMode)
        SetTouchMode(false);
#if defined(PERLIN_UWP) || defined(PERLIN_MOBILE)
    if (!pressed && code == perlin::Pad::A && padUiClick) {
        padUiClick = false;
        input->OnMouseUp(0, false);
        return;
    }
#endif
    if (input->TextMode() && !input->PadCapture()) {
        if (virtualPointer && pressed && code >= perlin::Pad::DpadUp && code <= perlin::Pad::DpadRight) {
            const float step = PointerStep();
            MovePointer(code == perlin::Pad::DpadLeft    ? -step
                        : code == perlin::Pad::DpadRight ? step
                                                         : 0.0f,
                        code == perlin::Pad::DpadUp     ? -step
                        : code == perlin::Pad::DpadDown ? step
                                                        : 0.0f);
            return;
        }
        if (code == perlin::Pad::A) {
#if defined(PERLIN_UWP) || defined(PERLIN_MOBILE)
            if (pressed && virtualPointer && !pointerShown)
                MovePointer(0, 0);
            if (pressed)
                padUiClick = true;
#endif
            if (pressed)
                input->OnMouseDown(0, false);
            else
                input->OnMouseUp(0, false);
        } else if ((code == perlin::Pad::B || code == perlin::Pad::Start) && pressed) {
            input->OnKeyDown(perlin::Key::Escape);
            input->OnKeyUp(perlin::Key::Escape);
        }
        return;
    }
    if (code == perlin::Pad::LeftShoulder && pressed)
        input->OnMouseWheel(1.0f, false);
    else if (code == perlin::Pad::RightShoulder && pressed)
        input->OnMouseWheel(-1.0f, false);
    if (padState[code] != pressed) {
        padState[code] = pressed;
        if (pressed)
            input->OnPadDown(code);
        else
            input->OnPadUp(code);
    }
}

bool AppPlatform_SDL::IsTvPointerKey(const SDL_KeyboardEvent& k, perlin::Input* input) const {
#ifdef PERLIN_UWP
    (void)k;
    (void)input;
    return false;
#else
    return input && tvMode && input->TextMode() && !input->Keyboard() &&
           (k.scancode == SDL_SCANCODE_UP || k.scancode == SDL_SCANCODE_DOWN ||
            k.scancode == SDL_SCANCODE_LEFT || k.scancode == SDL_SCANCODE_RIGHT ||
            k.scancode == SDL_SCANCODE_SELECT || k.scancode == SDL_SCANCODE_RETURN);
#endif
}

void AppPlatform_SDL::OnKeyDown(const SDL_KeyboardEvent& k, perlin::Input* input) {
#ifdef PERLIN_UWP
    // System BackRequested is also delivered for controller B. Do not
    // switch away from gamepad navigation on its duplicate synthetic key.
    if (!WindowFocused() || k.scancode == SDL_SCANCODE_AC_BACK) return;
#endif
    if (input && !k.repeat)
        input->NoteDevice(perlin::InputDevice::Mouse);
    if (IsTvPointerKey(k, input)) {
        const float step = PointerStep();
        switch (k.scancode) {
        case SDL_SCANCODE_UP:
            MovePointer(0, -step);
            break;
        case SDL_SCANCODE_DOWN:
            MovePointer(0, step);
            break;
        case SDL_SCANCODE_LEFT:
            MovePointer(-step, 0);
            break;
        case SDL_SCANCODE_RIGHT:
            MovePointer(step, 0);
            break;
        default:
            if (!k.repeat) {
#ifdef PERLIN_MOBILE
                tvClick = k.scancode;
                if (!pointerShown)
                    MovePointer(0, 0);
#endif
                input->OnMouseDown(0, false);
            }
        }
        return;
    }
    if (!input)
        return;
    const int key = KeyFromScancode(k.scancode);
    if (key && !k.repeat)
        input->OnKeyDown(key);
    else if (key && k.repeat && input->TextMode())
        input->OnKeyRepeat(key);
}

void AppPlatform_SDL::OnKeyUp(const SDL_KeyboardEvent& k, perlin::Input* input) {
#ifdef PERLIN_UWP
    if (k.scancode == SDL_SCANCODE_AC_BACK) return;
#endif
#ifdef PERLIN_MOBILE
    if (input && tvClick && tvClick == k.scancode) {
        tvClick = 0;
        input->OnMouseUp(0, false);
        return;
    }
#else
    if (IsTvPointerKey(k, input) &&
        (k.scancode == SDL_SCANCODE_SELECT || k.scancode == SDL_SCANCODE_RETURN)) {
        input->OnMouseUp(0, false);
        return;
    }
#endif
    if (input)
        if (int key = KeyFromScancode(k.scancode))
            input->OnKeyUp(key);
}

void AppPlatform_SDL::OnTextInput(const SDL_TextInputEvent& t, perlin::Input* input) {
    if (!input || !input->TextMode())
        return;
    const char* p = t.text;
    while (p && *p) {
        Uint32 cp = SDL_StepUTF8(&p, nullptr);
        if (cp == 0)
            break;
        input->OnChar(static_cast<int>(cp));
    }
}

void AppPlatform_SDL::OnMouseMotion(const SDL_MouseMotionEvent& m, perlin::Input* input) {
#ifdef PERLIN_UWP
    if (!WindowFocused() || (m.timestamp && m.timestamp < uwpRelativeChangeTimestamp)) return;
#endif
    if (m.which == SDL_TOUCH_MOUSEID || (!args.hidden && !WindowFocused()))
        return;
    if (!touchMode && touch.Editing() && input) {
        if (editMouseDown) {
            touch.FingerMove(*input, 9999, windowMetrics.X(m.x), windowMetrics.Y(m.y),
                             windowMetrics.X(m.xrel), windowMetrics.Y(m.yrel));
        }
        return;
    }
    // SDL resets relative deltas for its generated cursor-warp events. Those
    // move the pointer, but do not change the physical device in use.
    if (m.xrel != 0 || m.yrel != 0) {
        SetTouchMode(false);
        if (input)
            input->NoteDevice(perlin::InputDevice::Mouse);
    } else if (touchMode) {
        return;
    }
#ifdef PERLIN_UWP
    if (m.xrel != 0 || m.yrel != 0) pointerShown = false;
    else if (pointerShown && input && input->ActiveDevice() == perlin::InputDevice::Gamepad) return;
#else
    pointerShown = false;
#endif
    if (input) {
#ifdef PERLIN_UWP
        // Avoid enqueuing an absolute UI motion event for every raw mouse
        // sample in gameplay. Relative motion is accumulated atomically.
        if (cursorCaptured) {
            input->OnMouseDelta(m.xrel, m.yrel);
            return;
        }
        SyncPointer(m.x, m.y, *input);
#else
        if (cursorCaptured)
            input->OnMouseDelta(m.xrel, m.yrel);
        SyncPointer(m.x, m.y, *input);
#endif
    }
}

void AppPlatform_SDL::OnMouseButtonDown(const SDL_MouseButtonEvent& b, perlin::Input* input) {
    if (b.which == SDL_TOUCH_MOUSEID)
        return;
    if (!args.hidden && !WindowFocused()) return;
    if (!touchMode && touch.Editing() && input) {
        const auto pixels = FramebufferExtent();
        touch.SetViewport(pixels.width, pixels.height);
        editMouseDown = true;
        touch.FingerDown(*input, 9999, windowMetrics.X(b.x), windowMetrics.Y(b.y));
        return;
    }
    SetTouchMode(false);
    if (input)
        input->NoteDevice(perlin::InputDevice::Mouse);
    pointerShown = false;
#ifdef PERLIN_UWP
    SyncUwpCursor();
#else
    SyncNativeCursorCapture();
#endif
    if (input && !cursorCaptured)
        SyncPointer(b.x, b.y, *input);
    if (!cursorCaptured && input && !input->TextMode() && !input->FreeCursor() &&
        !input->FocusPausePending()) {
#ifdef PERLIN_UWP
        const bool requested = uwpCaptureRequested.load(std::memory_order_acquire);
#else
        const bool requested = cursorRequested.load(std::memory_order_acquire);
#endif
        if (requested) {
            // Browsers may require a real click to enter pointer lock.
            SetCursorCaptured(true);
            return;
        }
    }
    if (input)
        if (int idx = ButtonIndex(b.button); idx >= 0)
            input->OnMouseDown(idx);
}

void AppPlatform_SDL::OnMouseButtonUp(const SDL_MouseButtonEvent& b, perlin::Input* input) {
    if (b.which == SDL_TOUCH_MOUSEID)
        return;
    if (editMouseDown && input) {
        editMouseDown = false;
        touch.FingerUp(*input, 9999, windowMetrics.X(b.x), windowMetrics.Y(b.y));
        return;
    }
    if (input && !cursorCaptured)
        SyncPointer(b.x, b.y, *input);
    if (input)
        if (int idx = ButtonIndex(b.button); idx >= 0)
            input->OnMouseUp(idx);
}

void AppPlatform_SDL::OnFinger(const SDL_Event& e, perlin::Input* input) {
#ifdef PERLIN_MOBILE
    if (!WindowFocused()) {
        if (input)
            touch.Cancel(*input);
        return;
    }
#endif
    if (e.tfinger.touchID == SDL_MOUSE_TOUCHID || e.tfinger.touchID == SDL_PEN_TOUCHID)
        return;
    if (input && !touchMode && e.type == SDL_EVENT_FINGER_DOWN)
        SetTouchMode(true);
    if (!input || !touchMode)
        return;
    if (e.type == SDL_EVENT_FINGER_DOWN || e.type == SDL_EVENT_FINGER_MOTION)
        input->NoteDevice(perlin::InputDevice::Touch);
    const auto pixels = FramebufferExtent();
    touch.SetViewport(pixels.width, pixels.height);
    const float w = static_cast<float>(pixels.width), h = static_cast<float>(pixels.height);
    const int64_t id = static_cast<int64_t>(e.tfinger.fingerID);
    const float x = e.tfinger.x * w, y = e.tfinger.y * h;
    switch (e.type) {
    case SDL_EVENT_FINGER_DOWN:
#ifdef PERLIN_MOBILE
        pointerShown = false;
        if (input->Keyboard() && !keyboardShown)
            keyboardRequested = false;
#else
        if (input->Keyboard())
            keyboardPending = 4;
#endif
        touch.FingerDown(*input, id, x, y);
        break;
    case SDL_EVENT_FINGER_MOTION:
        touch.FingerMove(*input, id, x, y, e.tfinger.dx * w, e.tfinger.dy * h);
        break;
    case SDL_EVENT_FINGER_UP:
        touch.FingerUp(*input, id, x, y);
        break;
    default:
        touch.Cancel(*input);
    }
}

void AppPlatform_SDL::HandleEvent(const SDL_Event& e) {
    if (args.headless && e.type != SDL_EVENT_QUIT) return;
    perlin::Input* input = game ? &game->GetInput() : nullptr;
    switch (e.type) {
    case SDL_EVENT_QUIT:
    case SDL_EVENT_WINDOW_CLOSE_REQUESTED:
        isRunning = false;
        break;
    case SDL_EVENT_DROP_FILE:
        if (e.drop.data)
            PushDropped(e.drop.data);
        break;
#if !defined(PERLIN_UWP) && !defined(PERLIN_MOBILE) && !defined(__EMSCRIPTEN__)
    case SDL_EVENT_DISPLAY_ADDED:
    case SDL_EVENT_DISPLAY_REMOVED:
    case SDL_EVENT_DISPLAY_DESKTOP_MODE_CHANGED:
        fullscreenModesDirty = true;
        break;
#endif
    case SDL_EVENT_WINDOW_RESTORED:
    case SDL_EVENT_WINDOW_MAXIMIZED:
    case SDL_EVENT_WINDOW_RESIZED:
    case SDL_EVENT_WINDOW_PIXEL_SIZE_CHANGED:
    case SDL_EVENT_WINDOW_DISPLAY_CHANGED:
#ifdef PERLIN_MOBILE
    case SDL_EVENT_WINDOW_SAFE_AREA_CHANGED:
#endif
    case SDL_EVENT_WINDOW_DISPLAY_SCALE_CHANGED:
    case SDL_EVENT_WINDOW_ENTER_FULLSCREEN:
    case SDL_EVENT_WINDOW_LEAVE_FULLSCREEN:
    case SDL_EVENT_WINDOW_SHOWN:
#ifndef __EMSCRIPTEN__
        SyncWindowMetrics(true);
#endif
        // The browser coalesces all resize events at PumpFrame's end; do
        // not feed SDL_SetWindowSize back into the current event drain.
        break;
    case SDL_EVENT_WINDOW_FOCUS_GAINED:
#ifdef PERLIN_MOBILE
        mobileFocused = true;
#endif
#ifdef PERLIN_UWP
        uwpCaptureRetry = {};
        SyncUwpCursor();
#else
        ApplyNativeCursorRequest();
#endif
        break;
    case SDL_EVENT_WINDOW_FOCUS_LOST:
    case SDL_EVENT_WINDOW_MINIMIZED:
    case SDL_EVENT_WINDOW_HIDDEN:
        OnFocusLost(e, input);
        break;
#if defined(PERLIN_UWP) || defined(PERLIN_MOBILE)
    case SDL_EVENT_SCREEN_KEYBOARD_SHOWN:
        keyboardShown = true;
        break;
#endif
    case SDL_EVENT_SCREEN_KEYBOARD_HIDDEN:
        keyboardShown = false;
        break;
#if defined(PERLIN_IOS) || defined(PERLIN_UWP)
    case SDL_EVENT_WILL_ENTER_BACKGROUND:
        backgrounded = true;
        OnFocusLost(e, input);
        if (game)
            game->OnBackground();
        break;
    case SDL_EVENT_DID_ENTER_FOREGROUND:
#ifdef PERLIN_IOS
        mobileMinimized = true;
#endif
        backgrounded = false;
        surfaceChanged = true;
        SyncWindowMetrics(true);
#ifdef PERLIN_UWP
        uwpCaptureRetry = {};
        SyncUwpCursor();
#endif
        break;
#elif defined(SDL_PLATFORM_ANDROID)
    case SDL_EVENT_WILL_ENTER_BACKGROUND:
        perlin::Log("app", "Android background: suspending rendering");
        androidSurface.OnBackground();
        backgrounded = true;
        OnFocusLost(e, input);
        if (game)
            game->OnBackground();
        break;
    case SDL_EVENT_DID_ENTER_FOREGROUND:
        perlin::Log("app", "Android foreground: waiting for a valid surface");
        androidSurface.OnForeground();
        backgrounded = false;
        break;
    case SDL_EVENT_LOW_MEMORY:
        perlin::Log("app", "warning: the system is low on memory");
        break;
    case SDL_EVENT_TERMINATING:
        perlin::Log("app", "the system is terminating the app");
        break;
#endif
    case SDL_EVENT_GAMEPAD_ADDED:
        OnGamepadAdded(e, input);
        break;
    case SDL_EVENT_GAMEPAD_REMOVED:
        OnGamepadRemoved(e, input);
        break;
    case SDL_EVENT_GAMEPAD_BUTTON_DOWN:
    case SDL_EVENT_GAMEPAD_BUTTON_UP:
        OnGamepadButton(e, input);
        break;
    case SDL_EVENT_GAMEPAD_AXIS_MOTION:
#ifdef PERLIN_MOBILE
        if (!WindowFocused())
            break;
#endif
        if (input && gamepad && SDL_GetGamepadID(gamepad) == e.gaxis.which) {
            const float value = static_cast<float>(e.gaxis.value) / 32767.0f;
            const bool trigger = e.gaxis.axis == SDL_GAMEPAD_AXIS_LEFT_TRIGGER ||
                                 e.gaxis.axis == SDL_GAMEPAD_AXIS_RIGHT_TRIGGER;
            if (trigger ? value > 0.4f : std::fabs(value) > input->PadDeadzone()) {
                input->NoteDevice(perlin::InputDevice::Gamepad);
                if (touchMode)
                    SetTouchMode(false);
            }
        }
        break;
    case SDL_EVENT_KEY_DOWN:
        OnKeyDown(e.key, input);
        break;
    case SDL_EVENT_KEY_UP:
        OnKeyUp(e.key, input);
        break;
    case SDL_EVENT_TEXT_INPUT:
        OnTextInput(e.text, input);
        break;
    case SDL_EVENT_MOUSE_MOTION:
        OnMouseMotion(e.motion, input);
        break;
    case SDL_EVENT_MOUSE_BUTTON_DOWN:
        OnMouseButtonDown(e.button, input);
        break;
    case SDL_EVENT_MOUSE_BUTTON_UP:
        OnMouseButtonUp(e.button, input);
        break;
    case SDL_EVENT_MOUSE_WHEEL:
#ifdef PERLIN_UWP
        if (!WindowFocused()) break;
        if (e.wheel.x != 0 || e.wheel.y != 0) pointerShown = false;
#endif
        if (input && e.wheel.which != SDL_TOUCH_MOUSEID) {
            if (e.wheel.x != 0 || e.wheel.y != 0)
                input->NoteDevice(perlin::InputDevice::Mouse);
            input->OnMouseWheel(e.wheel.y);
        }
        break;
    case SDL_EVENT_FINGER_DOWN:
    case SDL_EVENT_FINGER_MOTION:
    case SDL_EVENT_FINGER_UP:
    case SDL_EVENT_FINGER_CANCELED:
        OnFinger(e, input);
        break;
    default:
        break;
    }
}

void AppPlatform_SDL::PumpGamepad() {
    if (!game)
        return;
    perlin::Input& in = game->GetInput();
    const auto now = std::chrono::steady_clock::now();
    const float dt = padLast.time_since_epoch().count() == 0
                         ? 0.0f
                         : std::min(0.1f, std::chrono::duration<float>(now - padLast).count());
    padLast = now;
    if (!gamepad) {
        in.SetPadMove(0, 0);
        in.SetPadLook(0, 0);
        return;
    }
    const auto axis = [&](SDL_GamepadAxis a) {
        return std::clamp(static_cast<float>(SDL_GetGamepadAxis(gamepad, a)) / 32767.0f, -1.0f, 1.0f);
    };
    const float lx = axis(SDL_GAMEPAD_AXIS_LEFTX), ly = axis(SDL_GAMEPAD_AXIS_LEFTY);
    const float rx = axis(SDL_GAMEPAD_AXIS_RIGHTX), ry = axis(SDL_GAMEPAD_AXIS_RIGHTY);
    const float lt = axis(SDL_GAMEPAD_AXIS_LEFT_TRIGGER), rt = axis(SDL_GAMEPAD_AXIS_RIGHT_TRIGGER);
    const float dz = std::clamp(in.PadDeadzone(), 0.0f, 0.99f);
    const auto shape = [&](float v) {
        const float m = std::fabs(v);
        return m <= dz ? 0.0f : std::copysign(std::min(1.0f, (m - dz) / (1.0f - dz)), v);
    };

    if (in.TextMode() && !in.PadCapture()) {
        for (int c = 0; c < 64; c++)
            if (padState[c]) {
                padState[c] = false;
                in.OnPadUp(c);
            }
        in.SetPadMove(0, 0);
        in.SetPadLook(0, 0);
        const float sx = shape(lx), sy = shape(ly);
        if (sx != 0.0f || sy != 0.0f) {
            if (virtualPointer || tvMode) {
                const float speed = perlin::display::PointerSpeed(dt, FramebufferExtent().height);
                MovePointer(sx * std::fabs(sx) * speed, sy * std::fabs(sy) * speed);
            } else {
                float x = 0, y = 0;
                SDL_GetMouseState(&x, &y);
                const float speed = perlin::display::PointerSpeed(dt, FramebufferExtent().height);
                SDL_WarpMouseInWindow(window, x + sx * std::fabs(sx) * speed / windowMetrics.X(1.0f),
                                      y + sy * std::fabs(sy) * speed / windowMetrics.Y(1.0f));
            }
        }
        padScroll += -shape(ry) * dt * 9.0f;
        if (std::fabs(padScroll) >= 1.0f) {
            in.OnMouseWheel(std::trunc(padScroll), false);
            padScroll -= std::trunc(padScroll);
        }
        return;
    }

    in.SetPadMove(shape(lx), shape(ly));
    in.SetPadLook(shape(rx), shape(ry));
    struct Virtual {
        int code;
        bool on;
    };
    const float hi = 0.5f;
    const Virtual virtuals[] = {
        {perlin::Pad::LeftTrigger, lt > 0.4f},   {perlin::Pad::RightTrigger, rt > 0.4f},
        {perlin::Pad::LeftStickUp, ly < -hi},    {perlin::Pad::LeftStickDown, ly > hi},
        {perlin::Pad::LeftStickLeft, lx < -hi},  {perlin::Pad::LeftStickRight, lx > hi},
        {perlin::Pad::RightStickUp, ry < -hi},   {perlin::Pad::RightStickDown, ry > hi},
        {perlin::Pad::RightStickLeft, rx < -hi}, {perlin::Pad::RightStickRight, rx > hi}};
    for (const Virtual& v : virtuals) {
        if (padState[v.code] == v.on)
            continue;
        padState[v.code] = v.on;
        if (v.on)
            in.OnPadDown(v.code);
        else
            in.OnPadUp(v.code);
    }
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
    if (args.headless) return;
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
#if defined(PERLIN_UWP) || defined(PERLIN_MOBILE)
    if (WindowFocused() && !WindowMinimized()) {
#ifdef PERLIN_UWP
        SyncUwpRefresh();
#endif
        PumpGamepad();
    }
    else
        padLast = {};
#else
    PumpGamepad();
#endif

#if defined(SDL_PLATFORM_WIN32) && !defined(PERLIN_UWP)
    if (renderSurface) ResizeRenderSurface();
#endif

    {
        std::lock_guard lock(titleMutex);
        if (titleDirty) {
            SDL_SetWindowTitle(window, pendingTitle.c_str());
            titleDirty = false;
        }
    }

    if (game) {
        touch.Update(game->GetInput());
        game->GetInput().SetTouchInteract(touchMode && touch.TouchInteraction());
    }

    if (game) {
        perlin::Input& in = game->GetInput();
        const bool text = in.TextMode();
        if (text != textActive) {
            textActive = text;
#if defined(PERLIN_UWP) || defined(PERLIN_MOBILE)
            if (!text && padUiClick) {
                in.OnMouseUp(0, false);
                padUiClick = false;
            }
#endif
#ifdef PERLIN_UWP
            // Keep the most recent screen/gameplay capture request. Ending
            // text entry in a menu must not forcibly grab the physical mouse.
            SyncUwpCursor();
#else
            ApplyNativeCursorRequest();
#ifndef PERLIN_MOBILE
            if (!touchMode) {
                if (text)
                    SDL_StartTextInput(window);
                else
                    SDL_StopTextInput(window);
            }
#endif
#endif
        }

        if (in.TakeCursorCenter() && !cursorCaptured && !touchMode && !args.hidden) {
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
        const bool wantText = (in.TextMode() || in.Keyboard()) && WindowFocused() && !WindowMinimized();
#ifdef PERLIN_MOBILE
        const bool wantSoft = wantText && in.Keyboard() &&
                              (touchMode || tvMode || in.ActiveDevice() == perlin::InputDevice::Gamepad);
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
#endif
    }

#ifdef PERLIN_UWP
    SyncUwpCursor();
#else
    ApplyNativeCursorRequest();
#endif
}

void AppPlatform_SDL::Run() {
#ifdef SDL_PLATFORM_ANDROID
    // Events wake SDL immediately. Bound idle touch and controller polling independently of rendering.
    const int pollMs = perlin::platform::LowMemoryAndroid() ? 8 : 2;
#endif
    while (isRunning) {
        PumpFrame();
        SDL_Event e;
#ifdef PERLIN_UWP
        // Keep the CoreWindow dispatcher responsive without tying input to
        // the render thread or refresh rate. Do not spin while suspended.
        if (isRunning && SDL_WaitEventTimeout(&e, 1))
            HandleEvent(e);
#elif defined(SDL_PLATFORM_ANDROID)
        if (isRunning && SDL_WaitEventTimeout(&e, WindowMinimized() ? 50 : pollMs))
            HandleEvent(e);
#else
        if (isRunning && SDL_WaitEventTimeout(&e, 2))
            HandleEvent(e);
#endif
    }
}

void AppPlatform_SDL::Shutdown() {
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
