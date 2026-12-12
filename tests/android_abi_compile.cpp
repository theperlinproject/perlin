#include "util/Platform.hpp"
#include <string_view>
#ifndef PERLIN_EXPECT_ANDROID_ABI
#error Pass the expected NDK target ABI
#endif
static_assert(perlin::platform::kOs == perlin::platform::Os::Android);
static_assert(std::string_view(perlin::platform::kAndroidAbi) == PERLIN_EXPECT_ANDROID_ABI);
static_assert(perlin::platform::kAndroidArm32 ==
              (std::string_view(PERLIN_EXPECT_ANDROID_ABI) == "armeabi-v7a"));
static_assert(sizeof(void*) == (perlin::platform::kAndroidArm32 ? 4 : 8));
