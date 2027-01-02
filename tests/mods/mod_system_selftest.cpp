#include "client/features/mods/ModOptions.hpp"
#include "client/features/mods/PackCatalog.hpp"
#include "client/features/mods/PacketFields.hpp"
#include "client/systems/config/Options.hpp"
#include "client/systems/input/InputManager.hpp"
#include "client/platform/DesktopServices.hpp"
#include "client/platform/sdl/SdlDevices.hpp"
#include "protocol/Packets.hpp"
#include "network/Stream.hpp"
#include "util/SystemLoad.hpp"

#include <gtest/gtest.h>

#include <cmath>
#include <thread>

using namespace perlin;
using mods::OptionOverrides;
using TimePoint = OptionOverrides::TimePoint;

namespace {
    constexpr auto kForever = TimePoint::max();

    std::string Shown(Options& options, const std::string& key) {
        for (const auto& option : mods::OptionTable(options, key))
            if (option.key == key)
                return option.get();
        return {};
    }

    // The devices of a player with one key, one button and one finger.
    struct Player {
        Input input;
        Options options;
        InputManager manager{input, options};
        std::shared_ptr<InputManager::PluginHooks> hooks = std::make_shared<InputManager::PluginHooks>();
        void Watch() {
            manager.SetPluginHooks(hooks);
        }
        void Frame() {
            manager.Poll();
        }
    };
}

TEST(ModSystem, OverrideKeepsExactValueOfPlayer) {
    Options options;
    options.sound.master = 0.123456789f;
    options.skins3d = false;
    const float own = options.sound.master;
    OptionOverrides overrides;
    EXPECT_EQ(overrides.Set(options, "a", "sound.master", "0.5", kForever), perlin::abi::Status::Ok);
    EXPECT_EQ(overrides.Set(options, "a", "skins3d", "true", kForever), perlin::abi::Status::Ok);
    EXPECT_FLOAT_EQ(options.sound.master, 0.5f);
    Options saved = options;
    overrides.RestoreOwn(saved);
    EXPECT_EQ(saved.sound.master, own);
    EXPECT_FALSE(saved.skins3d);
    EXPECT_TRUE(options.skins3d);
    EXPECT_EQ(overrides.Set(options, "a", "sound.master", "", kForever), perlin::abi::Status::Ok);
    EXPECT_EQ(options.sound.master, own);
    overrides.Drop(options, "a");
    EXPECT_FALSE(options.skins3d);
    EXPECT_TRUE(overrides.Empty());
}

TEST(ModSystem, OverridesStackAndExpire) {
    Options options;
    options.fov = 80.0f;
    OptionOverrides overrides;
    const TimePoint now = std::chrono::steady_clock::now();
    overrides.Set(options, "a", "fov", "50", kForever);
    overrides.Set(options, "b", "fov", "40", now + std::chrono::seconds(1));
    EXPECT_FLOAT_EQ(options.fov, 40.0f);
    overrides.Expire(options, now);
    EXPECT_FLOAT_EQ(options.fov, 40.0f);
    overrides.Expire(options, now + std::chrono::seconds(2));
    EXPECT_FLOAT_EQ(options.fov, 50.0f);
    overrides.Drop(options, "a");
    EXPECT_FLOAT_EQ(options.fov, 80.0f);
}

TEST(ModSystem, PlayerChangeEndsOverride) {
    Options options;
    options.fov = 80.0f;
    OptionOverrides overrides;
    overrides.Set(options, "a", "fov", "50", kForever);
    options.fov = 65.0f;
    Options saved = options;
    overrides.RestoreOwn(saved);
    EXPECT_FLOAT_EQ(saved.fov, 65.0f);
    overrides.Expire(options, std::chrono::steady_clock::now());
    EXPECT_TRUE(overrides.Empty());
    EXPECT_FLOAT_EQ(options.fov, 65.0f);
}

TEST(ModSystem, OverrideRefusesBadInput) {
    Options options;
    OptionOverrides overrides;
    EXPECT_EQ(overrides.Set(options, "a", "nothing", "1", kForever), perlin::abi::Status::NotFound);
    EXPECT_EQ(overrides.Set(options, "a", "renderer", "gl", kForever), perlin::abi::Status::Denied);
    EXPECT_EQ(overrides.Set(options, "a", "fov", "nan", kForever), perlin::abi::Status::BadArguments);
    EXPECT_EQ(overrides.Set(options, "a", "skins3d", "maybe", kForever), perlin::abi::Status::BadArguments);
    EXPECT_TRUE(overrides.Empty());
}

