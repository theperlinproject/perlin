#pragma once
#include "util/Platform.hpp"
#include "client/platform/Application.hpp"
#include "client/systems/input/TouchControls.hpp"
#include "client/platform/AppPlatform.hpp"
#include "client/platform/sdl/DisplayMetrics.hpp"
#include "client/platform/sdl/AndroidSurfaceState.hpp"

#include <atomic>
#include <chrono>
#include <memory>
#include <mutex>
#include <string>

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
    void SetTouchMode(bool on);
    void PumpGamepad();
    struct SDL_Gamepad* gamepad = nullptr;
    bool padState[64] = {};
    std::chrono::steady_clock::time_point padLast;
    float padScroll = 0.0f;
    void SetClipboard(const std::string& text) override;
    std::string GetClipboard() override;
    double DisplayRefreshHz() override;
    bool WindowFocused() const override;
    void Vibrate(int milliseconds) override;
    bool WindowMinimized() const override;
    void OpenUrl(const std::string& url) override;
    bool PickFile(const std::string& kind) override;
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
#ifndef PERLIN_UWP
    void SyncNativeCursorCapture();
    void ApplyNativeCursorRequest();
    std::atomic<bool> cursorRequested{false};
#endif
    bool textActive = false;
    bool keyboardShown = false;
#ifdef PERLIN_MOBILE
    int tvClick = 0;
#endif
#if defined(PERLIN_UWP) || defined(PERLIN_MOBILE)
    bool keyboardRequested = false;
    bool softKeyboard = false;
    bool padUiClick = false;
#endif
#ifdef PERLIN_UWP
    std::atomic<double> uwpRefreshHz{0.0};
    std::chrono::steady_clock::time_point uwpRefreshChecked{};
    void SyncUwpRefresh();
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
    std::chrono::steady_clock::time_point metricsChecked{};
    void SyncWindowMetrics(bool force = false);
    void SyncPointer(float x, float y, perlin::Input& input);
    std::mutex titleMutex;
    std::string pendingTitle;
    bool titleDirty = false;
    perlin::LaunchArgs args;
};
