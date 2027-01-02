"""Check the mobile packaging and SDL wiring without running a mobile toolchain."""
from pathlib import Path
import plistlib
import xml.etree.ElementTree as ET

root = Path(__file__).resolve().parents[2]
android = root / "platforms/android/app/src/main"
manifest = ET.parse(android / "AndroidManifest.xml")
name = "{http://schemas.android.com/apk/res/android}name"
required = "{http://schemas.android.com/apk/res/android}required"
features = {item.get(name): item.get(required) for item in manifest.findall("uses-feature")}
for feature in ("touchscreen", "microphone", "gamepad", "vulkan.version"):
    assert features["android.hardware." + feature] == "false"
permissions = {item.get(name) for item in manifest.findall("uses-permission")}
assert "android.permission.RECORD_AUDIO" in permissions
activities = {item.get(name): item for item in manifest.findall("application/activity")}
changes = activities[".PerlinActivity"].get("{http://schemas.android.com/apk/res/android}configChanges")
assert {"density", "orientation", "screenSize"} <= set(changes.split("|"))
activity = (android / "java/io/perlin/client/PerlinActivity.java").read_text()
assert "handleInstallStatus(getIntent())" in activity and "handleInstallStatus(intent)" in activity
assert "installer.abandonSession(id)" in activity
assert "OpenableColumns.DISPLAY_NAME" in activity
assert "visible.bottom - location[1]" in activity
created = activity.split("public void surfaceCreated(", 1)[1].split("}", 1)[0]
rate = (android / "java/io/perlin/client/ScreenRate.java").read_text()
assert "screenRate.ask(" in created and "surface.setFrameRate(" in rate
assert 'dialog.setContentView(R.layout.eula_dialog)' in activity
assert 'messageboxSelection[0] = choice' in activity and 'messageboxSelection.notifyAll()' in activity
layout = ET.parse(android / "res/layout/eula_dialog.xml").getroot()
attr = "{http://schemas.android.com/apk/res/android}"
above, actions, below = layout
assert layout.get(attr + "orientation") == "vertical" and layout.get(attr + "gravity") == "center_horizontal"
for area in (above, below):
    assert area.tag == "ScrollView" and area.get(attr + "layout_height") == "0dp"
    assert area.get(attr + "layout_weight") == "1"
assert actions.get(attr + "orientation") == "horizontal" and actions.get(attr + "layout_height") == "48dp"
assert len(actions) == 2 and all(b.tag == "Button" and b.get(attr + "layout_weight") == "1" for b in actions)

ios = plistlib.loads((root / "platforms/ios/Info.plist.in").read_bytes())
assert ios["NSMicrophoneUsageDescription"].strip()
assert ios["UIDeviceFamily"] == [1, 2]
assert "metal" in ios["UIRequiredDeviceCapabilities"]
platform = root / "src/client/platform"
picker = (platform / "ios/DocumentPicker.mm").read_text()
assert "SDL_PROP_WINDOW_UIKIT_WINDOW_POINTER" in picker and "dataWithContentsOfURL" not in picker
sdl = "\n".join((platform / "sdl" / name).read_text()
                for name in ("SdlAppPlatform.cpp", "SdlDialogs.cpp", "SdlInput.cpp", "SdlWindow.cpp"))
assert sdl.count("StageMobileImport(") == 2
assert '"documentName"' in sdl and "String documentName(String uri)" in activity
pump = sdl.split("void AppPlatform_SDL::PumpFrame()", 1)[1].split("void AppPlatform_SDL::Run()", 1)[0]
assert pump.index("SDL_LockProperties") < pump.index("SDL_PROP_WINDOW_ANDROID_WINDOW_POINTER") < \
    pump.index("RetainAndroidWindow") < pump.index("SDL_UnlockProperties")
