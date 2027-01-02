#include "client/screen/screens/ScreenSupport.hpp"
#include "client/systems/config/Options.hpp"
#include "client/systems/input/Input.hpp"
#include "client/systems/input/InputManager.hpp"
#include "client/systems/input/MenuStick.hpp"

#include "util/EnvVar.hpp"
#include "util/Paths.hpp"
#include "util/FileIo.hpp"
#include "../support/SavedEnvironment.hpp"
#include <gtest/gtest.h>
#include <chrono>
#include <filesystem>
#include <cstdio>
#include <utility>

using namespace perlin;

namespace {
    TEST(InputPress, SharedBinding) {
        Input input;
        Options options;
        InputManager manager(input, options);
        input.SetCaptured(true);
        for (auto key :
             {Binding::KeyboardKey('V'), Binding::MouseButton(Mouse::Middle), Binding::PadButton(Pad::Y)}) {
            const bool pad = key.device == Binding::Device::Gamepad;
            const bool mouse = key.device == Binding::Device::Mouse;
            for (auto action : {Action::Jump, Action::Sprint}) {
                if (pad)
                    options.SetPadKey(action, key);
                else
                    options.SetKey(action, key);
            }
            if (pad)
                input.OnPadDown(key.code);
            else if (mouse)
                input.OnMouseDown(key.code);
            else
                input.OnKeyDown(key.code);
            manager.Poll();
            for (auto action : {Action::Jump, Action::Sprint}) {
                EXPECT_TRUE(manager.Pressed(action));
                EXPECT_TRUE(manager.IsDown(action));
            }
            manager.Poll();
            for (auto action : {Action::Jump, Action::Sprint}) {
                EXPECT_FALSE(manager.Pressed(action));
                EXPECT_TRUE(manager.IsDown(action));
            }
            if (pad)
                input.OnPadUp(key.code);
            else if (mouse)
                input.OnMouseUp(key.code);
            else
                input.OnKeyUp(key.code);
            manager.Poll();
            for (auto action : {Action::Jump, Action::Sprint})
                EXPECT_FALSE(manager.IsDown(action));
        }
    }

    TEST(InputPress, DeviceCodeBounds) {
        Input input;
        input.OnKeyDown(0x141);
        EXPECT_TRUE(input.IsKeyDown('A'));
        input.OnKeyUp('A');
        EXPECT_FALSE(input.IsKeyDown(0x141));

        input.OnMouseDown(7);
        EXPECT_TRUE(input.IsMouseDown(7));
        EXPECT_TRUE(input.IsMouseDown(15));
        input.OnMouseUp(15);
        EXPECT_TRUE(input.IsMouseDown(7));
        input.OnMouseUp(7);
        EXPECT_FALSE(input.IsMouseDown(7));
        input.OnMouseDown(8);
        EXPECT_FALSE(input.IsMouseDown(Mouse::Left));

        input.OnPadDown(63);
        EXPECT_TRUE(input.IsPadDown(63));
        input.OnPadUp(-1);
        EXPECT_TRUE(input.IsPadDown(63));
        EXPECT_FALSE(input.IsPadDown(-1));
        input.OnPadDown(64);
        EXPECT_FALSE(input.IsPadDown(64));
        EXPECT_FALSE(input.IsPadDown(0));

        InputEvent event;
        for (const auto& [type, code] :
             {std::pair{InputEvent::KeyDown, 0x141}, std::pair{InputEvent::KeyUp, int('A')},
              std::pair{InputEvent::MouseDown, 7}, std::pair{InputEvent::MouseUp, 7},
              std::pair{InputEvent::PadDown, 63}}) {
            EXPECT_TRUE(input.events.try_dequeue(event));
            EXPECT_EQ(event.type, type);
            EXPECT_EQ(event.key, code);
        }
        EXPECT_FALSE(input.events.try_dequeue(event));
    }

    struct Frame {
        bool press = false;
        bool repeat = false;
    };

    Frame SampleUseButton(const InputManager& manager) {
        const bool pressed = manager.Pressed(Action::Use);
        return {pressed, manager.IsDown(Action::Use) && !pressed};
    }

