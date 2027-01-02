#pragma once
#include "util/Platform.hpp"
#include "client/platform/Application.hpp"
#include "client/systems/bindings/KeyMapping.hpp"
#include "client/systems/input/TouchControls.hpp"
#include "client/platform/AppPlatform.hpp"
#include "client/platform/sdl/ExportWindow.hpp"
#include "client/platform/sdl/SdlDevices.hpp"
#include "client/systems/input/Input.hpp"
#include "client/systems/input/MenuStick.hpp"
#include "client/platform/sdl/CursorCapturePolicy.hpp"
#include "client/platform/sdl/DisplayMetrics.hpp"
#include "client/platform/sdl/AndroidSurfaceState.hpp"

#include <atomic>
#include <chrono>
#include <map>
#include <memory>
#include <mutex>
#include <optional>
#include <string>
#include <utility>

struct SDL_Window;
union SDL_Event;
struct SDL_KeyboardEvent;
struct SDL_TextInputEvent;
struct SDL_MouseMotionEvent;
struct SDL_MouseButtonEvent;

class AppPlatform_SDL : public AppPlatform {
public:
    AppPlatform_SDL(perlin::LaunchArgs args, perlin::ApplicationFactory factory)
        : createApplication(std::move(factory)), args(std::move(args)) {}

    bool Initialize() override;
    bool IsHeadless() const override {
        return args.headless;
    }
    void Run() override;
    void Shutdown() override;
    void PumpFrame() override;
    void StartupProgress(perlin::ui::StartupStage stage) override;
    void ReleaseStartupSurface() override;
#if defined(_WIN32) && !defined(PERLIN_UWP)
    void OnRendererReady() override {
        startupRendererReady.store(true, std::memory_order_release);
    }
#endif

    perlin::NativeWindowInfo GetNativeWindowInfo() override;
    void GetFramebufferSize(int& width, int& height) override;
    void RenewRenderSurface() override;
    void SetTitle(const std::string& title) override;
    void ShowSignInCode(const std::string& url, const std::string& code) override;
    void CloseSignIn() override;
    bool TouchEditing() const override {
        return touch.Editing();
    }
    bool ConfirmDialog(const std::string& title, const std::string& message) override;
    std::unique_ptr<perlin::RenderContext> CreateRenderContext() override;
    void SetTouchState(const perlin::TouchState& state) override;
    bool TakeTouchLayout(std::map<std::string, perlin::TouchPlace>& out) override;
    void DrawTouchOverlay(perlin::RenderContext& renderer) override;
    void DrawPointerOverlay(perlin::RenderContext& renderer) override;

private:
    void HandleEvent(const SDL_Event& event);
    float PointerStep() const;
    bool IsTvPointerKey(const SDL_KeyboardEvent& key, perlin::Input* input) const;
    void OnFocusLost(const SDL_Event& event, perlin::Input* input);
    void OnGamepadAdded(const SDL_Event& event, perlin::Input* input);
    void OnGamepadRemoved(const SDL_Event& event, perlin::Input* input);
    void OnGamepadButton(const SDL_Event& event, perlin::Input* input);
    void OnKeyDown(const SDL_KeyboardEvent& key, perlin::Input* input);
    void OnKeyUp(const SDL_KeyboardEvent& key, perlin::Input* input);
    void OnTextInput(const SDL_TextInputEvent& text, perlin::Input* input);
    void OnMouseMotion(const SDL_MouseMotionEvent& motion, perlin::Input* input);
    void OnMouseButtonDown(const SDL_MouseButtonEvent& button, perlin::Input* input);
    void OnMouseButtonUp(const SDL_MouseButtonEvent& button, perlin::Input* input);
    void OnFinger(const SDL_Event& event, perlin::Input* input);
    void ApplyFinger(const perlin::FingerEvent& finger, perlin::Input& input);
    perlin::platform::DeviceAccess* Devices() override {
        return &devices;
    }
    float KeyboardInsetFraction() const override;
    perlin::platform::SdlDevices devices;
    void SetTouchMode(bool on);
    void MouseTakesOver();
    void PumpGamepad();
    struct SDL_Gamepad* gamepad = nullptr;
    bool padState[perlin::Pad::kCount] = {};
    void SetPadButton(perlin::Input& input, int code, bool pressed);
    // Clicks of the gamepad in menus.
    void PressPadClick(perlin::Input& input, int code);
    void ReleasePadClick(perlin::Input& input);
    void StepPointer(perlin::Input& input, int code);
    void NudgePointer(float dx, float dy);
    void SyncPadCursor(const perlin::Input& input);
    void ReleasePadButtons(perlin::Input& input);
    std::chrono::steady_clock::time_point padLast;
    float padScroll = 0.0f;
    // The system keeps the pointer on whole pixels.
    float pointerRestX = 0.0f, pointerRestY = 0.0f;
    perlin::input::MenuPointer padPointer;
    perlin::input::MenuSteps padSteps;
    void SetClipboard(const std::string& text) override;
    std::string GetClipboard() override;
    double DisplayRefreshHz() override;
    bool OnExternalScreen() const override {
        return externalScreen;
    }
    bool WindowFocused() const override;
    void Vibrate(int milliseconds) override;
    bool WindowMinimized() const override;
    void OpenUrl(const std::string& url) override;
    bool PickFile(const std::string& kind) override;
    void ShowExportProgress(const std::string& text, float fraction) override;
    bool TakeExportCancel() override;
    bool PublishMedia(const std::string& path) override;
    void ShowMedia(const std::string& path) override;
    perlin::platform::ExportWindow exportWindow;
    bool TakeSurfaceChanged() override;
    void SetCursorCaptured(bool captured) override;
    void SetFullscreen(bool fullscreen, perlin::display::FullscreenMode mode = {}) override;
    perlin::display::FullscreenModes GetFullscreenModes() const override;
#if !defined(PERLIN_UWP) && !defined(PERLIN_MOBILE) && !defined(__EMSCRIPTEN__)
    struct FullscreenRequest {
        bool fullscreen = false;
        perlin::display::FullscreenMode mode;
    };
    mutable std::mutex fullscreenMutex;
    perlin::display::FullscreenModes fullscreenModes;
    FullscreenRequest fullscreenRequest;
    bool fullscreenPending = false;
    std::atomic<bool> desktopFullscreen{false};
    uint32_t fullscreenDisplay = 0;
    bool fullscreenModesDirty = true;
    void SyncDesktopFullscreen();
#endif
    bool IsFullscreen() const override;
    bool cursorCaptured = false;
    // Android: the device refused relative mouse mode (pointer capture). Gameplay then still
    // treats a physical mouse as captured and turns its pointer motion into look deltas.
    bool relativeUnavailable = false;
    bool nativeCaptureWanted = false;
#ifndef PERLIN_UWP
    void SyncNativeCursorCapture();
    void ApplyNativeCursorRequest();
    std::atomic<bool> cursorRequested{false};
    std::optional<perlin::platform::CursorPosition> cursorReturn;
#endif
    bool textActive = false;
    // The button of the gamepad that holds a mouse button down in a menu, or -1.
    int padClick = -1;
    bool padCursorHidden = false;
    bool keyboardShown = false;
#ifdef PERLIN_MOBILE
    int tvClick = 0;
#endif
#if defined(PERLIN_UWP) || defined(PERLIN_MOBILE)
    bool keyboardRequested = false;
    bool softKeyboard = false;
    bool textAtBottom = false;
#endif
#ifdef PERLIN_UWP
    std::atomic<bool> uwpCaptureRequested{false};
    std::atomic<bool> uwpFocused{false}, uwpMinimized{true}, uwpFullscreen{false};
    std::atomic<int> uwpFullscreenRequest{-1};
    void SyncUwpFullscreen();
    uint64_t uwpRelativeChangeTimestamp = 0;
    bool uwpPreviousWant = false;
    void SyncUwpWindowState();
    std::chrono::steady_clock::time_point uwpCaptureRetry{};
    void SyncUwpCursor();
    bool uwpDesktop = false;
    void DetectUwpDisplay();
    perlin::display::Extent UwpDesktopPixels() const;
#endif
    int keyboardPending = 0;
    bool editMouseDown = false;
    std::atomic<bool> surfaceChanged{false};
    perlin::platform::AndroidSurfaceState androidSurface;
#ifdef __ANDROID__
    std::mutex androidWindowMutex;
    std::shared_ptr<void> androidWindow;
    void RetainAndroidWindow(void* window);
#endif
    std::atomic<bool> backgrounded{false};
#ifdef PERLIN_MOBILE
    std::atomic<bool> mobileFocused{false}, mobileMinimized{true};
#endif
    std::atomic<bool> touchMode{false};

