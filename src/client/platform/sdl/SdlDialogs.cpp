#include "client/systems/resources/SkinDownload.hpp"
#include "util/Paths.hpp"
#include "client/platform/sdl/SdlAppPlatform.hpp"
#include "util/Log.hpp"

#include <SDL3/SDL.h>
#include <iterator>
#include <memory>
#include <string_view>
#include <string>

#if defined(PERLIN_MOBILE) || defined(__EMSCRIPTEN__)
#include "client/platform/sdl/MobileImport.hpp"
#include <filesystem>
#endif
#if defined(__ANDROID__)
#include <jni.h>
#elif defined(PERLIN_IOS)
#include "client/platform/ios/DocumentPicker.hpp"
#elif defined(__EMSCRIPTEN__)
#include "util/FileIo.hpp"
#include <emscripten.h>
#include <fstream>
#include <miniz.h>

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
        constexpr size_t initialArchiveBytes = 1 << 20;
        if (!mz_zip_writer_init_heap(&zip, 0, initialArchiveBytes))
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
        // Finalization transfers ownership. The JS bridge copies the bytes with HEAPU8.slice.
        const std::unique_ptr<void, decltype(&mz_free)> archive(out, mz_free);
        if (ok)
            OfferDownload(fs::path(path).filename().string() + ".zip", archive.get(), size);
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
    constexpr std::string_view fileScheme = "file://";
    if (url.starts_with(fileScheme)) {
        std::string path = url.substr(fileScheme.size());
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
            if (!SDL_OpenURL(u->c_str()))
                perlin::Log("desktop", "could not open {}: {}", *u, SDL_GetError());
        },
        new std::string(url), false);
}

namespace {

#ifdef SDL_PLATFORM_ANDROID
    std::string DocumentName(const char* source) {
        std::string name;
        auto* env = static_cast<JNIEnv*>(SDL_GetAndroidJNIEnv());
        if (std::string_view(source).starts_with("content://") && env) {
            if (env->PushLocalFrame(8) < 0) {
                env->ExceptionClear();
                return {};
            }
            auto activity = static_cast<jobject>(SDL_GetAndroidActivity());
            jclass cls = activity ? env->GetObjectClass(activity) : nullptr;
            jmethodID method =
                cls ? env->GetMethodID(cls, "documentName", "(Ljava/lang/String;)Ljava/lang/String;")
                    : nullptr;
            jstring uri = method ? env->NewStringUTF(source) : nullptr;
            auto result = uri ? static_cast<jstring>(env->CallObjectMethod(activity, method, uri)) : nullptr;
            if (!env->ExceptionCheck() && result) {
                if (const char* chars = env->GetStringUTFChars(result, nullptr)) {
                    name = chars;
                    env->ReleaseStringUTFChars(result, chars);
                }
            }
            if (env->ExceptionCheck())
                env->ExceptionClear();
            env->PopLocalFrame(nullptr);
        }
        const bool provided = std::string_view(source).starts_with("content://");
        return name.empty() && !provided ? std::filesystem::path(source).filename().string() : name;
    }
#endif

#if defined(PERLIN_MOBILE) || defined(__EMSCRIPTEN__)
    std::string ImportDir() {
        const std::string dir = perlin::paths::DataDir() + "/imports";
        std::error_code ec;
        std::filesystem::create_directories(dir, ec);
        return dir;
    }
#endif

#ifdef __EMSCRIPTEN__
    AppPlatform_SDL* gWebPicker = nullptr;

