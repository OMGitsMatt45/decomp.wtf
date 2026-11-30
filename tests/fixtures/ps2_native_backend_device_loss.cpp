#include <cstddef>
#include <iostream>
#include <memory>
#include <mutex>
#include <stdexcept>
#include <string>
#include <utility>

constexpr unsigned SDL_GPU_TEXTURETYPE_2D = 1;
constexpr unsigned SDL_GPU_TEXTUREFORMAT_R8G8B8A8_UNORM = 2;
constexpr unsigned SDL_GPU_SAMPLECOUNT_1 = 3;
constexpr unsigned SDL_GPU_TEXTUREUSAGE_SAMPLER = 4;
struct SDL_GPUTexture {};
struct SDL_GPUTextureCreateInfo {
    unsigned type, format, width, height, layer_count_or_depth, num_levels, sample_count, usage;
};
const char *textureError = nullptr;
const char *SDL_GetError() { return textureError; }
SDL_GPUTexture *SDL_CreateGPUTexture(int, const SDL_GPUTextureCreateInfo *) {
    static SDL_GPUTexture texture;
    return textureError ? nullptr : &texture;
}

struct GSPrimitiveBatch {
    const char *failure;
};

namespace stock {
#define ERROR_METHOD "stock-0.inc"
#define PLACEHOLDER_METHOD "stock-1.inc"
#define SUBMIT_METHOD "stock-2.inc"
#include "ps2_native_backend_device_loss.inc"
}

namespace patched {
#define ERROR_METHOD "patched-0.inc"
#define PLACEHOLDER_METHOD "patched-1.inc"
#define SUBMIT_METHOD "patched-2.inc"
#include "ps2_native_backend_device_loss.inc"
}

void require(bool result, const char *description) {
    if (!result)
        throw std::logic_error(description);
}

template<class Backend>
void checkOrdinaryOperations(Backend &backend) {
    constexpr GSPrimitiveBatch healthy{nullptr}, ordinary{"SDL_CreateGPUTexture: out of memory"};
    const GSPrimitiveBatch *batches[] = {&healthy, &ordinary, &healthy};
    backend.SubmitMany(batches, 3);
    require(backend.m_impl->draws == 3 && backend.m_impl->backendNanos == 1,
            "ordinary error interrupted submission");
    require(backend.m_impl->lastError == ordinary.failure, "ordinary error changed");
    for (const char *error : {"out of memory", "vkQueueSubmit VK_ERROR_DEVICE_LOST"}) {
        textureError = error;
        require(!backend.m_impl->createDummyTexture(), "startup failure did not return false");
        require(backend.m_impl->lastError == std::string("SDL_CreateGPUTexture(placeholder): ") + error,
                "startup failure diagnostics changed");
    }
    textureError = nullptr;
    require(backend.m_impl->createDummyTexture(), "healthy startup became unavailable");
}

int main() {
    try {
        stock::SdlGpuBackend baseline;
        patched::SdlGpuBackend candidate;
        checkOrdinaryOperations(baseline);
        checkOrdinaryOperations(candidate);

        constexpr GSPrimitiveBatch healthy{nullptr};
        constexpr GSPrimitiveBatch lost{"SDL_SubmitGPUCommandBuffer(draw): vkQueueSubmit VK_ERROR_DEVICE_LOST"};
        constexpr GSPrimitiveBatch later{"SDL_CreateGPUTexture: out of memory"};
        const GSPrimitiveBatch *batches[] = {&healthy, &lost, &later};
        baseline.SubmitMany(batches, 3);
        require(baseline.m_impl->draws == 6 && baseline.m_impl->lastError == later.failure,
                "baseline did not reproduce overwritten terminal failure");
        std::string caught;
        try {
            candidate.SubmitMany(batches, 3);
        } catch (const std::runtime_error &error) {
            caught = error.what();
        }
        require(caught == lost.failure && candidate.m_impl->lastError == lost.failure,
                "first device loss was not reported verbatim");
        require(candidate.m_impl->draws == 5 && candidate.m_impl->backendNanos == 2,
                "terminal failure did not stop the batch or unwind its timer");
        require(candidate.m_impl->mutex.try_lock(), "terminal failure left the backend locked");
        candidate.m_impl->mutex.unlock();
    } catch (const std::exception &error) {
        std::cerr << error.what() << '\n';
        return 1;
    }
}