    TEST(InputPress, PasteModifiers) {
        // Release the modifier before polling, as can happen with a quick paste.
        for (int modifier : {Key::Control, Key::LeftWin, Key::RightWin}) {
            Input input;
            Options options;
            InputManager manager(input, options);
            input.SetTextMode(true);
            input.OnKeyDown(modifier);
            input.OnKeyDown('V');
            input.OnKeyUp('V');
            input.OnKeyUp(modifier);
            input.OnKeyDown('V');
            manager.Poll();
            const auto typed = manager.TakeTyped();
            EXPECT_EQ(typed.size(), 3);
            if (typed.size() == 3) {
#ifdef __APPLE__
                EXPECT_TRUE(typed[1].ctrl);
#else
                EXPECT_EQ(typed[1].ctrl, (modifier == Key::Control));
#endif
                EXPECT_EQ(typed[1].key, 'V');
                EXPECT_FALSE(typed[1].character);
                EXPECT_FALSE(typed[2].ctrl);
            }
        }
    }

    TEST(InputPress, EveryKeyOfAnActionWorks) {
        Input input;
        Options options;
        InputManager manager(input, options);
        auto& jump = options.alternateKeys[static_cast<size_t>(Action::Jump)];
        SetAlternate(jump, 0, Binding::KeyboardKey('G'));
        SetAlternate(jump, 1, Binding::PadButton(Pad::Guide));
        for (const int key : {static_cast<int>(Key::Space), static_cast<int>('G')}) {
            input.OnKeyDown(key);
            manager.Poll();
            EXPECT_TRUE(manager.Pressed(Action::Jump)) << key;
            EXPECT_TRUE(manager.IsDown(Action::Jump)) << key;
            input.OnKeyUp(key);
            manager.Poll();
            EXPECT_FALSE(manager.IsDown(Action::Jump)) << key;
        }
        InputManager::Typed typed{};
        typed.key = 'G';
        typed.mouse = -1;
        EXPECT_TRUE(screen::MatchesBinding(options, typed, Action::Jump));
        typed.character = true;
        EXPECT_FALSE(screen::MatchesBinding(options, typed, Action::Jump));
    }

