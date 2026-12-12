#ifdef NDEBUG
#undef NDEBUG
#endif
#include "util/PerformancePolicy.hpp"
#include "client/systems/renderer/gpu/PostEffects.hpp"
#include "util/BuildTitle.hpp"
#include "client/systems/multiplayer/ModChannelQueue.hpp"
#include "client/systems/renderer/gpu/PackEntityPolicy.hpp"
#ifdef NDEBUG
#undef NDEBUG
#endif
#include <cassert>
#include <iostream>
using namespace perlin;
using namespace std::chrono;
int main() {
    using C = steady_clock;
    using performance::NextFrameDeadline;
    auto start = C::time_point{} + seconds(10);
    auto step = milliseconds(10);
    assert(NextFrameDeadline<C>(start - step, start, start, step) == start + step);
    assert(NextFrameDeadline<C>(start, start, start + milliseconds(3), step) == start + step);
    assert(NextFrameDeadline<C>(start, start, start + milliseconds(50), step) == start + milliseconds(50));
    assert(NextFrameDeadline<C>(start + seconds(3), start, start, step) == start + step);
    gpu::PostEffectInputs in;
    in.width = 1920;
    in.height = 1080;
    in.renderScale = 1;
    in.upscaler = 3;
    in.hasPostProgram = true;
    in.hasTemporalProgram = true;
    auto post = gpu::ChoosePostEffects(in);
    assert(post.active && post.temporal && !post.scaled && post.w == 1920 && post.h == 1080);
    in.javaChainReady = true;
    assert(gpu::ChoosePostEffects(in).temporal);
    in.disableUpscale = true;
    assert(!gpu::ChoosePostEffects(in).temporal);
    assert(build::WindowTitle("1.0.0", "main", "3fd392abc") == "Perlin 1.0.0 (3fd392/main)");
    assert(build::WindowTitle("1.0.0", "v1.0.0", "abcdef123") == "Perlin 1.0.0 (abcdef/v1.0.0)");
    assert(build::WindowTitle("1.0.0", "") == "Perlin 1.0.0 (dev)");
    assert(!gpu::ReversePackWinding(-1) && gpu::ReversePackWinding(1));
    assert(gpu::PackTangentSign(-1) == -1 && gpu::PackTangentSign(1) == 1);
    assert(gpu::PackGlintWritesAttachment(false, 0) && !gpu::PackGlintWritesAttachment(false, 1));
    assert(gpu::PackGlintWritesAttachment(true, 1));
    ModChannelQueue messages;
    assert(!messages.Push("other:mod", "test") && !messages.Push("perlin:", ""));
    assert(messages.Push("perlin:perlin:content", std::string(1u << 20, 'x')));
    assert(!messages.Push("perlin:mod", std::string(1u << 20, 'x')));
    assert(messages.Push("perlin:mod", "hello"));
    auto batch = messages.Take();
    assert(batch.size() == 2 && batch[1].data == "hello" && messages.Bytes() == 0);
    for (size_t i = 0; i < ModChannelQueue::MaxMessages; ++i)
        assert(messages.Push("perlin:mod", ""));
    assert(!messages.Push("perlin:mod", ""));
    messages.Clear();
    assert(messages.Bytes() == 0 && messages.Take().empty());
    std::cout << "general_performance_selftest OK\n";
}
