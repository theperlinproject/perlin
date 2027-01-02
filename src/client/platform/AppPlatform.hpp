#pragma once
#include "client/ui/StartupScreen.hpp"
#include "client/systems/gfx/RenderSurface.hpp"
#include "client/systems/config/FullscreenResolution.hpp"

#include <map>
#include <mutex>
#include <vector>
#include <atomic>
#include <cstdint>
#include <memory>
#include <string>

namespace perlin {
    class RenderContext;
    struct TouchState;
    struct TouchPlace;
}
namespace perlin::platform {
    class DeviceAccess;
}

class AppPlatform : public perlin::RenderSurface {
public:
    virtual ~AppPlatform() = default;

    virtual bool Initialize() = 0;
    virtual void Run() = 0;
    virtual void Shutdown() = 0;

    virtual void SetCursorCaptured(bool captured) {
        (void)captured;
    }

    virtual void SetFullscreen(bool fullscreen, perlin::display::FullscreenMode mode = {}) {
        (void)fullscreen;
        (void)mode;
    }
    virtual perlin::display::FullscreenModes GetFullscreenModes() const {
        return {};
    }
    virtual bool IsFullscreen() const {
        return false;
    }

    virtual void PumpFrame() {}
    virtual void StartupProgress(perlin::ui::StartupStage) {}
    virtual void ReleaseStartupSurface() {}
    // Called on the render thread; native window work must be deferred to the event thread.
    virtual void OnRendererReady() {}

    virtual void SetTitle(const std::string& title) {
        (void)title;
    }

    virtual bool ConfirmDialog(const std::string& title, const std::string& message) {
        (void)title;
        (void)message;
        return false;
    }

    virtual void CloseSignIn() {}
    virtual bool TouchEditing() const {
        return false;
    }
    virtual void ShowSignInCode(const std::string& url, const std::string& code) {
        (void)url;
        (void)code;
    }

    virtual void SetClipboard(const std::string& text) {
        (void)text;
    }
    virtual std::string GetClipboard() {
        return {};
    }
    virtual double DisplayRefreshHz() {
        return 0.0;
    }
    // A phone that shows the game on a monitor.
    virtual bool OnExternalScreen() const {
        return false;
    }
    virtual bool WindowFocused() const {
        return true;
    }
    // Gamepads, sensors, the pointer and the on-screen keyboard, where the platform has them.
    virtual perlin::platform::DeviceAccess* Devices() {
        return nullptr;
    }
    // Fraction of the window height covered by a mobile on-screen keyboard (0..1).
    virtual float KeyboardInsetFraction() const {
        return 0.0f;
    }
    virtual void Vibrate(int milliseconds) {
        (void)milliseconds;
    }
    virtual void OpenUrl(const std::string& url) {
        (void)url;
    }
    // Shows how far a video export is while the window itself stands still. No text ends it.
    virtual void ShowExportProgress(const std::string& text, float fraction) {
        (void)text;
        (void)fraction;
    }
    // Whether the user pressed Cancel there since the last call.
    virtual bool TakeExportCancel() {
        return false;
    }
    // Puts a finished file where the pictures and videos of the device are. False without such a place.
    virtual bool PublishMedia(const std::string& path) {
        (void)path;
        return false;
    }
    virtual void ShowMedia(const std::string& path) {
        (void)path;
    }
    virtual bool PickFile(const std::string& kind) {
        (void)kind;
        return false;
    }

    virtual void SetTouchState(const perlin::TouchState& state) {
        (void)state;
    }
    virtual bool TakeTouchLayout(std::map<std::string, perlin::TouchPlace>& out) {
        (void)out;
        return false;
    }
    virtual void DrawTouchOverlay(perlin::RenderContext& renderer) {
        (void)renderer;
    }

    virtual void DrawPointerOverlay(perlin::RenderContext& renderer) {
        (void)renderer;
    }

    virtual std::unique_ptr<perlin::RenderContext> CreateRenderContext() = 0;

    void PushDropped(const std::string& path) {
        std::lock_guard lock(dropMutex);
        droppedFiles.push_back(path);
    }
    std::vector<std::string> TakeDropped() {
        std::lock_guard lock(dropMutex);
        std::vector<std::string> out;
        out.swap(droppedFiles);
        return out;
    }

    std::atomic<bool> isRunning{true};
    std::atomic<int> exitCode{0};

private:
    std::mutex dropMutex;
    std::vector<std::string> droppedFiles;
};