    TEST(InputPress, FurtherKeysAreReplacedAndRemoved) {
        const auto g = Binding::KeyboardKey('G'), h = Binding::KeyboardKey('H');
        const auto side = Binding::MouseButton(Mouse::Forward), pad = Binding::PadButton(Pad::Guide);
        using Keys = std::vector<Binding>;
        Keys keys;
        SetAlternate(keys, 0, g);
        SetAlternate(keys, 1, pad);
        SetAlternate(keys, 2, g);
        EXPECT_EQ(keys, (Keys{g, pad})) << "a key is listed once";
        SetAlternate(keys, 0, g);
        EXPECT_EQ(keys, (Keys{g, pad})) << "the same key again changes nothing";
        SetAlternate(keys, 0, h);
        EXPECT_EQ(keys, (Keys{h, pad}));
        ReplaceAlternates(keys, {side, Binding::PadButton(Pad::A)}, false);
        EXPECT_EQ(keys, (Keys{pad, side})) << "the page of the keyboard leaves the controller alone";
        ReplaceAlternates(keys, {}, true);
        EXPECT_EQ(keys, Keys{side});
        SetAlternate(keys, 0, {});
        EXPECT_TRUE(keys.empty());
        for (int i = 0; i < 20; ++i)
            SetAlternate(keys, keys.size(), Binding::KeyboardKey('A' + i));
        EXPECT_EQ(keys.size(), kMaxAlternates);
    }

#ifndef PERLIN_UWP
    TEST(InputPress, OptionPersistence) {
        namespace fs = std::filesystem;
        const auto root = fs::temp_directory_path() /
                          ("perlin-emote-settings-" +
                           std::to_string(std::chrono::steady_clock::now().time_since_epoch().count()));
        EXPECT_TRUE(fs::create_directory(root));
        const test::SavedEnvironment environment{"PERLIN_DATA_DIR"};
        EXPECT_TRUE(env::Set("PERLIN_DATA_DIR", root.string()));
        EXPECT_EQ(fs::path(paths::DataDir()), root);
        auto options = Options::Load();
        EXPECT_EQ(options.renderingStyle, "java");
        EXPECT_FALSE(options.BedrockLighting());
        options.renderingStyle = "bedrock";
        options.androidThermalThreshold = 2;
        options.androidThermalFps = 75;
        options.uiMotion.chat.Select(2);
        options.uiMotion.panels[0].enabled = false;
        EXPECT_FALSE(options.betterUiAnimations);
        options.betterUiAnimations = true;
        options.uiMotion.pause.enabled = false;
        options.uiMotion.wheel.values[motion::OpenTime] = 360;
        options.uiMotion.hud.travel = 165;
        options.Save();
        const auto styled = Options::Load();
        EXPECT_EQ(styled.androidThermalThreshold, 2);
        EXPECT_EQ(styled.androidThermalFps, 75);
        EXPECT_TRUE(styled.betterUiAnimations);
        EXPECT_EQ(styled.uiMotion, options.uiMotion);
        EXPECT_TRUE(styled.BedrockRendering());
        EXPECT_TRUE(styled.BedrockLighting());
        EXPECT_FALSE(options.ActiveBetterGrass());
        options.ActiveBetterGrass() = true;
        options.renderingStyle = "java";
        EXPECT_FALSE(options.BedrockLighting() || options.BetaLighting());
        EXPECT_FALSE(options.ActiveBetterGrass());
        options.Save();
        auto profiles = Options::Load();
        EXPECT_FALSE(profiles.BedrockLighting());
        EXPECT_FALSE(profiles.ActiveBetterGrass());
        profiles.renderingStyle = "bedrock";
        EXPECT_TRUE(profiles.BedrockLighting());
        EXPECT_TRUE(profiles.ActiveBetterGrass());
        {
            Options exporting = options;
            exporting.savedShaderPack = std::exchange(exporting.shaderPack, "for the export");
            exporting.savedSceneDistance = std::exchange(exporting.renderDistance, 32);
            exporting.Save();
            const auto kept = Options::Load();
            EXPECT_EQ(kept.shaderPack, options.shaderPack);
            EXPECT_EQ(kept.renderDistance, options.renderDistance);
        }
        EXPECT_EQ(options.emotePages[0][0], emotes::Id::Wave);
        options.SetKey(Action::Forward, Binding::KeyboardKey('V'));
        options.SetKey(Action::Sprint, Binding::KeyboardKey('V'));
        options.SetKey(Action::Jump, {});
        options.SetKey(Action::Attack, {});
        options.SetPadKey(Action::Jump, {});
        options.touchScale = 1.5f;
        options.touchAutoSprint = false;
        options.touchLayout["jump"].hidden = true;
        options.safeArea = {.width = 0.9f, .height = 0.95f, .right = 0.05f, .chosen = true};
        options.Save();
        const auto loaded = Options::Load();
        EXPECT_EQ(loaded.GetKey(Action::Forward), Binding::KeyboardKey('V'));
        EXPECT_EQ(loaded.GetKey(Action::Sprint), Binding::KeyboardKey('V'));
        EXPECT_EQ(loaded.touchScale, 1.5f);
        EXPECT_FALSE(loaded.touchAutoSprint);
        EXPECT_TRUE(loaded.touchLayout.at("jump").hidden);
        EXPECT_EQ(loaded.safeArea, options.safeArea);
        EXPECT_FALSE(loaded.BedrockRendering());
        EXPECT_FALSE(loaded.BedrockLighting());
        EXPECT_EQ(loaded.GetKey(Action::Jump).device, Binding::Device::None);
        EXPECT_EQ(loaded.GetKey(Action::Attack).device, Binding::Device::None);
        EXPECT_EQ(loaded.GetPadKey(Action::Jump).device, Binding::Device::None);
        options.emotePages = {};
        options.emotePages[0][7] = emotes::Id::Wave;
        options.emotePages.back()[3] = emotes::Id::Robot;
        options.Save();
        EXPECT_EQ(Options::Load().emotePages, options.emotePages);
        options.emotePages = {};
        options.Save();
        EXPECT_EQ(Options::Load().emotePages, options.emotePages);
        const auto mainFile = root / "options.json";
        const auto staging = root / "options.json.tmp";
        const auto defaults = Options{};
        EXPECT_TRUE(file::Write(mainFile, R"({"lightingStyle":"bedrock"})"));
        const auto legacy = Options::Load();
        EXPECT_EQ(legacy.androidThermalFps, defaults.androidThermalFps);
        EXPECT_EQ(legacy.uiMotion, defaults.uiMotion);
        EXPECT_EQ(legacy.renderingStyle, "java");
        EXPECT_FALSE(legacy.BedrockLighting());
        EXPECT_TRUE(file::Write(mainFile, R"({"renderingStyle":"unknown"})"));
        EXPECT_EQ(Options::Load().renderingStyle, "java");
        EXPECT_TRUE(file::Write(mainFile, R"({"language":"fr_FR","touchDpad":false,"unknownOption":1})"));
        const auto partial = Options::Load();
        EXPECT_TRUE(file::Write(mainFile,
                                R"({"version":6,"padKeys":{"key.drop":"pad.x",)"
                                R"("key.swapOffhand":"pad.dpad_down","key.command":"pad.dpad_left",)"
                                R"("key.emotes":"","key.jump":"pad.b"}})"));
        const auto movedButtons = Options::Load();
        EXPECT_EQ(movedButtons.GetPadKey(Action::Drop), Binding::PadButton(Pad::DpadDown));
        EXPECT_EQ(movedButtons.GetPadKey(Action::SwapOffhand), Binding::PadButton(Pad::X));
        EXPECT_EQ(movedButtons.GetPadKey(Action::Jump), Binding::PadButton(Pad::B));
        EXPECT_TRUE(file::Write(mainFile, R"({"version":6,"padKeys":{"key.drop":"pad.x",)"
                                          R"("key.swapOffhand":"pad.y","key.command":"pad.dpad_left"}})"));
        EXPECT_EQ(Options::Load().GetPadKey(Action::Drop), Binding::PadButton(Pad::X))
            << "a player who chose a button keeps theirs";
        EXPECT_TRUE(file::Write(mainFile, R"({"version":7,"zoom":{"hideHand":true}})"));
        auto zoomed = Options::Load();
        EXPECT_FALSE(zoomed.zoom.hideHand) << "the old default is not a choice";
        zoomed.zoom.hideHand = true;
        zoomed.Save();
        EXPECT_TRUE(Options::Load().zoom.hideHand);
        EXPECT_TRUE(file::Write(mainFile, R"({"version":8,"padDeadzone":0.15})"));
        auto sticks = Options::Load();
        EXPECT_EQ(sticks.padDeadzone, 0.0f) << "the old default is not a choice";
        sticks.padDeadzone = 0.15f;
        sticks.SetMouseSlider(0.0f);
        sticks.padCursorSensitivity = 0.5f;
        sticks.Save();
        EXPECT_EQ(Options::Load().padDeadzone, 0.15f);
        EXPECT_EQ(Options::Load().padCursorSensitivity, 0.5f);
        EXPECT_EQ(Options::Load().MouseSlider(1920), 0.0f);
        EXPECT_TRUE(file::Write(mainFile, R"({"version":8,"padDeadzone":0.3})"));
        EXPECT_EQ(Options::Load().padDeadzone, 0.3f);
        EXPECT_TRUE(file::Write(mainFile, R"({"version":9,"touchHoldDelay":0.3})"));
        EXPECT_EQ(Options::Load().touchHoldDelay, 0.4f) << "the old default is not a choice";
        EXPECT_TRUE(file::Write(mainFile, R"({"version":10,"touchHoldDelay":0.3})"));
        EXPECT_EQ(Options::Load().touchHoldDelay, 0.3f);
        EXPECT_EQ(partial.language, "fr_FR");
        EXPECT_FALSE(partial.touchDpad) << "the touch options stay at the top of the file";
        EXPECT_EQ(partial.fov, defaults.fov);
        EXPECT_EQ(partial.mouseSensitivity, defaults.mouseSensitivity);
#ifndef PERLIN_MOBILE
        EXPECT_EQ(partial.resourcePackDir, (root / "resourcepacks").string());
#endif
        EXPECT_TRUE(file::Write(mainFile, R"({"language":"fr_FR"})"));
        EXPECT_TRUE(file::Write(staging, R"({"language":"de_DE","fov":81})"));
        EXPECT_EQ(Options::Load().language, "fr_FR");
        EXPECT_TRUE(file::Write(mainFile, R"({"language":"es_ES","mouseSensitivity":1.5,"fov":32,)"));
        const auto recovered = Options::Load();
        EXPECT_EQ(recovered.language, "de_DE");
        EXPECT_EQ(recovered.fov, 81);
        EXPECT_EQ(recovered.mouseSensitivity, defaults.mouseSensitivity);
        fs::remove(mainFile);
        EXPECT_EQ(Options::Load().fov, 81);
        EXPECT_TRUE(file::Write(staging, R"({"fov":31,)"));
        EXPECT_EQ(Options::Load().fov, defaults.fov);
        // A failed replace must leave the destination untouched.
        EXPECT_TRUE(fs::create_directory(mainFile));
        options.Save();
        EXPECT_TRUE(fs::is_directory(mainFile));
        EXPECT_FALSE(fs::exists(staging));
        fs::remove_all(root);
    }
#endif