TEST(ModSystem, EveryOptionGoesBackExactly) {
    Options options;
    int changed = 0;
    for (auto& option : mods::OptionTable(options)) {
        if (!option.set)
            continue;
        ASSERT_TRUE(option.own && option.put) << option.key;
        const std::string before = option.get();
        std::string other = before == "true" ? "false" : "true";
        if (option.kind == perlin::abi::SettingKind::Integer ||
            option.kind == perlin::abi::SettingKind::Number)
            other = before == Shown(options, option.key) && std::stod(before) == option.low
                        ? std::to_string(option.kind == perlin::abi::SettingKind::Integer ? option.high
                                                                                          : option.high)
                        : std::to_string(option.low);
        if (option.kind == perlin::abi::SettingKind::Integer)
            other = other.substr(0, other.find('.'));
        if (option.kind == perlin::abi::SettingKind::Choice)
            other = option.choices.empty()        ? "xx_YY"
                    : option.choices[0] == before ? option.choices[1]
                                                  : option.choices[0];
        OptionOverrides overrides;
        ASSERT_EQ(overrides.Set(options, "a", option.key, other, kForever), perlin::abi::Status::Ok)
            << option.key << " " << other;
        changed += option.get() != before;
        overrides.Drop(options, "a");
        EXPECT_EQ(option.get(), before) << option.key;
    }
    EXPECT_GT(changed, 100);
}

TEST(ModSystem, GuiScaleTakesStepsInBetween) {
    Options options;
    auto table = mods::OptionTable(options, "guiScale");
    const auto entry = std::ranges::find(table, "guiScale", &mods::OptionAccess::key);
    ASSERT_NE(entry, table.end());
    EXPECT_TRUE(entry->set("2.5"));
    EXPECT_FLOAT_EQ(options.guiScaleExact, 2.5f);
    EXPECT_EQ(entry->get(), "2.5");
    EXPECT_TRUE(entry->set("3"));
    EXPECT_EQ(options.guiScale, 3);
    EXPECT_FLOAT_EQ(options.guiScaleExact, 0) << "a whole scale needs no second value";
    EXPECT_EQ(entry->get(), "3");
    EXPECT_TRUE(entry->set("0"));
    EXPECT_EQ(options.guiScale, 0);
    EXPECT_TRUE(entry->set("0.25"));
    EXPECT_EQ(entry->get(), "0.5");
    EXPECT_FALSE(entry->set("big"));
}

TEST(ModSystem, OptionLabels) {
    EXPECT_EQ(mods::OptionLabel("sound.muteUnfocused"), "Mute Unfocused");
    EXPECT_EQ(mods::OptionLabel("fov"), "Fov");
    EXPECT_EQ(mods::OptionLabel("chat.line_spacing"), "Line spacing");
}

TEST(ModSystem, CancelledActionStaysAwayUntilReleased) {
    Player p;
    int asked = 0;
    p.hooks->action = [&](Action action, const Binding&, bool, bool) {
        asked += action == Action::Jump;
        return action == Action::Jump;
    };
    p.Watch();
    p.input.OnKeyDown(Key::Space);
    p.Frame();
    EXPECT_EQ(asked, 1);
    EXPECT_FALSE(p.manager.IsDown(Action::Jump));
    p.input.OnKeyUp(Key::Space);
    p.Frame();
    EXPECT_EQ(asked, 2);
    p.manager.SetPluginHooks(nullptr);
    p.input.OnKeyDown(Key::Space);
    p.Frame();
    EXPECT_TRUE(p.manager.IsDown(Action::Jump));
}

TEST(ModSystem, ConsumedActionAndEnd) {
    Player p;
    std::bitset<kActionCount> kept;
    kept.set(static_cast<size_t>(Action::Jump));
    p.manager.SetConsumedActions(kept);
    p.input.OnKeyDown(Key::Space);
    p.Frame();
    EXPECT_FALSE(p.manager.IsDown(Action::Jump));
    p.manager.HoldButton(Action::Jump, std::chrono::steady_clock::now() + std::chrono::seconds(5));
    EXPECT_TRUE(p.manager.IsDown(Action::Jump)) << "a press of a plugin is no press of the player";
    p.manager.HoldButton(Action::Jump, {});
    p.manager.SetConsumedActions({});
    EXPECT_TRUE(p.manager.IsDown(Action::Jump));
}

