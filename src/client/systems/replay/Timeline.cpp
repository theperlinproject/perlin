#include "client/systems/replay/Timeline.hpp"

#include <algorithm>
#include <cmath>
#include <cctype>
#include <limits>

#include "util/JsonValue.hpp"

namespace perlin::replay {
    bool SafeMediaName(const std::string& name) {
        if (name.empty() || name.size() > 180 || name == "." || name == "..")
            return false;
        return std::ranges::all_of(name, [](unsigned char c) {
            return std::isalnum(c) || c == '_' || c == '-' || c == '.';
        });
    }
    bool ClassifyMedia(const std::string& ext, MediaKind& kind) {
        if (ext == ".png" || ext == ".jpg" || ext == ".jpeg" || ext == ".bmp" || ext == ".webp")
            kind = MediaKind::Image;
        else if (ext == ".mp4" || ext == ".mkv" || ext == ".mov" || ext == ".webm" || ext == ".avi" ||
                 ext == ".gif")
            kind = MediaKind::Video;
        else if (ext == ".mp3" || ext == ".wav" || ext == ".ogg" || ext == ".flac" || ext == ".m4a" ||
                 ext == ".aac" || ext == ".opus")
            kind = MediaKind::Audio;
        else
            return false;
        return true;
    }
    const char* InterpName(Interp i) {
        switch (i) {
        case Interp::Smooth:
            return "Smooth";
        case Interp::Linear:
            return "Linear";
        case Interp::Hold:
            return "Hold";
        case Interp::EaseIn:
            return "Ease In";
        case Interp::EaseOut:
            return "Ease Out";
        case Interp::EaseInOut:
            return "Ease In/Out";
        }
        return "?";
    }

    namespace {
        double Shape(Interp i, double u) {
            u = std::clamp(u, 0.0, 1.0);
            switch (i) {
            case Interp::Hold:
                return 0.0;
            case Interp::EaseIn:
                return u * u;
            case Interp::EaseOut:
                return 1.0 - (1.0 - u) * (1.0 - u);
            case Interp::EaseInOut:
                return u * u * (3.0 - 2.0 * u);
            default:
                return u;
            }
        }

        double CatmullRom(double p0, double p1, double p2, double p3, double u) {
            const double u2 = u * u, u3 = u2 * u;
            return 0.5 * ((2 * p1) + (-p0 + p2) * u + (2 * p0 - 5 * p1 + 4 * p2 - p3) * u2 +
                          (-p0 + 3 * p1 - 3 * p2 + p3) * u3);
        }

        double Near(double a, double b) {
            while (b - a > 180.0)
                b -= 360.0;
            while (b - a < -180.0)
                b += 360.0;
            return b;
        }

        template <class K> size_t Upper(const std::vector<K>& v, double t) {
            return static_cast<size_t>(std::upper_bound(v.begin(), v.end(), t,
                                                        [](double value, const K& key) {
                                                            return value < key.tMs;
                                                        }) -
                                       v.begin());
        }
    }

    bool Timeline::EvaluateCamera(double t, CamPose& out) const {
        if (camera.empty())
            return false;
        const auto pose = [](const CamKey& k) {
            CamPose p;
            p.x = k.x;
            p.y = k.y;
            p.z = k.z;
            p.yaw = k.yaw;
            p.pitch = k.pitch;
            p.roll = k.roll;
            p.fov = k.fov;
            return p;
        };
        const size_t hi = Upper(camera, t);
        if (hi == 0) {
            out = pose(camera.front());
            return true;
        }
        if (hi >= camera.size()) {
            out = pose(camera.back());
            return true;
        }
        const size_t i1 = hi - 1, i2 = hi;
        const CamKey& a = camera[i1];
        const CamKey& b = camera[i2];
        const double span = std::max(1.0, b.tMs - a.tMs);
        const double raw = (t - a.tMs) / span;
        if (a.interp == Interp::Hold) {
            out = pose(a);
            return true;
        }
        const double u = a.interp == Interp::Smooth ? raw : Shape(a.interp, raw);
        const CamKey& c0 = camera[i1 == 0 ? 0 : i1 - 1];
        const CamKey& c3 = camera[i2 + 1 < camera.size() ? i2 + 1 : i2];
        const auto lerp = [&](double p0, double p1, double p2, double p3) {
            return a.interp == Interp::Smooth ? CatmullRom(p0, p1, p2, p3, u) : p1 + (p2 - p1) * u;
        };
        out.x = lerp(c0.x, a.x, b.x, c3.x);
        out.y = lerp(c0.y, a.y, b.y, c3.y);
        out.z = lerp(c0.z, a.z, b.z, c3.z);
        const double ya = a.yaw, yb = Near(ya, b.yaw), y0 = Near(ya, c0.yaw), y3 = Near(yb, c3.yaw);
        out.yaw = static_cast<float>(lerp(y0, ya, yb, y3));
        out.pitch = static_cast<float>(lerp(c0.pitch, a.pitch, b.pitch, c3.pitch));
        const double ra = a.roll, rb = Near(ra, b.roll), r0 = Near(ra, c0.roll), r3 = Near(rb, c3.roll);
        out.roll = static_cast<float>(lerp(r0, ra, rb, r3));
        out.fov = static_cast<float>(a.fov + (b.fov - a.fov) *
                                                 (a.interp == Interp::Smooth ? u * u * (3 - 2 * u) : u));
        out.fov = std::clamp(out.fov, 1.0f, 170.0f);
        return true;
    }