    TEST(InputPress, TextModeBindings) {
        Input input;
        Options options;
        InputManager manager(input, options);
        input.OnKeyDown('B');
        manager.Poll();
        EXPECT_TRUE(manager.Pressed(Action::Emotes));
        input.SetTextMode(true);
        input.OnKeyRepeat('B');
        input.OnKeyUp('B');
        input.OnKeyDown('1');
        input.OnKeyUp('1');
        manager.Poll();
        EXPECT_FALSE(manager.Pressed(Action::Emotes));
        EXPECT_FALSE(manager.Pressed(Action::Hotbar1));
        const auto typed = manager.TakeTyped();
        ASSERT_EQ(typed.size(), 2);
        EXPECT_TRUE(typed[0].repeat);
        EXPECT_FALSE(typed[1].repeat);
        EXPECT_EQ(typed[1].key, '1');
        input.SetTextMode(false);
        options.SetKey(Action::Emotes, Binding::KeyboardKey('G'));
        input.OnKeyDown('G');
        manager.Poll();
        EXPECT_TRUE(manager.Pressed(Action::Emotes));
    }

    TEST(InputPress, TheButtonsThatChangeTheHeldItemCanMove) {
        Input input;
        Options options;
        options.mouseWheelHotbar = false;
        InputManager manager(input, options);
        const auto scrolled = [&](int button) {
            input.OnPadDown(button);
            input.OnPadUp(button);
            manager.Poll();
            return manager.HotbarScroll();
        };
        EXPECT_EQ(scrolled(Pad::LeftShoulder), 1.0f);
        EXPECT_EQ(scrolled(Pad::RightShoulder), -1.0f);
        options.SetPadKey(Action::Jump, Binding::PadButton(Pad::LeftShoulder));
        options.SetPadKey(Action::CycleItemLeft, Binding::PadButton(Pad::A));
        EXPECT_EQ(scrolled(Pad::LeftShoulder), 0.0f) << "a shoulder button only does what it is bound to";
        EXPECT_TRUE(manager.Pressed(Action::Jump));
        EXPECT_EQ(scrolled(Pad::A), 1.0f);
    }

