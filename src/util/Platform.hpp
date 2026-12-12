#pragma once

#if defined(__APPLE__)
#include <TargetConditionals.h>
#endif

#if defined(__APPLE__) && TARGET_OS_IPHONE && !TARGET_OS_MACCATALYST
#define PERLIN_IOS 1
#endif
#if defined(__ANDROID__) || defined(PERLIN_IOS)
#define PERLIN_MOBILE 1
#endif

namespace perlin::platform {
    enum class Os { Windows, MacOs, Linux, FreeBsd, Android, Ios, Web, OpenBsd, NetBsd };

    inline constexpr Os kOs =
#if defined(__EMSCRIPTEN__)
        Os::Web;
#elif defined(__ANDROID__)
        Os::Android;
#elif defined(PERLIN_IOS)
        Os::Ios;
#elif defined(_WIN32)
        Os::Windows;
#elif defined(__APPLE__)
        Os::MacOs;
#elif defined(__FreeBSD__)
        Os::FreeBsd;
#elif defined(__OpenBSD__)
        Os::OpenBsd;
#elif defined(__NetBSD__)
        Os::NetBsd;
#else
        Os::Linux;
#endif

    inline constexpr bool kBsd = kOs == Os::FreeBsd || kOs == Os::OpenBsd || kOs == Os::NetBsd;
    inline constexpr bool kMobile = kOs == Os::Android || kOs == Os::Ios;
    inline constexpr bool kDesktop = !kMobile && kOs != Os::Web;
    inline constexpr const char* kAndroidAbi =
#if defined(__ANDROID__) && defined(__aarch64__)
        "arm64-v8a";
#elif defined(__ANDROID__) && defined(__arm__)
        "armeabi-v7a";
#elif defined(__ANDROID__) && defined(__x86_64__)
        "x86_64";
#else
        "unknown";
#endif
    inline constexpr bool kAndroidArm32 = kOs == Os::Android && sizeof(void*) == 4;

    // Limit user-requested chunk residency on a 32-bit process even on phones
    // with a lot of physical RAM. Actual loaded memory also depends on packs.
    inline constexpr int kAndroidArm32MaxRenderDistance = 16;
    constexpr int RenderDistanceLimit(int normalLimit) {
        return kAndroidArm32 && normalLimit > kAndroidArm32MaxRenderDistance ? kAndroidArm32MaxRenderDistance
                                                                             : normalLimit;
    }

    constexpr const char* Name(Os os) {
        switch (os) {
        case Os::Web:
            return "web";
        case Os::Android:
            return "android";
        case Os::Ios:
            return "ios";
        case Os::Windows:
            return "windows";
        case Os::MacOs:
            return "macos";
        case Os::FreeBsd:
            return "freebsd";
        case Os::OpenBsd:
            return "openbsd";
        case Os::NetBsd:
            return "netbsd";
        case Os::Linux:
            return "linux";
        }
        return "unknown";
    }

    inline constexpr const char* kName = Name(kOs);
}