TEST(ModSystem, MoveCommandReplacesKeys) {
    Player p;
    p.input.OnKeyDown('W');
    p.Frame();
    EXPECT_TRUE(p.manager.IsDown(Action::Forward));
    p.manager.SetMoveCommand(MoveCommand{{-0.5f, 0.0f}, true, false, false});
    EXPECT_FALSE(p.manager.IsDown(Action::Forward));
    EXPECT_TRUE(p.manager.IsDown(Action::Left));
    EXPECT_TRUE(p.manager.IsDown(Action::Jump));
    EXPECT_FALSE(p.manager.IsDown(Action::Forward));
    EXPECT_FLOAT_EQ(p.manager.DeviceMove().axes.forward, 1.0f);
    p.manager.SetMoveCommand(std::nullopt);
    EXPECT_TRUE(p.manager.IsDown(Action::Forward));
}

TEST(ModSystem, FingersWaitForPlugin) {
    Player p;
    std::vector<int64_t> seen;
    p.hooks->finger = [&](const FingerEvent& finger) {
        seen.push_back(finger.id);
        return finger.id == 1;
    };
    p.Watch();
    using Phase = FingerEvent::Phase;
    EXPECT_TRUE(p.input.DeferFinger({Phase::Down, 1, 10, 10, 0, 0, 1}));
    EXPECT_TRUE(p.input.DeferFinger({Phase::Down, 2, 20, 20, 0, 0, 1}));
    FingerEvent finger;
    EXPECT_FALSE(p.input.TakeFinger(finger)) << "the frame decides first";
    p.Frame();
    ASSERT_TRUE(p.input.TakeFinger(finger));
    EXPECT_EQ(finger.id, 2);
    EXPECT_FALSE(p.input.TakeFinger(finger));
    // The game never saw finger 1, so it does not see it leave either.
    p.manager.SetPluginHooks(nullptr);
    p.input.DeferFinger({Phase::Up, 1, 10, 10, 0, 0, 0});
    p.Frame();
    EXPECT_FALSE(p.input.TakeFinger(finger));
    EXPECT_EQ(seen.size(), 2u);
}

namespace {
    // A gamepad that only exists inside SDL.
    class VirtualPad {
    public:
        VirtualPad() {
            SDL_SetHint(SDL_HINT_VIDEO_DRIVER, "dummy");
            SDL_SetHint(SDL_HINT_JOYSTICK_ALLOW_BACKGROUND_EVENTS, "1");
            // Real gamepads of whoever runs the tests stay closed.
            SDL_SetHint(SDL_HINT_JOYSTICK_HIDAPI, "0");
            SDL_SetHint(SDL_HINT_GAMECONTROLLER_IGNORE_DEVICES_EXCEPT, "0x7777/0x0001");
            if (!SDL_Init(SDL_INIT_VIDEO | SDL_INIT_GAMEPAD))
                return;
            static const SDL_VirtualJoystickSensorDesc sensors[] = {{SDL_SENSOR_GYRO, 100.0f},
                                                                    {SDL_SENSOR_ACCEL, 100.0f}};
            SDL_VirtualJoystickDesc desc;
            SDL_INIT_INTERFACE(&desc);
            desc.type = SDL_JOYSTICK_TYPE_GAMEPAD;
            desc.vendor_id = 0x7777;
            desc.product_id = 1;
            desc.naxes = SDL_GAMEPAD_AXIS_COUNT;
            desc.nbuttons = SDL_GAMEPAD_BUTTON_COUNT;
            desc.nsensors = 2;
            desc.sensors = sensors;
            desc.name = "Test pad";
            desc.userdata = this;
            desc.Rumble = [](void* self, Uint16 low, Uint16 high) -> bool {
                static_cast<VirtualPad*>(self)->rumble = {low, high};
                return true;
            };
            desc.SetLED = [](void* self, Uint8 r, Uint8 g, Uint8 b) -> bool {
                static_cast<VirtualPad*>(self)->light = r << 16 | g << 8 | b;
                return true;
            };
            id = SDL_AttachVirtualJoystick(&desc);
            pad = id ? SDL_OpenGamepad(id) : nullptr;
            joystick = pad ? SDL_GetGamepadJoystick(pad) : nullptr;
        }
        ~VirtualPad() {
            if (pad)
                SDL_CloseGamepad(pad);
            if (id)
                SDL_DetachVirtualJoystick(id);
            SDL_Quit();
        }
        SDL_JoystickID id = 0;
        SDL_Gamepad* pad = nullptr;
        SDL_Joystick* joystick = nullptr;
        std::pair<int, int> rumble{-1, -1};
        int light = -1;
    };

