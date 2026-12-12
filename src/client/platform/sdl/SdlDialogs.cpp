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

#ifdef __EMSCRIPTEN__
// clang-format off
EM_JS(int, perlin_js_confirm, (const char* title, const char* message), {
    return confirm(UTF8ToString(title) + "\n\n" + UTF8ToString(message)) ? 1 : 0;
});
// clang-format on

#endif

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
    if (args.headless) {
        perlin::Log("login", "Open {} and enter {}", url, code);
        return;
    }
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
    SDL_RunOnMainThread(
        [](void*) {
            CallActivity("closeSignIn", nullptr);
        },
        nullptr, false);
#endif
}

void AppPlatform_SDL::SetClipboard(const std::string& text) {
    if (args.headless)
        return;
    SDL_RunOnMainThread(
        [](void* data) {
            std::unique_ptr<std::string> t(static_cast<std::string*>(data));
            SDL_SetClipboardText(t->c_str());
        },
        new std::string(text), false);
}

std::string AppPlatform_SDL::GetClipboard() {
    if (args.headless)
        return {};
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
    if (args.headless) {
        perlin::Log("headless", "URL requested: {}", url);
        return;
    }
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
    if (args.headless)
        return false;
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
    perlin_js_pick_file(kind == "replay_media" ? "image/*,audio/*,video/*"
                        : image                ? "image/png"
                                               : ".zip,.mcpack,.mcaddon,.mcworld,.mctemplate,.wasm,.png",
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
            static const SDL_DialogFileFilter kMedia[] = {
                {"Replay media",
                 "png;jpg;jpeg;bmp;webp;mp4;mkv;mov;webm;avi;gif;mp3;wav;ogg;flac;m4a;aac;opus"}};
            if (request->kind == "replay_media") {
                SDL_SetPointerProperty(props, SDL_PROP_FILE_DIALOG_FILTERS_POINTER,
                                       const_cast<SDL_DialogFileFilter*>(kMedia));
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
    if (kind != "replay_media")
        return false;
    SDL_RunOnMainThread(
        [](void* userdata) {
            static const SDL_DialogFileFilter filters[] = {
                {"Replay media",
                 "png;jpg;jpeg;bmp;webp;mp4;mkv;mov;webm;avi;gif;mp3;wav;ogg;flac;m4a;aac;opus"}};
            SDL_ShowOpenFileDialog(
                [](void* context, const char* const* files, int) {
                    if (!files)
                        return;
                    auto* self = static_cast<AppPlatform_SDL*>(context);
                    for (auto f = files; *f; ++f)
                        self->PushDropped(*f);
                },
                userdata, nullptr, filters, 1, nullptr, true);
        },
        this, false);
    return true;
#else
    (void)image;
    return false;
#endif
}

bool AppPlatform_SDL::ConfirmDialog(const std::string& title, const std::string& message) {
    if (args.headless) {
        perlin::Log("headless", "Noninteractive dialog declined: {}: {}", title, message);
        return false;
    }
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