    namespace {
        float EvalValue(const std::vector<ValueKey>& v, double t, float fallback, bool wrapDay) {
            if (v.empty())
                return fallback;
            const size_t hi = Upper(v, t);
            if (hi == 0)
                return v.front().value;
            if (hi >= v.size())
                return v.back().value;
            const ValueKey& a = v[hi - 1];
            const ValueKey& b = v[hi];
            if (a.interp == Interp::Hold)
                return a.value;
            const double u = Shape(a.interp == Interp::Smooth ? Interp::EaseInOut : a.interp,
                                   (t - a.tMs) / std::max(1.0, b.tMs - a.tMs));
            double bv = b.value;
            if (wrapDay) {
                while (bv < a.value)
                    bv += 24000.0;
            }
            return static_cast<float>(a.value + (bv - a.value) * u);
        }
    }

    float Timeline::SpeedAt(double t, float fallback) const {
        return std::clamp(EvalValue(speed, t, fallback, false), 0.001f, 1000.0f);
    }

    bool Timeline::TimeOfDayAt(double t, float& ticks) const {
        if (timeOfDay.empty())
            return false;
        ticks = freezeTimeOfDay ? timeOfDay.front().value : EvalValue(timeOfDay, t, 0.0f, true);
        ticks = std::fmod(std::fmod(ticks, 24000.0f) + 24000.0f, 24000.0f);
        return true;
    }

    namespace {
        template <class K> void Put(std::vector<K>& v, const K& k) {
            for (K& e : v) {
                if (std::fabs(e.tMs - k.tMs) < 50.0) {
                    e = k;
                    return;
                }
            }
            v.push_back(k);
            std::ranges::sort(v, [](const K& a, const K& b) {
                return a.tMs < b.tMs;
            });
        }
        template <class K> bool Drop(std::vector<K>& v, double t, double tol) {
            size_t best = v.size();
            double bd = tol;
            for (size_t i = 0; i < v.size(); i++) {
                const double d = std::fabs(v[i].tMs - t);
                if (d <= bd) {
                    bd = d;
                    best = i;
                }
            }
            if (best == v.size())
                return false;
            v.erase(v.begin() + static_cast<long>(best));
            return true;
        }
    }

    void Timeline::SetCamera(const CamKey& k) {
        Put(camera, k);
    }
    void Timeline::SetSpeed(const ValueKey& k) {
        Put(speed, k);
    }
    void Timeline::SetTimeOfDay(const ValueKey& k) {
        Put(timeOfDay, k);
    }
    bool Timeline::RemoveNear(int track, double t, double tol) {
        return track == 0 ? Drop(camera, t, tol) : track == 1 ? Drop(speed, t, tol) : Drop(timeOfDay, t, tol);
    }
    void Timeline::Clear() {
        camera.clear();
        speed.clear();
        timeOfDay.clear();
        freezeTimeOfDay = false;
    }