    TEST(InputPress, DropModifiers) {
        Input input;
        Options options;
        options.SetKey(Action::Sprint, Binding::KeyboardKey('R'));
        InputManager manager(input, options);
        const int drop = options.GetKey(Action::Drop).code;
        input.OnKeyDown(Key::Control);
        input.OnKeyDown(drop);
        input.OnKeyUp(drop);
        input.OnKeyUp(Key::Control);
        manager.Poll();
        EXPECT_TRUE(manager.PressedWithControl(Action::Drop));
        input.OnKeyDown('R');
        input.OnKeyDown(drop);
        manager.Poll();
        EXPECT_TRUE(manager.Pressed(Action::Drop));
        EXPECT_FALSE(manager.PressedWithControl(Action::Drop));
        input.ReleaseAll();
        input.SetTextMode(true);
        input.OnKeyDown(Key::Control);
        input.OnKeyDown(drop);
        input.OnKeyUp(drop);
        input.OnKeyUp(Key::Control);
        manager.Poll();
        const auto typed = manager.TakeTyped();
        ASSERT_GE(typed.size(), 2);
        EXPECT_TRUE(typed[1].ctrl);
    }

    TEST(InputPress, MenuPointerEvents) {
        Input input;
        Options options;
        InputManager manager(input, options);
        input.SetTextMode(true);
        input.OnMouseMove(90, 70);
        input.OnMouseDown(Mouse::Left);
        manager.Poll({}, [](float x, float y) {
            return x == 90 && y == 70;
        });
        EXPECT_FALSE(input.IsMouseDown(Mouse::Left));
        EXPECT_FALSE(input.MenuPrimaryDown());
        EXPECT_TRUE(manager.TakeGuiButtons().empty());
        input.OnMouseUp(Mouse::Left);
        manager.Poll();
        EXPECT_TRUE(manager.TakeGuiButtons().empty());
        input.OnMouseMove(12, 34);
        input.OnKeyDown(Key::Shift);
        input.OnMouseDown(Mouse::Left);
        input.OnMouseMove(56, 78);
        input.OnKeyUp(Key::Shift);
        input.OnMouseUp(Mouse::Left);
        input.OnMouseDown(Mouse::Right);
        input.OnMouseUp(Mouse::Right);
        manager.Poll();
        EXPECT_FALSE(input.IsMouseDown(Mouse::Left));
        EXPECT_TRUE(input.MenuPrimaryDown());
        auto events = manager.TakeGuiButtons();
        EXPECT_EQ(events.size(), 5);
        if (events.size() == 5) {
            EXPECT_EQ(events[0].type, InputEvent::MouseDown);
            EXPECT_TRUE(events[0].shift);
            EXPECT_EQ(events[0].x, 12);
            EXPECT_EQ(events[1].type, InputEvent::MouseMove);
            EXPECT_EQ(events[1].x, 56);
            EXPECT_EQ(events[2].type, InputEvent::MouseUp);
            EXPECT_FALSE(events[2].shift);
            EXPECT_EQ(events[3].key, Mouse::Right);
            EXPECT_EQ(events[4].type, InputEvent::MouseUp);
        }
        EXPECT_TRUE(manager.TakeGuiButtons().empty());
        manager.Poll();
        EXPECT_FALSE(input.MenuPrimaryDown());
        input.RequestFocusPause();
        input.ReleaseAll();
        manager.Poll();
        EXPECT_TRUE(input.FocusPausePending());
        EXPECT_TRUE(input.TakeFocusPause());
        EXPECT_FALSE(input.TakeFocusPause());
    }

