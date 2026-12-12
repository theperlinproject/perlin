#pragma once
#ifdef __EMSCRIPTEN__
#include <emscripten.h>
#include "client/platform/web/WebFrameSchedule.hpp"
#include "util/Log.hpp"
#include <functional>
#include <utility>

namespace perlin {
    namespace web_detail {
        struct LoopState {
            std::function<bool()> frame;
            std::function<void()> finish;
            std::function<Schedule()> schedule;
            Schedule applied{ScheduleMode::Refresh, -1};
        };

        inline LoopState*& State() {
            static LoopState* state = nullptr;
            return state;
        }

        inline void ApplySchedule(LoopState& s) {
            const Schedule requested = s.schedule();
            if (requested == s.applied)
                return;
            const auto oldMode = s.applied.mode;
            const bool first = s.applied.interval < 0;
            int mode = requested.mode == ScheduleMode::Refresh     ? EM_TIMING_RAF
                       : requested.mode == ScheduleMode::Immediate ? EM_TIMING_SETIMMEDIATE
                                                                   : EM_TIMING_SETTIMEOUT;
            if (emscripten_set_main_loop_timing(mode, requested.interval) != 0) {
                // Some runtimes do not expose setImmediate. A zero-delay timer
                // still yields independently of the display's refresh rate.
                emscripten_set_main_loop_timing(EM_TIMING_SETTIMEOUT, 0);
            }
            s.applied = requested;
            if (first || (oldMode == ScheduleMode::Refresh) != (requested.mode == ScheduleMode::Refresh))
                Log("web", "frame scheduler: {}",
                    requested.mode == ScheduleMode::Refresh ? "refresh synchronized"
                                                            : "independent of refresh");
        }

        inline void Tick() {
            LoopState* s = State();
            if (!s)
                return;
            if (!s->frame()) {
                emscripten_cancel_main_loop();
                State() = nullptr;
                s->finish();
                delete s;
                return;
            }
            ApplySchedule(*s);
        }
    }

    inline void RunWebMainLoop(std::function<bool()> frame, std::function<void()> finish,
                               std::function<web_detail::Schedule()> schedule) {
        web_detail::State() =
            new web_detail::LoopState{std::move(frame), std::move(finish), std::move(schedule)};
        emscripten_set_main_loop(web_detail::Tick, 0, false);
        web_detail::ApplySchedule(*web_detail::State());
    }
}
#endif