    std::string Timeline::ToJson() const {
        json::Value root = json::Value::MakeObject();
        json::Value cams = json::Value::MakeArray();
        for (const CamKey& k : camera) {
            json::Value o = json::Value::MakeObject();
            o.Set("t", json::Value(static_cast<double>(k.tMs)));
            o.Set("x", json::Value(static_cast<double>(k.x)));
            o.Set("y", json::Value(static_cast<double>(k.y)));
            o.Set("z", json::Value(static_cast<double>(k.z)));
            o.Set("yaw", json::Value(static_cast<double>(k.yaw)));
            o.Set("pitch", json::Value(static_cast<double>(k.pitch)));
            o.Set("roll", json::Value(static_cast<double>(k.roll)));
            o.Set("fov", json::Value(static_cast<double>(k.fov)));
            o.Set("i", json::Value(static_cast<double>(static_cast<int>(k.interp))));
            cams.Push(o);
        }
        root.Set("camera", cams);
        const auto vals = [](const std::vector<ValueKey>& v) {
            json::Value a = json::Value::MakeArray();
            for (const ValueKey& k : v) {
                json::Value o = json::Value::MakeObject();
                o.Set("t", json::Value(static_cast<double>(k.tMs)));
                o.Set("v", json::Value(static_cast<double>(k.value)));
                o.Set("i", json::Value(static_cast<double>(static_cast<int>(k.interp))));
                a.Push(o);
            }
            return a;
        };
        root.Set("speed", vals(speed));
        root.Set("timeOfDay", vals(timeOfDay));
        root.Set("freezeTime", json::Value(freezeTimeOfDay));
        root.Set("in", json::Value(inMs));
        root.Set("out", json::Value(outMs));
        json::Value visual = json::Value::MakeObject();
        visual.Set("hideHud", json::Value(scene.hideHud));
        visual.Set("players", json::Value(scene.showPlayers));
        visual.Set("entities", json::Value(scene.showEntities));
        visual.Set("nametags", json::Value(scene.showNametags));
        visual.Set("fog", json::Value(scene.fog));
        visual.Set("fogColor", json::Value(scene.fogColor));
        visual.Set("fogDistance", json::Value(static_cast<double>(scene.fogDistance)));
        visual.Set("weather", json::Value(scene.weather));
        root.Set("scene", visual);
        json::Value clips = json::Value::MakeArray();
        for (const auto& c : media) {
            json::Value o = json::Value::MakeObject();
            o.Set("kind", json::Value(static_cast<int>(c.kind)));
            o.Set("file", json::Value(c.file));
            o.Set("label", json::Value(c.label));
            o.Set("start", json::Value(c.startMs));
            o.Set("end", json::Value(c.endMs));
            o.Set("offset", json::Value(c.offsetMs));
            o.Set("x", json::Value(static_cast<double>(c.x)));
            o.Set("y", json::Value(static_cast<double>(c.y)));
            o.Set("width", json::Value(static_cast<double>(c.width)));
            o.Set("height", json::Value(static_cast<double>(c.height)));
            o.Set("volume", json::Value(static_cast<double>(c.volume)));
            clips.Push(o);
        }
        root.Set("media", clips);
        return root.Dump();
    }

