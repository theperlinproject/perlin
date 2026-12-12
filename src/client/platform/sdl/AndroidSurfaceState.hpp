#pragma once

#include <atomic>

namespace perlin::platform {
    // Lifecycle and native-window publication have one producer (the SDL event
    // thread). The renderer only reads the snapshot and consumes change notices.
    class AndroidSurfaceState {
    public:
        void Initialize(void* nativeWindow) {
            window = nativeWindow;
            ready = nativeWindow != nullptr;
        }

        void OnBackground() {
            ready = false;
            suspended = true;
        }

        void OnForeground() {
            ready = false;
            suspended = false;
        }

        // Even when Android reuses the same handle, the resumed swapchain must
        // be recreated. Never publish an old surface while paused.
        template <class Prepare> bool Publish(void* nativeWindow, Prepare&& prepare) {
            if (suspended || !nativeWindow) {
                ready = false;
                return false;
            }
            const bool replaced = !ready.load() || window.load() != nativeWindow;
            if (replaced) {
                ready = false;
                window = nativeWindow;
                prepare();
                changed = true;
                ready = true;
            }
            return replaced;
        }

        bool Ready() const {
            return ready.load();
        }
        void* Window() const {
            return window.load();
        }
        bool TakeChanged() {
            return changed.exchange(false);
        }

    private:
        bool suspended = false; // SDL event thread only
        std::atomic<void*> window{nullptr};
        std::atomic<bool> ready{false};
        std::atomic<bool> changed{false};
    };
}
