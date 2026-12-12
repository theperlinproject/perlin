#pragma once

#include "util/RenderWorkerBudget.hpp"

namespace perlin::platform {
    bool NeedsLowMemoryProfile(uint64_t physicalBytes, bool arm32);
    RenderWorkerBudget AndroidRenderWorkers(unsigned cores, bool lowMemory);
#ifdef __ANDROID__
    bool LowMemoryAndroid();
#endif
}
