#pragma once

namespace perlin {
    // Bedrock's number for each system, sent in the Login and when a server is looked up.
    // Every computer says Windows.
    enum class DeviceOs : int {
        Android = 1,
        Ios = 2,
        MacOs = 3,
        Win32 = 8,
        TvOs = 10,
        Xbox = 13,
        Linux = 15
    };

    DeviceOs CurrentDeviceOs();
}