    const char* WebImportTypes(std::string_view kind, bool image) {
        if (kind == "screenshot")
            return ".png,.bmp,.jpg,.jpeg";
        if (kind == "skin")
            return ".png,.json,.mcpack,.zip";
        if (kind == "replay_media")
            return "image/*,audio/*,video/*";
        if (image)
            return "image/png";
        return ".zip,.mcpack,.mcaddon,.mcworld,.mctemplate,.wasm,.png";
    }
#elif !defined(PERLIN_IOS) && !defined(PERLIN_UWP)
    constexpr SDL_DialogFileFilter kReplayMedia[] = {
        {"Replay media", "png;jpg;jpeg;bmp;webp;mp4;mkv;mov;webm;avi;gif;mp3;wav;ogg;flac;m4a;aac;opus"}};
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
        const stem = file.name.substring(0, dot).replace(/[^A-Za-z0-9 ._+()-]/g, "_").replace(/^[. ]+/, "");
        const name = pre === "import_" && stem ? stem.substring(0, 80) : pre + Date.now();
        const path = folder + "/" + name + (dot >= 0 ? file.name.substring(dot).toLowerCase() : "");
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
#if defined(__EMSCRIPTEN__) || defined(SDL_PLATFORM_ANDROID)
    const bool image = kind == "cape";
#endif
#if defined(PERLIN_IOS)
    return perlin::ios::PickDocument(kind, [this, kind](const char* source) {
        const auto path = perlin::platform::StageMobileImport(
            ImportDir(), source, kind, std::filesystem::path(source).filename().string());
        if (!path.empty())
            PushDropped(path.string());
    });
#elif defined(__EMSCRIPTEN__)
    gWebPicker = this;
    const auto prefix = perlin::platform::ImportPrefix(kind);
    perlin_js_pick_file(WebImportTypes(kind, image), ImportDir().c_str(), prefix.c_str());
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
            if (request->kind == "replay_media") {
                SDL_SetPointerProperty(props, SDL_PROP_FILE_DIALOG_FILTERS_POINTER,
                                       const_cast<SDL_DialogFileFilter*>(kReplayMedia));
                SDL_SetNumberProperty(props, SDL_PROP_FILE_DIALOG_NFILTERS_NUMBER, std::size(kReplayMedia));
            } else if (request->image) {
                SDL_SetPointerProperty(props, SDL_PROP_FILE_DIALOG_FILTERS_POINTER,
                                       const_cast<SDL_DialogFileFilter*>(kImages));
                SDL_SetNumberProperty(props, SDL_PROP_FILE_DIALOG_NFILTERS_NUMBER, std::size(kImages));
            }
            SDL_SetBooleanProperty(props, SDL_PROP_FILE_DIALOG_MANY_BOOLEAN, false);
            SDL_ShowFileDialogWithProperties(
                SDL_FILEDIALOG_OPENFILE,
                [](void* userdata, const char* const* files, int) {
                    std::unique_ptr<Request> req(static_cast<Request*>(userdata));
                    if (!files)
                        return;
                    for (const char* const* f = files; *f; f++) {
                        const auto path =
                            perlin::platform::StageMobileImport(ImportDir(), *f, req->kind, DocumentName(*f));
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
    if (kind == "screenshot") {
        SDL_RunOnMainThread(
            [](void* userdata) {
                static const SDL_DialogFileFilter images[] = {{"Screenshots", "png;bmp;jpg;jpeg"}};
                SDL_ShowOpenFileDialog(
                    [](void* context, const char* const* files, int) {
                        if (files)
                            for (auto file = files; *file; ++file)
                                static_cast<AppPlatform_SDL*>(context)->PushDropped(*file);
                    },
                    userdata, nullptr, images, 1, nullptr, true);
            },
            this, false);
        return true;
    }
    if (kind == "skin" || kind == "cape") {
        SDL_RunOnMainThread(
            [](void* userdata) {
                static const SDL_DialogFileFilter images[] = {
                    {"Skins, models and skin packs", "png;json;mcpack;zip"}};
                SDL_ShowOpenFileDialog(
                    [](void* context, const char* const* files, int) {
                        if (!files)
                            return;
                        auto* self = static_cast<AppPlatform_SDL*>(context);
                        for (auto file = files; *file; ++file)
                            self->PushDropped(*file);
                    },
                    userdata, nullptr, images, 1, nullptr, true);
            },
            this, false);
        return true;
    }
    if (kind == "world") {
        SDL_RunOnMainThread(
            [](void* userdata) {
                static const SDL_DialogFileFilter worlds[] = {{"Minecraft worlds", "mcworld;zip"}};
                SDL_ShowOpenFileDialog(
                    [](void* context, const char* const* files, int) {
                        if (files && *files)
                            static_cast<AppPlatform_SDL*>(context)->PushDropped(*files);
                    },
                    userdata, nullptr, worlds, 1, nullptr, false);
            },
            this, false);
        return true;
    }
    if (kind != "replay_media")
        return false;
    SDL_RunOnMainThread(
        [](void* userdata) {
            SDL_ShowOpenFileDialog(
                [](void* context, const char* const* files, int) {
                    if (!files)
                        return;
                    auto* self = static_cast<AppPlatform_SDL*>(context);
                    for (auto f = files; *f; ++f)
                        self->PushDropped(*f);
                },
                userdata, nullptr, kReplayMedia, std::size(kReplayMedia), nullptr, true);
        },
        this, false);
    return true;
#else
    (void)kind;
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
    constexpr int confirm = 1;
    constexpr int cancel = 0;
    constexpr SDL_MessageBoxButtonData buttons[] = {
        {SDL_MESSAGEBOX_BUTTON_RETURNKEY_DEFAULT, confirm, "Yes"},
        {SDL_MESSAGEBOX_BUTTON_ESCAPEKEY_DEFAULT, cancel, "No"},
    };
    SDL_MessageBoxData data = {};
    data.flags = SDL_MESSAGEBOX_INFORMATION;
    data.window = window;
    data.title = title.c_str();
    data.message = message.c_str();
    data.numbuttons = std::size(buttons);
    data.buttons = buttons;
    int pressed = cancel;
    if (!SDL_ShowMessageBox(&data, &pressed))
        return false;
    return pressed == confirm;
#endif
}

namespace perlin::platform {
    namespace {
        struct SkinExport {
            std::string name, png;
            SkinResult result;
            bool screenshot;

            void Fallback() const {
                namespace fs = std::filesystem;
                const auto leaf = fs::path(std::u8string(name.begin(), name.end()));
                if (const char* folder = SDL_GetUserFolder(SDL_FOLDER_DOWNLOADS); folder && *folder) {
                    const std::string path(folder);
                    if (SaveSkinCopy(fs::path(std::u8string(path.begin(), path.end())), leaf, png,
                                     screenshot)) {
                        *result = SkinSave::Downloads;
                        return;
                    }
                }
                *result = SaveSkinCopy(fs::path(paths::DataDir()) / "Downloads", leaf, png, screenshot)
                              ? SkinSave::PrivateDownloads
                              : SkinSave::Failed;
            }
        };

#if !defined(__EMSCRIPTEN__) && !defined(PERLIN_IOS) && !defined(PERLIN_UWP)
        void SDLCALL SkinChosen(void* context, const char* const* files, int) {
            std::unique_ptr<SkinExport> request(static_cast<SkinExport*>(context));
            if (!files) {
                request->Fallback();
                return;
            }
            if (!files[0]) {
                *request->result = SkinSave::Cancelled;
                return;
            }
            std::string target(files[0]);
            // Android returns a content URI. Its provider owns the name and extension.
            if (!target.starts_with("content://")) {
                if (!std::filesystem::path(std::u8string(target.begin(), target.end())).has_extension()) {
                    target += ".png";
                    // The picker could not confirm an overwrite of the amended path.
                    if (SDL_GetPathInfo(target.c_str(), nullptr)) {
                        *request->result = SkinSave::Failed;
                        return;
                    }
                }
            }
            *request->result = SDL_SaveFile(target.c_str(), request->png.data(), request->png.size())
                                   ? SkinSave::Saved
                                   : SkinSave::Failed;
        }
#endif

        void SDLCALL ShowSkinSave(void* context) {
            auto* request = static_cast<SkinExport*>(context);
#if defined(__EMSCRIPTEN__)
            OfferDownload(request->name, request->png.data(), request->png.size());
            *request->result = SkinSave::Offered;
            delete request;
#elif defined(PERLIN_IOS)
            ios::ExportSkin(request->name, request->png, [request](int status) {
                if (status < 0)
                    request->Fallback();
                else
                    *request->result = status ? SkinSave::Saved : SkinSave::Cancelled;
                delete request;
            });
#elif defined(PERLIN_UWP)
            request->Fallback();
            delete request;
#else
            static const SDL_DialogFileFilter images[] = {{"PNG image", "png"}};
            SDL_ShowSaveFileDialog(SkinChosen, request, nullptr, images, 1, request->name.c_str());
#endif
        }
    }

    static SkinResult DownloadPng(std::string name, std::string png, bool screenshot) {
        auto result = std::make_shared<std::atomic<SkinSave>>(SkinSave::Pending);
        if (png.empty()) {
            *result = SkinSave::Failed;
            return result;
        }
        auto* request = new SkinExport{std::move(name), std::move(png), result, screenshot};
        if (!SDL_RunOnMainThread(ShowSkinSave, request, false)) {
            request->Fallback();
            delete request;
        }
        return result;
    }

    SkinResult DownloadSkin(std::string name, std::string png) {
        return DownloadPng(std::move(name), std::move(png), false);
    }

    SkinResult DownloadScreenshot(std::string name, std::string png) {
        return DownloadPng(std::move(name), std::move(png), true);
    }
}
