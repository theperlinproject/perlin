#include <jni.h>
#include <string>
#include "network/Http.hpp"
#include "network/FastDownload.hpp"

namespace {
    thread_local JNIEnv* currentEnv = nullptr;
    thread_local jobject currentActivity = nullptr;
    struct Scope {
        Scope(JNIEnv* env, jobject activity) {
            currentEnv = env;
            currentActivity = activity;
        }
        ~Scope() {
            currentEnv = nullptr;
            currentActivity = nullptr;
        }
    };
    std::string Read(JNIEnv* env, jstring value) {
        const char* p = env->GetStringUTFChars(value, nullptr);
        if (!p)
            return {};
        std::string result(p);
        env->ReleaseStringUTFChars(value, p);
        return result;
    }
}
extern "C" void* SDL_GetAndroidJNIEnv() {
    return currentEnv;
}
extern "C" void* SDL_GetAndroidActivity() {
    return currentActivity;
}
extern "C" JNIEXPORT jlongArray JNICALL Java_io_perlin_client_AndroidHttpSelfTest_download(
    JNIEnv* env, jobject activity, jstring url, jstring path, jboolean cancel) {
    Scope scope(env, activity);
    perlin::download::Progress progress;
    progress.cancel = cancel == JNI_TRUE;
    std::string error;
    const bool ok = perlin::http::android::DownloadFile(Read(env, url), Read(env, path), progress, 5, error);
    jlong values[] = {ok ? 1 : 0, static_cast<jlong>(progress.done.load()),
                      static_cast<jlong>(progress.total.load()), error == "cancelled" ? 1 : 0};
    jlongArray result = env->NewLongArray(4);
    if (result)
        env->SetLongArrayRegion(result, 0, 4, values);
    return result;
}
