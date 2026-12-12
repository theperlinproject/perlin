#include "util/RenderWorkerBudget.hpp"
#include "util/Platform.hpp"
#include "network/FastDownload.hpp"
#include "client/systems/gfx/MeshPlaneChannels.hpp"
#include <atomic>
#include <cstdlib>
#include <iostream>
#include <random>
#include <thread>

int main() {
    unsigned checks = 0;
    auto check = [&](bool ok) {
        ++checks;
        if (!ok) {
            std::cerr << "ARM32 check " << checks << " failed\n";
            std::exit(1);
        }
    };
    using namespace perlin;
    for (unsigned c = 0; c <= 512; ++c) {
        const auto p = ChooseRenderWorkers(c, true, false, true);
        const auto base = ChooseRenderWorkers(c, true);
        check(p.mesh >= 1 && p.mesh <= 2 && p.mesh <= base.mesh);
        check(p.decode <= 1 && p.decode <= base.decode);
        check(p.generation >= 1 && p.generation <= 2 && p.generation <= base.generation);
        check(p.general >= 1 && p.general <= 2 && p.general <= base.general);
        check(p.assets == 1 && p.uploadBytes == (4ull << 20));
    }
    for (uint64_t b : {0ull, 1ull << 30, 2ull << 30, 4ull << 30, 32ull << 30, UINT64_MAX + 0ull}) {
        check(AddressSpaceTuningBytes(b, false) == b);
        check(AddressSpaceTuningBytes(b, true) == (b ? std::min<uint64_t>(b, 2ull << 30) : 2ull << 30));
        check(TerrainPageBytes(AddressSpaceTuningBytes(b, true), 8, true) == (16ull << 20));
    }
    check(platform::RenderDistanceLimit(8) == 8);
    check(platform::RenderDistanceLimit(128) == (platform::kAndroidArm32 ? 16 : 128));
    download::Progress p;
    const uint64_t total = (5ull << 32) + 17;
    check(download::ReportProgress(p, (1ull << 32) + 23, total));
    check(p.done == (1ull << 32) + 23 && p.total == total);
    std::atomic<bool> finished = false;
    std::thread writer([&] {
        for (uint64_t i = 0; i < 100000; ++i)
            download::ReportProgress(p, (3ull << 32) | i, total);
        finished = true;
    });
    while (!finished.load()) {
        const auto done = p.done.load();
        check(done == (1ull << 32) + 23 || (done >> 32) == 3);
        check(p.total == total);
    }
    writer.join();
    check(p.done == ((3ull << 32) | 99999));
    p.cancel = true;
    check(!download::ReportProgress(p, 0, 0));
    check(p.total == total && p.done == ((3ull << 32) | 99999));
    std::mt19937 random(12345);
    for (unsigned i = 0; i < 20000; ++i) {
        int16_t at[6], a[6], b[6], other[6], oa[6], ob[6];
        int dx = random() % 16, dy = random() % 16;
        for (int k = 0; k < 6; ++k) {
            at[k] = random() % 256;
            a[k] = oa[k] = static_cast<int>(random() % 511) - 255;
            b[k] = ob[k] = static_cast<int>(random() % 511) - 255;
            other[k] = static_cast<int16_t>(at[k] + dx * a[k] + dy * b[k]);
        }
        check(mesh::ContinueChannels(at, a, b, other, oa, ob, dx, dy));
        other[random() % 6] ^= 1;
        check(!mesh::ContinueChannels(at, a, b, other, oa, ob, dx, dy));
    }
    std::cout << checks << " worker, address space, download atomic and meshing checks passed\n";
}