    bool tvMode = false;

    bool virtualPointer = false;
    std::atomic<bool> pointerShown{false};
    std::atomic<float> pointerX{0.0f}, pointerY{0.0f};
    uint32_t pointerTexture = 0;
    void MovePointer(float dx, float dy);
    perlin::TouchControls touch;

    SDL_Window* window = nullptr;
    void* metalView = nullptr;
    void* renderSurface = nullptr;
#if defined(_WIN32) && !defined(PERLIN_UWP)
    enum class SurfaceRequest { Idle, Pending, Running };
    std::atomic<SurfaceRequest> surfaceRequest{SurfaceRequest::Idle};
#endif
    void ResizeRenderSurface();
    perlin::NativeWindowInfo native;
    perlin::ApplicationFactory createApplication;
    std::unique_ptr<perlin::Application> game;
    // The SDL event thread owns logical coordinates; the renderer reads an atomic pixel extent.
    perlin::display::Metrics windowMetrics{{1280, 720}, {1280, 720}, 1.0f};
    std::atomic<uint64_t> framebuffer{perlin::display::Pack({1280, 720})};
    perlin::display::Extent FramebufferExtent() const {
        return perlin::display::Unpack(framebuffer.load(std::memory_order_acquire));
    }
    std::atomic<double> refreshHz{0.0};
    std::atomic<bool> externalScreen{false};
    std::chrono::steady_clock::time_point refreshChecked{};
    void SyncDisplayRefresh();
#ifdef __ANDROID__
    std::string screenReport; // the last one in the log
    int screenReports = 0;
#endif
    std::chrono::steady_clock::time_point metricsChecked{};
    void SyncWindowMetrics(bool force = false);
#if defined(_WIN32) && !defined(PERLIN_UWP)
    // SDL window queries belong to the event thread, not the renderer.
    enum DesktopWindowState : uint32_t { Visible = 1u, Focused = 2u, Minimized = 4u };
    std::atomic<uint32_t> desktopWindowState{0};
    bool startupWindowShown = false;
    bool startupWindowChecked = false;
    std::atomic<bool> startupRendererReady{false};
    bool startupRendererWindowChecked = false;
    void EnsureStartupWindowVisible(const char* stage, bool firstAttempt);
    void SyncDesktopWindowState(const char* stage = nullptr);
#endif
    void SyncPointer(float x, float y, perlin::Input& input);
    std::mutex titleMutex;
    std::string pendingTitle;
    bool titleDirty = false;
    perlin::LaunchArgs args;
};