    void Pump(platform::SdlDevices& devices, SDL_Window* window, VirtualPad& pad, Input* input = nullptr) {
        SDL_Event event;
        SDL_UpdateJoysticks();
        while (SDL_PollEvent(&event)) {}
        devices.Pump(window, pad.pad, input, display::Metrics{{100, 100}, {200, 200}, 1.0f});
    }
}

TEST(ModSystem, GamepadStateRumbleLightAndMotion) {
    VirtualPad pad;
    if (!pad.pad)
        GTEST_SKIP() << "no virtual gamepad: " << SDL_GetError();
    platform::SdlDevices devices;
    EXPECT_TRUE(devices.Pads().empty());
    SDL_SetJoystickVirtualButton(pad.joystick, SDL_GAMEPAD_BUTTON_EAST, true);
    SDL_SetJoystickVirtualAxis(pad.joystick, SDL_GAMEPAD_AXIS_LEFTX, SDL_JOYSTICK_AXIS_MAX);
    Pump(devices, nullptr, pad);
    Pump(devices, nullptr, pad);
    const auto pads = devices.Pads();
    ASSERT_EQ(pads.size(), 1u);
    EXPECT_EQ(pads[0].name, "Test pad");
    EXPECT_EQ(pads[0].buttons, 1u << SDL_GAMEPAD_BUTTON_EAST);
    EXPECT_FLOAT_EQ(pads[0].axes[0], 1.0f);
    EXPECT_TRUE(pads[0].gyro);
    EXPECT_TRUE(pads[0].accelerometer);

    EXPECT_EQ(devices.Rumble(0, 0.5f, 1.0f, 100), platform::DeviceResult::Done);
    EXPECT_EQ(devices.Light(0, 0x102030), platform::DeviceResult::Done);
    EXPECT_EQ(devices.Rumble(4, 1, 1, 100), platform::DeviceResult::NoSuchDevice);
    Pump(devices, nullptr, pad);
    EXPECT_NEAR(pad.rumble.first, 32768, 2);
    EXPECT_EQ(pad.rumble.second, 65535);
    EXPECT_EQ(pad.light, 0x102030);
    devices.Rumble(0, 0, 0, 0);
    Pump(devices, nullptr, pad);
    EXPECT_EQ(pad.rumble.first, 0);

    devices.Motion();
    Pump(devices, nullptr, pad);
    const float turned[3] = {0.5f, 0.25f, -1.0f};
    SDL_SendJoystickVirtualSensorData(pad.joystick, SDL_SENSOR_GYRO, SDL_GetTicksNS(), turned, 3);
    Pump(devices, nullptr, pad);
    Pump(devices, nullptr, pad);
    const auto motion = devices.Motion();
    EXPECT_TRUE(motion.available);
    EXPECT_FLOAT_EQ(motion.gyro[2], -1.0f);

    // Nobody asked for a while: the sensors sleep again.
    std::this_thread::sleep_for(std::chrono::milliseconds(2100));
    Pump(devices, nullptr, pad);
    EXPECT_FALSE(SDL_GamepadSensorEnabled(pad.pad, SDL_SENSOR_GYRO));
    devices.Close();
}

TEST(ModSystem, GamepadAxisReachesPluginAndCanBeKept) {
    VirtualPad pad;
    if (!pad.pad)
        GTEST_SKIP() << "no virtual gamepad: " << SDL_GetError();
    platform::SdlDevices devices;
    Player p;
    float seen = 0;
    p.hooks->pad = [&](int device, int button, int axis, bool, float value) {
        EXPECT_EQ(device, 0);
        EXPECT_EQ(button, -1);
        EXPECT_EQ(axis, SDL_GAMEPAD_AXIS_LEFTX);
        seen = value;
        return true;
    };
    p.Watch();
    SDL_SetJoystickVirtualAxis(pad.joystick, SDL_GAMEPAD_AXIS_LEFTX, SDL_JOYSTICK_AXIS_MAX);
    Pump(devices, nullptr, pad, &p.input);
    p.Frame();
    EXPECT_FLOAT_EQ(seen, 1.0f);
    EXPECT_TRUE(p.input.PadAxisMuted(SDL_GAMEPAD_AXIS_LEFTX));
    p.manager.SetPluginHooks(nullptr);
    EXPECT_FALSE(p.input.PadAxisMuted(SDL_GAMEPAD_AXIS_LEFTX));
    devices.Close();
}

