#include "client/systems/diagnostics/Benchmark.hpp"

#include <cmath>
#include <cstdio>

using namespace perlin::bench;

namespace {
    int failures = 0;
    void Check(bool ok, const char* what) {
        if (!ok) {
            std::printf("FAIL %s\n", what);
            failures++;
        }
    }
    bool Near(double a, double b, double eps = 1e-6) {
        return std::fabs(a - b) <= eps;
    }
}

int main() {

    std::vector<double> ms(990, 10.0);
    ms.insert(ms.end(), 10, 40.0);
    const Stats s = Compute(ms);
    Check(s.frames == 1000, "frame count");
    Check(Near(s.averageFps, 1000.0 * 1000.0 / (990 * 10.0 + 400.0)), "average fps");
    Check(Near(s.low1Fps, 25.0), "1% low");
    Check(Near(s.low01Fps, 25.0), "0.1% low");
    Check(Near(s.medianMs, 10.0), "median");
    Check(Near(s.worstMs, 40.0) && Near(s.bestMs, 10.0), "extremes");
    Check(s.hitches == 10, "hitches");
    Check(Compute({}).frames == 0, "empty");

    Settings set;
    set.seconds = 2.0;
    set.warmupSeconds = 1.0;
    Run run(set);
    Check(run.Current() == Phase::Joining, "starts joining");
    run.Frame(0.016);
    Check(run.FrameTimes().empty(), "nothing before spawn");
    run.Spawned(100, 64, -20);
    int frames = 0;
    while (run.Current() != Phase::Done && frames < 10000) {
        const Pose p = run.Frame(0.01);
        Check(std::isfinite(p.x) && std::isfinite(p.y) && std::isfinite(p.yaw), "pose finite");
        frames++;
    }
    Check(run.Current() == Phase::Done, "finishes");
    Check(run.FrameTimes().size() >= 198 && run.FrameTimes().size() <= 202, "records two seconds");

    const Pose a = PathAt(0.0), b = PathAt(0.01);
    Check(Near(a.x, 0.0) && Near(a.z, 0.0) && a.y > 10.0, "path start");
    Check(std::fabs(a.x - b.x) < 0.2 && std::fabs(a.z - b.z) < 0.2, "path continuous");
    Check(a.pitch < 0.0f, "looks down");

    {
        // frame generation: generated frames count toward what was shown, never toward real frames
        const Stats g = Compute(std::vector<double>(100, 20.0), 100);
        Check(g.frames == 100 && Near(g.averageFps, 50.0), "real fps unchanged by generated frames");
        Check(g.generatedFrames == 100 && Near(g.shownFps, 100.0), "shown fps includes generated frames");
        Check(Summary(g).find("100 fps shown") != std::string::npos, "summary names shown fps");
        Check(Summary(Compute(std::vector<double>(10, 20.0))).find("shown") == std::string::npos,
              "summary quiet without frame generation");
        Run fg(set);
        fg.Frame(0.01, 3);
        fg.Spawned(0, 64, 0);
        while (fg.Current() != Phase::Done)
            fg.Frame(0.01, 1);
        Check(fg.GeneratedFrames() == fg.FrameTimes().size(),
              "generated frames counted only while recording");
    }

    {
        Settings skipped;
        skipped.warmupSeconds = 0.0;
        skipped.seconds = 0.5;
        Run run(skipped);
        run.Spawned(0, 64, 0);
        run.Frame(0.125);
        run.Frame(0.125, 0, false);
        run.Frame(0.125, 0, true);
        Check(run.FrameTimes().size() == 1 && Near(run.FrameTimes().front(), 250.0),
              "a skipped submission contributes time without producing a frame");
        run.Frame(0.25, 0, false);
        const Stats stats = Compute(run.FrameTimes());
        Check(run.Current() == Phase::Done && stats.frames == 1 && Near(stats.averageFps, 2.0),
              "a trailing submission stall is included in the benchmark duration");
    }

    {
        Settings boundary;
        boundary.warmupSeconds = 1.0;
        boundary.seconds = 1.0;
        Run r(boundary);
        r.Spawned(0, 64, 0);
        r.Frame(0.8);
        r.Frame(0.7);
        Check(r.Current() == Phase::Recording && r.FrameTimes().empty(), "warmup-crossing frame excluded");
        r.Frame(0.6);
        Check(r.Current() == Phase::Recording, "full recording duration after warmup overshoot");
        r.Frame(0.4);
        Check(r.Current() == Phase::Done && Near(Compute(r.FrameTimes()).seconds, 1.0),
              "exact measured span");
        Telemetry t;
        t.Observe(1280, 720, 1, 8, 8, 50, 4, true, true);
        t.Observe(1024, 720, .8f, 6, 6, 60, 5, false, false);
        Check(t.samples == 2 && t.unfocusedFrames == 1 && t.resolutionChanges == 1 &&
                  t.shaderNotReadyFrames == 1 && t.minEffectiveDistance == 6 && t.minGrantedDistance == 6 &&
                  t.meshedAtStart == 50 && t.meshedAtEnd == 60 && t.peakPending == 5,
              "telemetry detects invalid comparison conditions");
        std::vector<double> varied(198, 5);
        varied.push_back(20);
        varied.push_back(100);
        auto stats = Compute(varied);
        Check(Near(stats.slowest1Fps, 1000.0 / 60.0) && Near(stats.low1Fps, 30),
              "conventional and legacy low FPS definitions");
    }
    const std::string json = ToJson(Report{});
    Check(json.find("\"frame_generation\"") != std::string::npos &&
              json.find("\"shown_fps\"") != std::string::npos,
          "json frame generation fields");
    Check(json.find("\"low_1_percent_fps\"") != std::string::npos, "json fields");
    Check(json.find("frame_times_ms") != std::string::npos && json.find("telemetry") != std::string::npos,
          "v2 report fields");
    Check(json.find("hiz_dispatches") != std::string::npos &&
              json.find("local_index_frames") != std::string::npos &&
              json.find("late_sky_frames") != std::string::npos &&
              json.find("bloom_masked_frames") != std::string::npos,
          "GPU workload counters");
    std::printf("%s\n", failures ? "benchmark selftest FAILED" : "benchmark selftest ok");
    return failures ? 1 : 0;
}
