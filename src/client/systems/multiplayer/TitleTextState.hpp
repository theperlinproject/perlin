#pragma once
#include <algorithm>
#include <chrono>
#include <cstdint>
#include <memory>
#include <optional>
#include <vector>
#include <string>
#include <utility>

namespace perlin {
    // Packet-owned timeline. Sampling is independent of HUD builds, frame rate and
    // whether an overlay temporarily hides the HUD. Durations are 20 Hz game ticks.
    struct TitleTextState {
        using Clock = std::chrono::steady_clock;
        using Time = Clock::time_point;
        // Tips and jukebox popups keep their last text after they fade: resource packs read it through
        // #tip_text and #jukebox_text.
        std::string title, subtitle, actionBar, tip, jukebox;
        // Java shows a subtitle for as long as any title is up. Bedrock servers also send titles that
        // only carry data for their pack, many a second, and those must not keep it on screen.
        enum class SubtitleTime { WithTitle, Own };
        struct Phase {
            Time at{};
            int fadeIn = 0, stay = 0, fadeOut = 0;
            uint32_t serial = 0;
            int Total() const {
                return fadeIn + stay + fadeOut;
            }
        };
        // A pack may update several independent HUD controls between two frames.
        // Snapshots share the bounded window until the next incoming title.
        using Titles = std::vector<std::string>;
        std::shared_ptr<const Titles> recentTitles;
        Time titleAt{}, actionAt{}, tipAt{}, jukeboxAt{};
        int fadeIn = 10, stay = 70, fadeOut = 20;
        uint32_t serial = 0, titleSerial = 0, actionSerial = 0, tipSerial = 0, jukeboxSerial = 0;
        // Counts the action bars that are news. Servers keep one on screen by sending it again and again,
        // and that must not play its entrance each time.
        uint32_t actionEntrance = 0;
        struct SeenAction {
            std::string text;
            Time at{};
        };
        std::vector<SeenAction> seenActions;
        // The title a subtitle with its own time first appeared with.
        std::optional<Phase> subtitleShown;
        bool titleActive = false, actionActive = false, tipActive = false, jukeboxActive = false;
        static constexpr int ActionTicks = 60;
        // The vanilla tip fades out over 2 seconds, then the control is destroyed.
        static constexpr int TipTicks = 40;
        static double Elapsed(Time start, Time now) {
            return std::max(0.0, std::chrono::duration<double>(now - start).count() * 20.0);
        }
        int Total() const {
            return fadeIn + stay + fadeOut;
        }
        double TitleRemaining(Time now) const {
            return titleActive ? std::max(0.0, Total() - Elapsed(titleAt, now)) : 0.0;
        }
        Phase TitlePhase() const {
            return {titleAt, fadeIn, stay, fadeOut, titleSerial};
        }
        // What the title control on screen runs on. Titles sent under a subtitle change its text and
        // leave its fade alone, or the subtitle would blink with every one of them.
        Phase ShownPhase() const {
            return subtitleShown.value_or(TitlePhase());
        }
        double ActionRemaining(Time now) const {
            return actionActive ? std::max(0.0, ActionTicks - Elapsed(actionAt, now)) : 0.0;
        }
        double TipRemaining(Time now) const {
            return tipActive ? std::max(0.0, TipTicks - Elapsed(tipAt, now)) : 0.0;
        }
        double JukeboxRemaining(Time now) const {
            return jukeboxActive ? std::max(0.0, ActionTicks - Elapsed(jukeboxAt, now)) : 0.0;
        }
        void Expire(Time now) {
            if (titleActive && TitleRemaining(now) <= 0) {
                titleActive = false;
                recentTitles.reset();
                title.clear();
                subtitle.clear();
                subtitleShown.reset();
            }
            if (subtitleShown && Elapsed(subtitleShown->at, now) >= subtitleShown->Total()) {
                subtitle.clear();
                subtitleShown.reset();
            }
            if (actionActive && ActionRemaining(now) <= 0) {
                actionActive = false;
                actionBar.clear();
            }
            if (tipActive && TipRemaining(now) <= 0)
                tipActive = false;
            if (jukeboxActive && JukeboxRemaining(now) <= 0)
                jukeboxActive = false;
        }
        void SetTitle(std::string value, Time now, SubtitleTime time = SubtitleTime::WithTitle) {
            Expire(now);
            if (value.empty() || value.size() > 2048) {
                recentTitles.reset();
            } else {
                auto next = std::make_shared<Titles>();
                if (recentTitles) {
                    const auto begin = recentTitles->begin() + (recentTitles->size() >= 32 ? 1 : 0);
                    next->assign(begin, recentTitles->end());
                }
                next->push_back(value);
                recentTitles = std::move(next);
            }
            title = std::move(value);
            titleAt = now;
            titleActive = !title.empty() && Total() > 0;
            ++serial;
            ++titleSerial;
            if (time == SubtitleTime::WithTitle || subtitle.empty() || !titleActive)
                subtitleShown.reset();
            else if (!subtitleShown)
                subtitleShown = TitlePhase();
        }
        void SetSubtitle(std::string value, Time now, SubtitleTime time = SubtitleTime::WithTitle) {
            Expire(now);
            subtitle = std::move(value);
            subtitleShown.reset();
            if (time == SubtitleTime::Own && titleActive && !subtitle.empty())
                subtitleShown = TitlePhase();
            ++serial;
        }
        bool NewAction(const std::string& value, Time now) {
            constexpr size_t kept = 4;
            std::erase_if(seenActions, [&](const SeenAction& seen) {
                return Elapsed(seen.at, now) >= ActionTicks;
            });
            // Text of three lines or more is a panel of the server. New numbers in it are not a new panel.
            const std::string key = std::ranges::count(value, '\n') >= 2 ? "\n" : value;
            if (const auto it = std::ranges::find(seenActions, key, &SeenAction::text);
                it != seenActions.end()) {
                it->at = now;
                return false;
            }
            if (seenActions.size() == kept)
                seenActions.erase(std::ranges::min_element(seenActions, {}, &SeenAction::at));
            seenActions.push_back({key, now});
            return true;
        }
        void SetAction(std::string value, Time now) {
            Expire(now);
            if (value.empty())
                seenActions.clear();
            else if (NewAction(value, now))
                ++actionEntrance;
            actionBar = std::move(value);
            actionAt = now;
            actionActive = !actionBar.empty();
            ++serial;
            ++actionSerial;
        }
        void SetTip(std::string value, Time now) {
            Expire(now);
            tip = std::move(value);
            tipAt = now;
            tipActive = !tip.empty();
            ++serial;
            ++tipSerial;
        }
        void SetJukebox(std::string value, Time now) {
            Expire(now);
            jukebox = std::move(value);
            jukeboxAt = now;
            jukeboxActive = !jukebox.empty();
            ++serial;
            ++jukeboxSerial;
        }
        void Clear(Time now) {
            recentTitles.reset();
            Expire(now);
            title.clear();
            subtitle.clear();
            subtitleShown.reset();
            titleActive = false;
            ++serial;
        }
        void Durations(int in, int hold, int out, Time now) {
            Expire(now);
            // Negative values retain the existing phase. Bound the sum against overflow.
            constexpr int max = 100000000;
            if (in >= 0)
                fadeIn = std::min(in, max);
            if (hold >= 0)
                stay = std::min(hold, max);
            if (out >= 0)
                fadeOut = std::min(out, max);
            if (titleActive) {
                titleAt = now;
                if (subtitleShown && subtitleShown->serial == titleSerial)
                    subtitleShown = TitlePhase();
                Expire(now);
            }
        }
        void Reset(Time now) {
            Clear(now);
            fadeIn = 10;
            stay = 70;
            fadeOut = 20;
        }
        TitleTextState Snapshot(Time now) const {
            auto copy = *this;
            copy.Expire(now);
            return copy;
        }
    };
}