TEST(ModSystem, CancelledGamepadButtonDropsWhatItMeant) {
    Player p;
    p.hooks->pad = [](int, int button, int, bool, float) {
        return button == Pad::A;
    };
    p.Watch();
    const auto press = [&](int button) {
        InputEvent report{InputEvent::PadButton, button, 1, 0};
        report.down = true;
        p.input.OnPadReport(report);
        p.input.OnPadDown(button);
        p.input.OnPadReport({InputEvent::PadEnd, 0, 0, 0});
    };
    press(Pad::A);
    press(Pad::B);
    p.Frame();
    EXPECT_FALSE(p.input.IsPadDown(Pad::A));
    EXPECT_TRUE(p.input.IsPadDown(Pad::B));
}

TEST(ModSystem, PointerShapeComesAndGoes) {
    VirtualPad pad;
    SDL_Window* window = SDL_CreateWindow("test", 100, 100, SDL_WINDOW_HIDDEN);
    if (!window)
        GTEST_SKIP() << SDL_GetError();
    platform::SdlDevices devices;
    EXPECT_EQ(devices.SetPointer("hand", true), platform::DeviceResult::Unsupported) << "no window yet";
    Pump(devices, window, pad);
    EXPECT_EQ(devices.SetPointer("nothing", true), platform::DeviceResult::NoSuchDevice);
    EXPECT_EQ(devices.SetPointer("hand", false), platform::DeviceResult::Done);
    Pump(devices, window, pad);
    // The dummy driver has only one shape.
    EXPECT_FALSE(SDL_CursorVisible());
    devices.SetPointer("", true);
    Pump(devices, window, pad);
    EXPECT_EQ(SDL_GetCursor(), SDL_GetDefaultCursor());
    EXPECT_TRUE(SDL_CursorVisible());

    EXPECT_FALSE(devices.WantsText());
    devices.SetTextArea(platform::TextArea{20, 40, 60, 80});
    EXPECT_TRUE(devices.WantsText());
    Pump(devices, window, pad);
    SDL_Rect area{};
    ASSERT_TRUE(SDL_GetTextInputArea(window, &area, nullptr));
    EXPECT_EQ(area.x, 10);
    EXPECT_EQ(area.h, 40);
    devices.SetTextArea(std::nullopt);
    EXPECT_FALSE(devices.WantsText());
    devices.Close();
    SDL_DestroyWindow(window);
}

TEST(ModSystem, SystemLoad) {
    sysinfo::CpuMeter meter;
    std::this_thread::sleep_for(std::chrono::milliseconds(300));
    const auto load = meter.Read();
    EXPECT_LE(load.system, 1.0f);
    EXPECT_LE(load.process, 1.0f);
    EXPECT_LE(std::abs(sysinfo::UtcOffsetMinutes()), 14 * 60);
#ifdef __linux__
    EXPECT_GE(load.system, 0.0f);
    EXPECT_GE(load.process, 0.0f);
    EXPECT_GT(sysinfo::UsedMemory(), 0u);
    EXPECT_GT(sysinfo::UptimeSeconds(), 0u);
#endif
}

TEST(ModSystem, PacketFieldsRoundTrip) {
    const auto plain = mods::packets::CheckAll(false);
    EXPECT_EQ(plain.failures, "");
    const auto filled = mods::packets::CheckAll(true);
    EXPECT_EQ(filled.failures, "");
    RecordProperty("plain", plain.packets);
    printf("packets: %d with defaults (%d skipped), %d filled (%d skipped)\n", plain.packets, plain.skipped,
           filled.packets, filled.skipped);
    printf("skipped with defaults: %s\nskipped filled: %s\n", plain.skippedNames.c_str(),
           filled.skippedNames.c_str());
    // What stays out is no loss of a field: the codec itself refuses the made-up body.
    EXPECT_EQ(plain.skipped, 3) << plain.skippedNames;
    EXPECT_EQ(filled.skipped, 14) << filled.skippedNames;
    EXPECT_EQ(plain.packets + plain.skipped, 261);
}