    TEST(InputPress, UseButtonPolling) {
        {
            Input input;
            Options options;
            InputManager manager(input, options);
            manager.Poll();
            input.OnMouseDown(Mouse::Right);
            const Frame clickedAfterPoll = SampleUseButton(manager);
            EXPECT_FALSE(clickedAfterPoll.press);
            EXPECT_FALSE(clickedAfterPoll.repeat);
            manager.Poll();
            const Frame next = SampleUseButton(manager);
            EXPECT_TRUE(next.press);
            EXPECT_FALSE(next.repeat);
            manager.Poll();
            const Frame held = SampleUseButton(manager);
            EXPECT_FALSE(held.press);
            EXPECT_TRUE(held.repeat);
            input.OnMouseUp(Mouse::Right);
            EXPECT_FALSE(manager.IsDown(Action::Use));
            manager.Poll();
            EXPECT_FALSE(manager.IsDown(Action::Use));
            EXPECT_FALSE(manager.Pressed(Action::Use));
        }
        {
            Input input;
            Options options;
            InputManager manager(input, options);
            int presses = 0, repeats = 0;
            for (int frame = 0; frame < 6; frame++) {
                manager.Poll();
                if (frame == 2)
                    input.OnMouseDown(Mouse::Right);
                if (frame == 5)
                    input.OnMouseUp(Mouse::Right);
                const Frame f = SampleUseButton(manager);
                presses += f.press;
                repeats += f.repeat;
            }
            EXPECT_EQ(presses, 1);
            EXPECT_EQ(repeats, 1);
        }
        {
            Input input;
            Options options;
            InputManager manager(input, options);
            input.OnMouseDown(Mouse::Right);
            input.OnMouseUp(Mouse::Right);
            manager.Poll();
            EXPECT_TRUE(manager.Pressed(Action::Use));
            EXPECT_FALSE(manager.IsDown(Action::Use));
        }
        {
            Input input;
            Options options;
            InputManager manager(input, options);
            input.OnMouseDown(Mouse::Right);
            manager.Poll();
            EXPECT_TRUE(manager.IsDown(Action::Use));
            input.ReleaseAll();
            manager.Poll();
            EXPECT_FALSE(manager.IsDown(Action::Use));
            input.OnMouseDown(Mouse::Right);
            EXPECT_FALSE(manager.IsDown(Action::Use));
            manager.Poll();
            EXPECT_TRUE(manager.Pressed(Action::Use));
            EXPECT_TRUE(manager.IsDown(Action::Use));
        }
    }