    bool Timeline::FromJson(const std::string& text, Timeline& out) {
        json::Value root;
        std::string err;
        if (!json::Value::Parse(text, root, err))
            return false;
        Timeline tl;
        const auto num = [](const json::Value& o, const char* k, double d) {
            const json::Value* f = o.Find(k);
            return f ? f->NumberOr(d) : d;
        };
        if (const json::Value* a = root.Find("camera"); a && a->IsArray())
            for (const json::Value& o : a->array) {
                CamKey k;
                k.tMs = num(o, "t", 0);
                k.x = num(o, "x", 0);
                k.y = num(o, "y", 0);
                k.z = num(o, "z", 0);
                k.yaw = static_cast<float>(num(o, "yaw", 0));
                k.pitch = static_cast<float>(num(o, "pitch", 0));
                k.roll = static_cast<float>(num(o, "roll", 0));
                k.fov = static_cast<float>(num(o, "fov", 70));
                k.interp = static_cast<Interp>(std::clamp(static_cast<int>(num(o, "i", 0)), 0, 5));
                tl.camera.push_back(k);
            }
        const auto readVals = [&](const char* name, std::vector<ValueKey>& v) {
            if (const json::Value* a = root.Find(name); a && a->IsArray())
                for (const json::Value& o : a->array) {
                    ValueKey k;
                    k.tMs = num(o, "t", 0);
                    k.value = static_cast<float>(num(o, "v", 1));
                    k.interp = static_cast<Interp>(std::clamp(static_cast<int>(num(o, "i", 1)), 0, 5));
                    v.push_back(k);
                }
        };
        readVals("speed", tl.speed);
        readVals("timeOfDay", tl.timeOfDay);
        if (const json::Value* f = root.Find("freezeTime"))
            tl.freezeTimeOfDay = f->BoolOr(false);
        const auto bounded = [&](const json::Value& o, const char* key, double fallback, double lo,
                                 double hi) {
            const double n = num(o, key, fallback);
            return std::isfinite(n) ? std::clamp(n, lo, hi) : fallback;
        };
        tl.inMs = bounded(root, "in", -1, -1, 4294967295.0);
        tl.outMs = bounded(root, "out", -1, -1, 4294967295.0);
        if (tl.inMs >= 0 && tl.outMs >= 0 && tl.inMs >= tl.outMs)
            tl.outMs = -1;
        const auto string = [](const json::Value& o, const char* key) {
            const auto* p = o.Find(key);
            return p ? p->StringOr("") : std::string();
        };
        if (const auto* v = root.Find("scene"); v && v->IsObject()) {
            const auto flag = [&](const char* key) {
                const auto* f = v->Find(key);
                return !f || f->BoolOr(true);
            };
            tl.scene.hideHud = flag("hideHud");
            tl.scene.showPlayers = flag("players");
            tl.scene.showEntities = flag("entities");
            tl.scene.showNametags = flag("nametags");
            tl.scene.fog = static_cast<int>(bounded(*v, "fog", 0, 0, 2));
            tl.scene.fogColor = static_cast<int>(bounded(*v, "fogColor", 0, 0, 5));
            tl.scene.fogDistance = static_cast<float>(bounded(*v, "fogDistance", 96, 4, 16384));
            tl.scene.weather = static_cast<int>(bounded(*v, "weather", 0, 0, 3));
        }
        if (const auto* a = root.Find("media"); a && a->IsArray())
            for (const auto& o : a->array) {
                if (tl.media.size() >= 128)
                    break;
                MediaClip c;
                c.file = string(o, "file");
                c.label = string(o, "label").substr(0, 160);
                if (!SafeMediaName(c.file))
                    continue;
                c.kind = static_cast<MediaKind>(static_cast<int>(bounded(o, "kind", 0, 0, 2)));
                c.startMs = bounded(o, "start", 0, 0, 4294967295.0);
                c.endMs = bounded(o, "end", 5000, 0, 4294967295.0);
                if (c.endMs <= c.startMs)
                    continue;
                c.offsetMs = bounded(o, "offset", 0, 0, 4294967295.0);
                c.width = static_cast<float>(bounded(o, "width", 0.3, 0.02, 1));
                c.height = static_cast<float>(bounded(o, "height", 0.3, 0.02, 1));
                c.x = static_cast<float>(bounded(o, "x", 0.05, 0, 1 - c.width));
                c.y = static_cast<float>(bounded(o, "y", 0.05, 0, 1 - c.height));
                c.volume = static_cast<float>(bounded(o, "volume", 1, 0, 2));
                tl.media.push_back(std::move(c));
            }
        const auto byTime = [](const auto& a, const auto& b) {
            return a.tMs < b.tMs;
        };
        std::ranges::sort(tl.camera, byTime);
        std::ranges::sort(tl.speed, byTime);
        std::ranges::sort(tl.timeOfDay, byTime);
        out = std::move(tl);
        return true;
    }

    std::vector<double> ExportTimes(const Timeline& tl, double startMs, double endMs, double fps,
                                    const std::vector<double>& boundaries) {
        std::vector<double> out(boundaries.size());
        if (!std::isfinite(fps) || fps <= 0 || endMs <= startMs)
            return out;
        std::vector<size_t> order(boundaries.size());
        for (size_t i = 0; i < order.size(); ++i)
            order[i] = i;
        std::ranges::sort(order, [&](size_t a, size_t b) {
            return boundaries[a] < boundaries[b];
        });
        if (tl.speed.empty()) {
            for (size_t i = 0; i < boundaries.size(); ++i)
                out[i] = std::clamp(boundaries[i] - startMs, 0.0, endMs - startMs) / 1000.0;
            return out;
        }
        double t = startMs;
        long long frame = 0;
        const double step = 1000.0 / fps;
        for (size_t i : order) {
            const double target = std::clamp(boundaries[i], startMs, endMs);
            while (t < target - 0.01 && frame < 100000000LL) {
                t += step * tl.SpeedAt(t);
                ++frame;
            }
            out[i] = static_cast<double>(frame) / fps;
        }
        return out;
    }

    long long CountExportFrames(const Timeline& tl, double startMs, double endMs, double fps) {
        if (!(fps > 0) || endMs <= startMs)
            return 0;
        const double stepBase = 1000.0 / fps;
        if (tl.speed.empty())
            return static_cast<long long>(
                std::clamp(std::ceil((endMs - startMs - 0.01) / stepBase), 0.0, 100000000.0));
        double t = startMs;
        long long n = 0;
        while (t < endMs - 0.01 && n < 100000000LL) {
            t += stepBase * tl.SpeedAt(t);
            n++;
        }
        return n;
    }
}
