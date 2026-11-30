class SdlGpuBackend {
public:
    struct Impl {
        struct ScopedTimer {
            unsigned &ticks;
            explicit ScopedTimer(unsigned &value) : ticks(value) {}
            ~ScopedTimer() { ++ticks; }
        };
        struct Device {
            int handle() { return 0; }
        } device;
        SDL_GPUTexture *dummyTexture = nullptr;
        std::string lastError;
        std::mutex mutex;
        unsigned backendNanos = 0;
        unsigned draws = 0;

#include ERROR_METHOD
#include PLACEHOLDER_METHOD

        void submit(const GSPrimitiveBatch &batch) {
            ++draws;
            if (batch.failure)
                setError(batch.failure);
        }
    };

    std::unique_ptr<Impl> m_impl = std::make_unique<Impl>();
    void SubmitMany(const GSPrimitiveBatch *const *batches, size_t count);
};

#include SUBMIT_METHOD

#undef ERROR_METHOD
#undef PLACEHOLDER_METHOD
#undef SUBMIT_METHOD