assert "SDL_EVENT_WINDOW_SAFE_AREA_CHANGED" in sdl and "SDL_GetWindowSafeArea" in sdl
assert "input->TextMode() && !input->Keyboard()" in sdl
assert "if (!text)" in pump and pump.index("if (!text)") < pump.index("ReleasePadClick(in)")
assert "wantSoft = wantText && in.Keyboard()" in pump
assert "SDL_HINT_ANDROID_BLOCK_ON_PAUSE" in sdl
screens = (root / "src/client/application/WorldRender.cpp").read_text()
for page in ("Worlds", "CreateWorld", "EditWorld", "SuperflatWorld"):
    assert "Page::" + page in screens
assert "title.createFocus == title.createTab" in screens and "title.worldSearchFocus" in screens
assert "inventory.wantsKeyboard" in screens and "title.accountPanel.focused" in screens
assert "pause.WantsKeyboard()" in screens and "replayStudio.WantsKeyboard()" in screens
pause = (root / "src/client/screen/screens/pause/PauseScreenMenu.cpp").read_text()
fields = pause.split("bool PauseScreen::WantsKeyboard()", 1)[1].split("void PauseScreen::Leave", 1)[0]
for field in ("typingRow >= 0", "panel.focused", "browser.focused", "wardrobe.panel.Typing()", "gallery.focus"):
    assert field in fields, field
inventory = (root / "src/client/screen/screens/inventory/InventoryScreen.cpp").read_text()
assert "wantsKeyboard = (searching && (!platform::kMobile || page->typing)) || windowTyping" in \
    " ".join(inventory.split())
# A box waits for a tap, and the first start asks for the safe area.
assert "(box && title.typing)" in screens
title = (root / "src/client/screen/screens/title/TitleController.cpp").read_text()
assert "title.typing = !platform::kMobile || title::IsTextBox(element)" in title
assert title.index("AsksForSafeArea())") < title.index("ports.TakeReportNews())")
gpu = (root / "src/client/systems/renderer/gpu/context/RenderContextRhi.cpp").read_text()
fallback = gpu.split("else if (order.empty())", 1)[1].split("#elif defined(__EMSCRIPTEN__)", 1)[0]
ios_fallback, android_fallback = fallback.split("#elif defined(__ANDROID__)")
assert "conduit::api::metal" in ios_fallback and "conduit::api::vulkan" not in ios_fallback
assert android_fallback.index("conduit::api::gles") < android_fallback.index("!platform::kAndroidArm32") < \
    android_fallback.index("conduit::api::vulkan")
# The host policy test cannot cover Android-only startup and per-frame wiring.
client = root / "src/client"
# The HUD must use the pack sprites even when the editor's menu plate is available.
touch = (client / "systems/input/TouchControlsRender.cpp").read_text()
hotbar, top = touch.split("if (i == Inventory && hotbarH > 0.0f)", 1)[1].split("const bool topBar", 1)
assert hotbar.index("nine(") < hotbar.index("Plate(")
assert "InvButtonP" in hotbar and "icon(Elipses, l.cx, l.cy," in hotbar
top = top.split("case Jump:", 1)[0]
assert "guiTop.Quad(" in top and "frame(l, active, i == Perspective" in top
assert "Plate(" not in top
app = (client / "application/ClientApplication.cpp").read_text()
load = app.split("void ClientApplication::loadConfiguration()", 1)[1].split("runningRenderer =", 1)[0]
assert load.index("Options::Load()") < load.index("#ifdef __ANDROID__") < load.index("LowMemoryAndroid()") < \
    load.index("ApplyLowMemoryAndroidDefaults()")
options = (client / "systems/config/Options.cpp").read_text()
assert "std::max(o.mobileTune, 5)" in options and "stored.mobileTune = mobileTune" in options
params = (client / "features/worldview/FrameParamsBuilder.cpp").read_text()
assert "!f.live && !stage.loop.previewLevel && !options.upscalerUserSelected" in params
assert gpu.index("if (platform::LowMemoryAndroid())") < gpu.index("gpu.Init(s, pack, &error)")
assert "std::min<uint64_t>(s.terrainPageBytes, 16ull << 20)" in gpu
print("Mobile packaging and source checks passed")