TEST(ModSystem, PacketFieldsByName) {
    using namespace mods::packets;
    const auto id = IdOf("set_time");
    ASSERT_TRUE(id);
    const std::vector<perlin::abi::PacketField> time{{"time", "", "6000"}};
    const auto body = Encode(*id, time);
    ASSERT_TRUE(body);
    proto2259::SetTimePacket packet;
    net::ReadStream in(body->bytes.data(), body->bytes.size());
    ASSERT_TRUE(Read(in, packet));
    EXPECT_EQ(packet.time, 6000);
    const auto fields = Decode(*id, body->bytes);
    ASSERT_TRUE(fields);
    ASSERT_EQ(fields->size(), 1u);
    EXPECT_EQ((*fields)[0].path, "time");
    EXPECT_EQ((*fields)[0].type, "i32");
    bool readable = false;
    const std::vector<perlin::abi::PacketField> later{{"time", "", "7"}}, wrong{{"tyme", "", "7"}},
        words{{"time", "", "soon"}};
    EXPECT_TRUE(Edit(*id, body->bytes, later, readable));
    EXPECT_FALSE(Edit(*id, body->bytes, wrong, readable));
    EXPECT_FALSE(Edit(*id, body->bytes, words, readable));
    EXPECT_TRUE(readable);
    auto longer = body->bytes;
    longer.push_back(1);
    EXPECT_FALSE(Edit(*id, longer, later, readable));
    EXPECT_FALSE(readable) << "bytes that no field covers would be lost";
    EXPECT_FALSE(Known(100000));
    EXPECT_FALSE(IdOf("no_packet"));
}

TEST(ModSystem, FingersOnScreen) {
    platform::SdlDevices devices;
    devices.NoteFinger({7, 10, 20, 0.5f}, true);
    devices.NoteFinger({8, 1, 2, 1}, true);
    devices.NoteFinger({7, 30, 40, 0.5f}, true);
    auto fingers = devices.Fingers();
    ASSERT_EQ(fingers.size(), 2u);
    EXPECT_FLOAT_EQ(fingers[0].x, 30);
    devices.NoteFinger({7, 30, 40, 0}, false);
    fingers = devices.Fingers();
    ASSERT_EQ(fingers.size(), 1u);
    EXPECT_EQ(fingers[0].id, 8u);
    devices.ForgetFingers();
    EXPECT_TRUE(devices.Fingers().empty());
}

TEST(ModSystem, AccountScreensStayPrivate) {
    Player p;
    int heard = 0;
    p.hooks->action = [&](Action, const Binding&, bool, bool) {
        return ++heard > 0;
    };
    p.hooks->screen = [&](const InputEvent&) {
        return ++heard > 0;
    };
    p.Watch();
    p.input.SetTextMode(true);
    p.Frame();
    p.manager.SetPrivateScreen(true);
    p.input.OnKeyDown('E');
    p.input.OnKeyUp('E');
    p.input.OnMouseDown(Mouse::Left, false);
    p.input.OnMouseUp(Mouse::Left, false);
    p.Frame();
    EXPECT_EQ(heard, 0);
    p.manager.SetPrivateScreen(false);
    p.input.OnKeyDown('E');
    p.Frame();
    EXPECT_GT(heard, 0);
}

// The services themselves are never called here: a test may run on the desktop of a player.
TEST(ModSystem, DesktopTexts) {
    EXPECT_EQ(platform::LocalFileOf("file:///a%20b/c.png"), "/a b/c.png");
    EXPECT_EQ(platform::LocalFileOf("file://localhost/a"), "/a");
    EXPECT_EQ(platform::LocalFileOf("https://example.invalid/a.png"), "");
    EXPECT_EQ(platform::LocalFileOf("file://other/a.png"), "");
    EXPECT_EQ(platform::LocalFileOf("file:///a%00b"), "");
    EXPECT_EQ(platform::SpeechBlock("one\n.two"), "one\r\n..two\r\n.\r\n");
    EXPECT_EQ(platform::SpeechBlock(".\r\nQUIT"), "..\r\nQUIT\r\n.\r\n");
}
