#include "client/systems/replay/ReplayHttpCodec.hpp"
#include "util/JsonValue.hpp"
#include <cmath>
#include <limits>
#include <type_traits>

namespace perlin::replay::http {
    namespace {
        using J = json::Value;
        struct Read {
            const J& j;
            bool ok = true;
            template <class T> void Number(const char* key, T& out) {
                if (const auto* v = j.Find(key)) {
                    double n = v->number;
                    if (!v->IsNumber() || !std::isfinite(n)) {
                        ok = false;
                        return;
                    }
                    if constexpr (std::is_enum_v<T>) {
                        if (std::trunc(n) != n || n < 0 || n > 1024) {
                            ok = false;
                            return;
                        }
                    } else if constexpr (std::is_integral_v<T>) {
                        if (std::trunc(n) != n || n < std::numeric_limits<T>::lowest() ||
                            n > std::numeric_limits<T>::max()) {
                            ok = false;
                            return;
                        }
                    } else if (std::abs(n) > std::numeric_limits<T>::max()) {
                        ok = false;
                        return;
                    }
                    out = static_cast<T>(n);
                }
            }
            void String(const char* key, std::string& out) {
                if (const auto* v = j.Find(key)) {
                    if (!v->IsString() || v->string.find('\0') != std::string::npos)
                        ok = false;
                    else
                        out = v->string;
                }
            }
            void Bool(const char* key, bool& out) {
                if (const auto* v = j.Find(key)) {
                    if (!v->IsBool())
                        ok = false;
                    else
                        out = v->boolean;
                }
            }
        };
        template <class Key, class F>
        bool ReadTrack(const J& j, const char* name, std::vector<Key>& out, F fields) {
            auto* track = j.Find(name);
            if (!track)
                return true;
            if (!track->IsArray() || track->array.size() > 10000)
                return false;
            for (const auto& item : track->array) {
                if (!item.IsObject())
                    return false;
                Key k{};
                Read r{item};
                r.Number("timeMs", k.timeMs);
                r.Number("interpolation", k.interpolation);
                fields(r, k);
                if (!r.ok)
                    return false;
                out.push_back(k);
            }
            return true;
        }
        bool ReadTimeline(const J& j, abi::ReplayTimelineData& t) {
            if (!j.IsObject())
                return false;
            Read r{j};
            r.Bool("freezeTimeOfDay", t.freezeTimeOfDay);
            auto scalar = [](Read& a, auto& k) {
                a.Number("value", k.value);
            };
            return r.ok &&
                   ReadTrack(j, "camera", t.camera,
                             [](Read& a, auto& k) {
                                 a.Number("x", k.x);
                                 a.Number("y", k.y);
                                 a.Number("z", k.z);
                                 a.Number("yaw", k.yaw);
                                 a.Number("pitch", k.pitch);
                                 a.Number("roll", k.roll);
                                 a.Number("fov", k.fov);
                             }) &&
                   ReadTrack(j, "speed", t.speed, scalar) && ReadTrack(j, "timeOfDay", t.timeOfDay, scalar);
        }
        template <class T> void Put(J& j, const char* key, T val) {
            if constexpr (std::is_same_v<T, bool>)
                j.Set(key, J(val));
            else if constexpr (std::is_same_v<T, std::string>)
                j.Set(key, J(std::move(val)));
            else
                j.Set(key, J(static_cast<double>(val)));
        }
    }
    bool ReadAction(std::string_view text, abi::ReplayActionData& out) {
        J j;
        std::string error;
        if (text.size() > 65536 || !J::Parse(text, j, error) || !j.IsObject() || !j.Has("action"))
            return false;
        abi::ReplayActionData a;
        Read r{j};
        r.Number("action", a.action);
        r.String("path", a.path);
        r.Number("timeMs", a.timeMs);
        r.Bool("paused", a.paused);
        r.Number("speed", a.speed);
        r.Number("cameraMode", a.cameraMode);
        r.String("marker", a.marker);
        if (!r.ok || static_cast<int>(a.action) < 0 || static_cast<int>(a.action) > 10)
            return false;
        if (const auto* timeline = j.Find("timeline"))
            if (!ReadTimeline(*timeline, a.timeline))
                return false;
        if (const auto* e = j.Find("exportSettings")) {
            if (!e->IsObject())
                return false;
            auto& x = a.exportSettings;
            Read z{*e};
            z.String("container", x.container);
            z.String("codec", x.codec);
            z.Number("width", x.width);
            z.Number("height", x.height);
            z.Number("fps", x.fps);
            z.Number("crf", x.crf);
            z.Number("bitrateKbps", x.bitrateKbps);
            z.Number("ssaa", x.ssaa);
            z.Bool("hideGui", x.hideGui);
            z.Bool("transparent", x.transparent);
            z.Number("startMs", x.startMs);
            z.Number("endMs", x.endMs);
            z.String("outputDir", x.outputDir);
            z.String("nameTemplate", x.nameTemplate);
            z.String("preset", x.preset);
            z.String("pixelFormat", x.pixelFormat);
            z.Bool("screenshot", x.screenshot);
            if (!z.ok)
                return false;
        }
        out = std::move(a);
        return true;
    }
    std::string WriteResult(const abi::ReplayCommandInfo& s) {
        J j = J::MakeObject();
        Put(j, "ticket", s.ticket);
        Put(j, "done", s.done);
        Put(j, "success", s.success);
        Put(j, "message", s.message);
        Put(j, "outputPath", s.outputPath);
        return j.Dump();
    }
    std::string WriteState(const abi::ReplayStateInfo& s) {
        J j = J::MakeObject();
#define FIELD(name) Put(j, #name, s.name)
        FIELD(recording);
        FIELD(recordingMs);
        FIELD(recordingBytes);
        FIELD(playing);
        FIELD(path);
        FIELD(timeMs);
        FIELD(durationMs);
        FIELD(speed);
        FIELD(paused);
        FIELD(seeking);
        FIELD(atEnd);
        FIELD(cameraMode);
        FIELD(exportState);
        FIELD(framesWritten);
        FIELD(framesTotal);
        FIELD(exportPath);
        FIELD(exportError);
        FIELD(lastRecordingPath);
        FIELD(recordingError);
#undef FIELD
        return j.Dump();
    }
    std::string WriteTimeline(const abi::ReplayTimelineData& t) {
        J j = J::MakeObject();
        Put(j, "freezeTimeOfDay", t.freezeTimeOfDay);
        auto common = [](const auto& k) {
            J o = J::MakeObject();
            Put(o, "timeMs", k.timeMs);
            Put(o, "interpolation", k.interpolation);
            return o;
        };
        J cam = J::MakeArray();
        for (const auto& k : t.camera) {
            auto o = common(k);
            Put(o, "x", k.x);
            Put(o, "y", k.y);
            Put(o, "z", k.z);
            Put(o, "yaw", k.yaw);
            Put(o, "pitch", k.pitch);
            Put(o, "roll", k.roll);
            Put(o, "fov", k.fov);
            cam.Push(std::move(o));
        }
        auto scalar = [&](const auto& keys) {
            J a = J::MakeArray();
            for (const auto& k : keys) {
                auto o = common(k);
                Put(o, "value", k.value);
                a.Push(std::move(o));
            }
            return a;
        };
        j.Set("camera", std::move(cam));
        j.Set("speed", scalar(t.speed));
        j.Set("timeOfDay", scalar(t.timeOfDay));
        return j.Dump();
    }
}
