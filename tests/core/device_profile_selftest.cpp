#include "../support/SavedEnvironment.hpp"
#include "../support/TempDirectory.hpp"
#include "client/systems/multiplayer/DeviceProfile.hpp"
#include "util/EnvVar.hpp"
#include "util/FileIo.hpp"
#include "util/Paths.hpp"
#include "util/SystemInfo.hpp"

#include <gtest/gtest.h>
#include <filesystem>
#include <fstream>

using namespace perlin;

namespace {

    // The class and default input Bedrock gives each system.
    static_assert(ClassOf(DeviceOs::Win32) == DeviceClass::Desktop);
    static_assert(ClassOf(DeviceOs::MacOs) == DeviceClass::Desktop);
    static_assert(ClassOf(DeviceOs::Linux) == DeviceClass::Desktop);
    static_assert(ClassOf(DeviceOs::Android) == DeviceClass::Mobile);
    static_assert(ClassOf(DeviceOs::Ios) == DeviceClass::Mobile);
    static_assert(ClassOf(DeviceOs::Xbox) == DeviceClass::Console);
    static_assert(DefaultInput(DeviceClass::Desktop) == InputDevice::Mouse);
    static_assert(DefaultInput(DeviceClass::Mobile) == InputDevice::Touch);
    static_assert(DefaultInput(DeviceClass::Console) == InputDevice::Gamepad);
}

TEST(DeviceProfile, EveryComputerSaysWindows) {
    EXPECT_EQ(CurrentDeviceOs(), DeviceOs::Win32);
}

TEST(DeviceProfile, HasAModelName) {
    const std::string model = sysinfo::DeviceModel();
    EXPECT_FALSE(model.empty()) << "the machine has a model name";
}

TEST(DeviceProfile, KeepsItsIds) {
    const test::SavedEnvironment environment{"PERLIN_DATA_DIR"};
    const test::TempDirectory data;
    env::Set("PERLIN_DATA_DIR", data.Path().string());
    const std::string model = sysinfo::DeviceModel();

    // Files from older versions also held an invented phone model.
    const std::string saved = "0123456789ab4def8123456789abcdef";
    const std::string path = paths::DataDir() + "/device.json";
    std::ofstream(path, std::ios::trunc) << "{\"id\":\"" << saved << "\",\"model\":\"GOOGLE Pixel 9\"}\n";
    const DeviceIds upgraded = LoadDeviceIds({});
    EXPECT_EQ(upgraded.device, saved) << "an existing device id is kept";
    EXPECT_NE(upgraded.clientRandom, 0) << "a file without the client id gets one";
    EXPECT_EQ(LoadDeviceIds({}).clientRandom, upgraded.clientRandom) << "the client id stays the same";
    EXPECT_EQ(sysinfo::DeviceModel(), model) << "an old saved model is not used";

    std::ofstream(path, std::ios::trunc) << "{}\n";
    const DeviceIds created = LoadDeviceIds({});
    EXPECT_EQ(created.device.size(), 32) << "a missing device id is created";
    EXPECT_NE(created.device, saved);
    EXPECT_EQ(LoadDeviceIds({}).device, created.device) << "the created device id is saved";
}

TEST(DeviceProfile, HashesTheMachineIdLikeTheGame) {
    EXPECT_EQ(HashMachineId("11111111-2222-3333-4444-555555555555"), "fc10b4231a5511e1b0403e1d2a1a615c");
}

TEST(DeviceProfile, TakesTheDeviceIdFromTheMachine) {
    const test::SavedEnvironment environment{"PERLIN_DATA_DIR"};
    const test::TempDirectory data;
    env::Set("PERLIN_DATA_DIR", data.Path().string());
    const std::string machine = "11111111-2222-3333-4444-555555555555";

    const DeviceIds random = LoadDeviceIds({});
    const DeviceIds hashed = LoadDeviceIds(machine);
    EXPECT_EQ(hashed.device, HashMachineId(machine)) << "the machine wins over a saved id";
    EXPECT_EQ(hashed.clientRandom, random.clientRandom) << "the client id stays the same";
    EXPECT_EQ(LoadDeviceIds({}).device, random.device) << "the saved id is kept for later";

    std::filesystem::remove(paths::DataDir() + "/device.json");
    const DeviceIds fresh = LoadDeviceIds(machine);
    EXPECT_EQ(fresh.device, hashed.device) << "a new installation gets the same device id";
    EXPECT_EQ(LoadDeviceIds(machine).clientRandom, fresh.clientRandom) << "its client id is saved";
}

TEST(DeviceProfile, ReadsTheMachineIdOfWindows) {
#if defined(_WIN32)
    EXPECT_EQ(sysinfo::MachineId().size(), 36);
#else
    EXPECT_TRUE(sysinfo::MachineId().empty());
#endif
}

TEST(DeviceProfile, RanksMemoryLikeTheGame) {
    constexpr uint64_t gib = 1ull << 30;
    EXPECT_EQ(MemoryTier(gib * 3 / 2), 0);
    EXPECT_EQ(MemoryTier(gib * 3 / 2 + 1), 1);
    EXPECT_EQ(MemoryTier(2 * gib + 1), 2);
    EXPECT_EQ(MemoryTier(4 * gib + 1), 3);
    EXPECT_EQ(MemoryTier(8 * gib), 3);
    EXPECT_EQ(MemoryTier(8 * gib + 1), 4);
}
