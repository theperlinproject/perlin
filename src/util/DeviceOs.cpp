#include "util/DeviceOs.hpp"

#if defined(__APPLE__)
#include <TargetConditionals.h>
#elif defined(__EMSCRIPTEN__)
#include <emscripten.h>

// clang-format off
EM_JS(int, perlin_js_device_os, (), {
    const agent = navigator.userAgent;
    if (agent.includes('Android'))
        return 1;
    if (agent.includes('iPhone') || agent.includes('iPad'))
        return 2;
    return 8;
});
// clang-format on
#endif

namespace perlin {
    DeviceOs CurrentDeviceOs() {
#if defined(__EMSCRIPTEN__)
        return static_cast<DeviceOs>(perlin_js_device_os());
#elif defined(PERLIN_UWP)
        return DeviceOs::Xbox;
#elif defined(__ANDROID__)
        return DeviceOs::Android;
#elif defined(__APPLE__) && TARGET_OS_TV
        return DeviceOs::TvOs;
#elif defined(__APPLE__) && TARGET_OS_IPHONE
        return DeviceOs::Ios;
#else
        // The game itself exists on no other desktop than Windows, and some servers refuse the numbers of
        // macOS and Linux at the login.
        return DeviceOs::Win32;
#endif
    }
}
