#include "util/AndroidPerformance.hpp"

#ifdef __ANDROID__
#include "util/Platform.hpp"
#include "util/SystemInfo.hpp"
#include "util/ThreadPool.hpp"
#include <unistd.h>
#endif

namespace perlin::platform {
    bool NeedsLowMemoryProfile(uint64_t physicalBytes, bool arm32) {
        return arm32 || (physicalBytes != 0 && physicalBytes <= (4ull << 30));
    }

    RenderWorkerBudget AndroidRenderWorkers(unsigned cores, bool lowMemory) {
        auto budget = ChooseRenderWorkers(cores, true, false, lowMemory);
        // Keep the existing single oversized mesh exception in CanUploadMesh.
        if (lowMemory)
            budget.uploadBytes = 2ull << 20;
        return budget;
    }

#ifdef __ANDROID__
    bool LowMemoryAndroid() {
        // Use total RAM once. Free memory fluctuates during pack loads and world changes.
        static const bool lowMemory = [] {
            uint64_t bytes = sysinfo::TotalMemory();
            if (!bytes) {
                const long pages = sysconf(_SC_PHYS_PAGES);
                const long size = sysconf(_SC_PAGESIZE);
                if (pages > 0 && size > 0)
                    bytes = static_cast<uint64_t>(pages) * size;
            }
            return NeedsLowMemoryProfile(bytes, kAndroidArm32);
        }();
        return lowMemory;
    }
#endif
}

#ifdef __ANDROID__
namespace perlin {
    RenderWorkerBudget DefaultRenderWorkers() {
        return platform::AndroidRenderWorkers(HardwareThreads(), platform::LowMemoryAndroid());
    }
}
#endif