    TEST(InputPress, AttackPolling) {
        Input input;
        Options options;
        InputManager manager(input, options);
        input.OnMouseDown(Mouse::Left);
        EXPECT_FALSE(manager.IsDown(Action::Attack));
        manager.Poll();
        EXPECT_TRUE(manager.Pressed(Action::Attack));
        EXPECT_TRUE(manager.IsDown(Action::Attack));
        input.OnKeyDown(options.GetKey(Action::Forward).code);
        EXPECT_TRUE(manager.IsDown(Action::Forward));
    }

    TEST(InputPress, MouseFilters) {
        Input input;
        Options options;
        InputManager manager(input, options);
        input.SetCaptured(true);
        int downs = 0, ups = 0;
        auto filter = [&](int button, bool down, float, float) {
            EXPECT_EQ(button, Mouse::Left);
            if (down)
                ++downs;
            else
                ++ups;
            return true; // only the down edge is cancellable
        };
        for (int i = 0; i < 3; ++i) {
            input.OnMouseDown(Mouse::Left);
            input.OnMouseDown(Mouse::Left); // duplicate backend notification
            input.OnMouseUp(Mouse::Left);
        }
        manager.Poll(filter);
        EXPECT_EQ(downs, 3);
        EXPECT_EQ(ups, 3);
        EXPECT_FALSE(manager.Pressed(Action::Attack));
        EXPECT_FALSE(manager.IsDown(Action::Attack));
        input.OnMouseDown(Mouse::Left);
        manager.Poll(filter);
        manager.Poll();
        EXPECT_EQ(downs, 4);
        EXPECT_FALSE(manager.IsDown(Action::Attack));
        input.OnMouseUp(Mouse::Left);
        manager.Poll(filter);
        input.OnMouseDown(Mouse::Left);
        manager.Poll([](int, bool, float, float) {
            return false;
        });
        EXPECT_TRUE(manager.Pressed(Action::Attack));
        EXPECT_TRUE(manager.IsDown(Action::Attack));
        input.OnMouseUp(Mouse::Left);
        manager.Poll(filter);
        const int before = downs;
        input.OnMouseDown(Mouse::Left, false);
        manager.Poll(filter);
        EXPECT_EQ(downs, before);
        EXPECT_TRUE(manager.Pressed(Action::Attack));
        input.OnMouseUp(Mouse::Left, false);
        manager.Poll();
        input.SetCaptured(false);
        input.OnMouseDown(Mouse::Left);
        manager.Poll(filter);
        EXPECT_EQ(downs, before); // ordinary menus are not intercepted
        input.OnMouseUp(Mouse::Left);
        manager.Poll();
        input.SetCaptured(true);
        manager.SetPluginGrab(true, false);
        input.OnMouseDown(Mouse::Left);
        manager.Poll(filter);
        EXPECT_EQ(downs, before);
        EXPECT_FALSE(manager.Pressed(Action::Attack));
        EXPECT_EQ(manager.TakePluginInput().size(), 1);
    }

    TEST(InputPress, ThreeEscapesEndAPluginGrab) {
        for (const auto [mouse, keyboard] :
             {std::pair{true, true}, std::pair{false, true}, std::pair{true, false}}) {
            Input input;
            Options options;
            InputManager manager(input, options);
            input.SetCaptured(true);
            manager.SetPluginGrab(mouse, keyboard);
            for (int press = 1; press <= 3; ++press) {
                EXPECT_FALSE(manager.TakeGrabFailsafe());
                input.OnKeyDown(Key::Escape);
                input.OnKeyUp(Key::Escape);
                manager.Poll();
                EXPECT_EQ(!manager.TakePluginInput().empty(), keyboard)
                    << "the plugin sees every Escape, also the last one";
            }
            EXPECT_TRUE(manager.TakeGrabFailsafe());
        }
    }

    TEST(InputPress, InjectedSprint) {
        Input input;
        Options options;
        InputManager manager(input, options);
        EXPECT_FALSE(manager.InjectedDown(Action::Sprint));
        input.OnKeyDown(options.GetKey(Action::Sprint).code);
        EXPECT_FALSE(manager.InjectedDown(Action::Sprint));
        manager.Hold(Action::Sprint, std::chrono::steady_clock::now() + std::chrono::seconds(1));
        EXPECT_TRUE(manager.InjectedDown(Action::Sprint));
        manager.SetModFreeze(true);
        EXPECT_FALSE(manager.InjectedDown(Action::Sprint));
        manager.SetModFreeze(false);
        manager.SetBlocked(true);
        EXPECT_FALSE(manager.InjectedDown(Action::Sprint));
        manager.SetBlocked(false);
        manager.Hold(Action::Sprint, {});
        EXPECT_FALSE(manager.InjectedDown(Action::Sprint));
    }

