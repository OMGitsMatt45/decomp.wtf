#include <cstdint>
#include <cstdio>
#include <memory>
#include <stdexcept>
#include <string>
#include <vector>

constexpr uint32_t GS_PSM_CT32 = 0u;

struct Pages {
    bool marked = false;
    bool empty() const { return !marked; }
};

struct GsSurface {
    uint32_t base = 0, psm = GS_PSM_CT32, width = 64, height = 32, bufferWidth = 1;
    Pages cpuPatches, needsUpload, gpuDirty;
};

bool sampleCompatible(const GsSurface &surface, uint32_t base, uint32_t psm, uint32_t bufferWidth) {
    return surface.base == base && surface.psm == psm && surface.bufferWidth == bufferWidth;
}

enum class Stage { None, Upload, Prepare, Refresh };

class TargetFixture {
public:
    std::vector<std::unique_ptr<GsSurface>> m_surfaces;
    Stage failedOperation = Stage::None;
    std::string failure;
    std::vector<Stage> calls;

    bool applyCpuPatches(GsSurface &, std::string &error) { return simulate(Stage::Upload, error); }
    bool prepareColorView(GsSurface &, std::string &error) { return simulate(Stage::Prepare, error); }
    bool refresh(GsSurface &, std::string &error) { return simulate(Stage::Refresh, error); }

private:
    bool simulate(Stage operation, std::string &error) {
        calls.push_back(operation);
        if (operation != failedOperation)
            return true;
        error = failure;
        return false;
    }
};

namespace stock {
class GsTargetCache : public TargetFixture {
public:
    GsSurface *findSampleSource(uint32_t, uint32_t, uint32_t);
};
#include "stock.inc"
}

namespace patched {
class GsTargetCache : public TargetFixture {
public:
    GsSurface *findSampleSource(uint32_t, uint32_t, uint32_t);
};
#include "patched.inc"
}

struct Outcome {
    int selected = -1;
    std::vector<Stage> calls;
    std::string error;
    bool operator==(const Outcome &) const = default;
};

template<class Cache>
Outcome lookup(GsSurface first, Stage failureStage = Stage::None, const std::string &error = {}, bool alternate = true) {
    Cache cache;
    cache.m_surfaces.push_back(std::make_unique<GsSurface>(first));
    if (alternate)
        cache.m_surfaces.push_back(std::make_unique<GsSurface>());
    cache.failedOperation = failureStage;
    cache.failure = error;
    Outcome result;
    try {
        GsSurface *surface = cache.findSampleSource(0, GS_PSM_CT32, 1);
        if (surface)
            result.selected = surface == cache.m_surfaces.front().get() ? 0 : 1;
    } catch (const std::runtime_error &failure) {
        result.error = failure.what();
    }
    result.calls = cache.calls;
    return result;
}

void require(bool condition) {
    if (!condition)
        throw std::runtime_error("Unexpected target lookup result or GPU operation order");
}

int main() try {
    using Stock = stock::GsTargetCache;
    using Patched = patched::GsTargetCache;
    const std::string terminal = "SDL_SubmitGPUCommandBuffer(target CPU patches): vkQueueSubmit VK_ERROR_DEVICE_LOST";
    const std::string recoverable = "SDL_CreateGPUTexture: VK_ERROR_OUT_OF_DEVICE_MEMORY";
    const auto compare = [](GsSurface surface, Stage stage, const std::string &error, bool alternate, int expected) {
        const auto control = lookup<Stock>(surface, stage, error, alternate);
        const auto result = lookup<Patched>(surface, stage, error, alternate);
        require(result == control && result.selected == expected && result.error.empty());
    };
    compare({}, Stage::None, {}, true, 0);
    GsSurface incompatible;
    incompatible.base = 32;
    compare(incompatible, Stage::None, {}, false, -1);
    GsSurface mixed;
    mixed.height = 31;
    mixed.needsUpload.marked = mixed.gpuDirty.marked = true;
    compare(mixed, Stage::None, {}, true, 1);
    GsSurface modified;
    modified.cpuPatches.marked = modified.needsUpload.marked = true;
    compare(modified, Stage::None, {}, true, 0);
    for (const Stage failed : {Stage::Upload, Stage::Prepare, Stage::Refresh}) {
        compare(modified, failed, recoverable, true, 1);
        const auto swallowed = lookup<Stock>(modified, failed, terminal);
        const auto preserved = lookup<Patched>(modified, failed, terminal);
        require(swallowed.selected == 1 && swallowed.error.empty());
        require(preserved.selected == -1 && preserved.error == terminal && preserved.calls == swallowed.calls);
        require(!preserved.calls.empty() && preserved.calls.back() == failed);
    }
    std::puts("3 terminal errors preserved; 7 stock fallback and healthy cases matched");
    return 0;
} catch (const std::exception &error) {
    std::fprintf(stderr, "%s\n", error.what());
    return 1;
}