    TEST(InputPress, ModButton) {
        Input input;
        Options options;
        InputManager manager(input, options);
        const auto later = std::chrono::steady_clock::now() + std::chrono::seconds(10);
        manager.HoldButton(Action::Use, later);
        manager.Poll();
        EXPECT_TRUE(manager.Pressed(Action::Use));
        EXPECT_TRUE(manager.IsDown(Action::Use));
        manager.HoldButton(Action::Use, later);
        manager.Poll();
        EXPECT_FALSE(manager.Pressed(Action::Use)); // renewing a hold is not another press
        EXPECT_TRUE(manager.IsDown(Action::Use));
        manager.HoldButton(Action::Use, {});
        manager.Poll();
        EXPECT_FALSE(manager.IsDown(Action::Use));
        manager.HoldButton(Action::Use, later);
        manager.Poll();
        EXPECT_TRUE(manager.Pressed(Action::Use));
        manager.HoldButton(Action::Attack, later);
        manager.SetBlocked(true);
        manager.Poll();
        manager.SetBlocked(false);
        EXPECT_FALSE(manager.Pressed(Action::Attack)); // a menu swallows the press
    }

    TEST(InputPress, TheQuickMoveButtonOfAGamepadClicksWithShift) {
        Input input;
        input.SetPadQuickMove(true);
        EXPECT_TRUE(input.QuickMoveHeld());
        input.OnMouseDown(Mouse::Left, false);
        input.OnMouseUp(Mouse::Left, false);
        input.SetPadQuickMove(false);
        input.OnMouseDown(Mouse::Right, false);
        InputEvent event;
        ASSERT_TRUE(input.events.try_dequeue(event));
        EXPECT_TRUE(event.shift);
        ASSERT_TRUE(input.events.try_dequeue(event));
        ASSERT_TRUE(input.events.try_dequeue(event));
        EXPECT_FALSE(event.shift) << "X takes half a stack";

        input.StepPadTab(1);
        input.StepPadTab(1);
        EXPECT_EQ(input.TakePadTabs(), 2);
        EXPECT_EQ(input.TakePadTabs(), 0);
    }

    TEST(MenuStick, ThePointerSpeedsUp) {
        input::MenuPointer pointer;
        EXPECT_FLOAT_EQ(pointer.move(1, 0, 1.0f, 0.1f).x, 5.2f) << "a fifth of the speed after 0.1 s";
        for (int i = 0; i < 4; ++i)
            pointer.move(1, 0, 1.0f, 0.1f);
        EXPECT_FLOAT_EQ(pointer.move(1, 0, 1.0f, 0.1f).x, 26.0f);
        EXPECT_FLOAT_EQ(pointer.move(0, -0.5f, 1.0f, 0.1f).y, -6.5f);
        EXPECT_FLOAT_EQ(pointer.move(0, 0, 1.0f, 0.1f).x, 0.0f);
        EXPECT_FLOAT_EQ(pointer.move(1, 0, 1.0f, 0.1f).x, 5.2f) << "and starts again after a rest";
        EXPECT_FLOAT_EQ(pointer.move(1, 0, 0.0f, 0.1f).x, 0.0f);
    }

    TEST(MenuStick, WithoutAPointerItSteps) {
        using Step = input::MenuStep;
        input::MenuSteps steps;
        EXPECT_FALSE(steps.update(0.2f, 0, 0.01f));
        EXPECT_EQ(steps.update(0.4f, 0.1f, 0.01f), Step::Right);
        EXPECT_FALSE(steps.update(0.4f, 0, 1.0f)) << "a light push does not repeat";
        EXPECT_EQ(steps.update(0, -0.9f, 0.01f), Step::Up);
        EXPECT_FALSE(steps.update(0, -0.9f, 0.2f));
        EXPECT_EQ(steps.update(0, -0.9f, 0.06f), Step::Up);
        EXPECT_FALSE(steps.update(0, -0.9f, 0.05f));
        EXPECT_EQ(steps.update(0, -0.9f, 0.05f), Step::Up);
        steps.update(0, 0, 0.01f);
        EXPECT_EQ(steps.update(0, 0.9f, 0.01f), Step::Down);
    }
}
