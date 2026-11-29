// Actual pinned SetDef/ExecStore bodies against a packet recorder. No renderer.
#include <algorithm>
#include <array>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <stdexcept>
#include <string>
#include <utility>
#include <vector>

constexpr uint32_t kRamSize = 65536, kImage = 0x800, kStack = 0x100;
constexpr uint32_t kDestination = 0x2000, kPacket = 0x4000;
struct R5900Context { std::array<uint32_t, 32> gpr{}; };
uint32_t getRegU32(R5900Context *ctx, unsigned reg) { return ctx->gpr[reg]; }
void setReturnS32(R5900Context *ctx, int32_t value) { ctx->gpr[2] = uint32_t(value); }
uint8_t *getMemPtr(uint8_t *ram, uint32_t address) { return address < kRamSize ? ram + address : nullptr; }
const uint8_t *getConstMemPtr(uint8_t *ram, uint32_t address) { return getMemPtr(ram, address); }
void check(bool value, const char *message) { if (!value) throw std::runtime_error(message); }

struct PS2Runtime {
    struct Memory {
        uint8_t *ram;
        uint32_t madr = 0, qwc = 0;
        std::vector<std::string> events;
        std::vector<uint8_t> packet;
        void writeIORegister(uint32_t address, uint32_t value) {
            events.push_back("io");
            if (address == 0x1000a010) madr = value;
            else if (address == 0x1000a020) qwc = value;
            else check(address == 0x1000a000 && value == 0x101, "Unexpected GIF DMA command");
        }
        void processPendingTransfers() {
            events.push_back("transfer");
            check(madr <= kRamSize && qwc * 16 <= kRamSize - madr, "Out-of-bounds packet");
            packet.assign(ram + madr, ram + madr + qwc * 16);
        }
    } mem;
    struct Graphics {
        Memory &memory;
        uint32_t consumeLocalToHostBytes(uint8_t *dst, uint32_t count) {
            memory.events.push_back("consume");
            uint64_t bitbltbuf = 0;
            std::memcpy(&bitbltbuf, memory.packet.data() + 16, 8);
            for (uint32_t index = 0; index < count / 4; ++index) {
                const uint32_t word = (uint32_t(bitbltbuf & 0x3fff) << 16) | index;
                std::memcpy(dst + index * 4, &word, 4);
            }
            return count;
        }
    } graphics;
    bool failSync = false, failAllocation = false;
    explicit PS2Runtime(uint8_t *ram) : mem{ram}, graphics{mem} {}
    bool syncCoreSubsystems() { mem.events.push_back("sync"); return !failSync; }
    uint32_t guestMalloc(uint32_t size, uint32_t alignment) {
        mem.events.push_back("alloc");
        check(size == 80 && alignment == 16, "Store setup allocation changed");
        return failAllocation ? 0 : kPacket;
    }
    void guestFree(uint32_t address) { check(address == kPacket, "Wrong guest free"); mem.events.push_back("free"); }
    Memory &memory() { return mem; }
    Graphics &gs() { return graphics; }
};
PS2Runtime *recording = nullptr;
void ps2TraceGuestRangeWrite(uint8_t *, uint32_t, uint32_t, const char *, R5900Context *) {
    check(recording != nullptr, "Missing trace recorder"); recording->mem.events.push_back("trace");
}

namespace original {
#include "original_store_image_runtime.inc"
}
namespace corrected {
#include "store_image_runtime.inc"
}

namespace {
using Ram = std::array<uint8_t, kRamSize>;
void put32(Ram &ram, uint32_t address, uint32_t value) { std::memcpy(ram.data() + address, &value, 4); }
struct Result {
    Ram ram{};
    R5900Context context;
    std::vector<std::string> events;
    std::vector<uint8_t> packet;
};
Result run(bool fixed, unsigned layout, uint32_t bp, uint32_t bw, uint32_t psm, unsigned error) {
    Result result;
    result.ram.fill(0xcd);
    auto &ctx = result.context;
    ctx.gpr[4] = kImage; ctx.gpr[29] = kStack;
    for (uint32_t at = 0; at < 32; at += 4) put32(result.ram, kStack + at, 0);
    const uint32_t width = error == 5 ? 0 : 8, height = 8;
    if (layout < 2) {
        ctx.gpr[5] = bp; ctx.gpr[6] = bw; ctx.gpr[7] = psm;
        if (layout == 0) {
            ctx.gpr[8] = 397; ctx.gpr[9] = 430; ctx.gpr[10] = width; ctx.gpr[11] = height;
        } else {
            put32(result.ram, kStack + 16, 397); put32(result.ram, kStack + 20, 430);
            put32(result.ram, kStack + 24, width); put32(result.ram, kStack + 28, height);
        }
    } else {
        check(bw == 0 && psm == 0, "Legacy layout only represents zero fallback width/PSM");
        ctx.gpr[5] = 397; ctx.gpr[6] = 430; ctx.gpr[7] = width;
        put32(result.ram, kStack + 16, height); put32(result.ram, kStack + 20, bp);
    }
    PS2Runtime runtime(result.ram.data()); recording = &runtime;
    if (fixed) corrected::sceGsSetDefStoreImage(result.ram.data(), &ctx, &runtime);
    else original::sceGsSetDefStoreImage(result.ram.data(), &ctx, &runtime);
    check(ctx.gpr[2] == 0 && result.ram[kImage - 1] == 0xcd && result.ram[kImage + 12] == 0xcd,
          "SetDef changed surrounding memory or return value");
    corrected::GsImageMem image{}; std::memcpy(&image, result.ram.data() + kImage, sizeof(image));
    check(image.vram_addr == uint16_t(bp) && image.vram_width == uint8_t(bw) && image.psm == uint8_t(psm) &&
          image.x == 397 && image.y == 430 && image.width == width && image.height == height,
          "SetDef changed the original descriptor units");
    ctx.gpr[4] = error == 3 ? kRamSize : kImage;
    ctx.gpr[5] = error == 4 ? kRamSize : kDestination;
    runtime.failSync = error == 2; runtime.failAllocation = error == 6;
    auto *owner = error == 1 ? nullptr : &runtime;
    if (fixed) corrected::sceGsExecStoreImage(result.ram.data(), &ctx, owner);
    else original::sceGsExecStoreImage(result.ram.data(), &ctx, owner);
    result.events = std::move(runtime.mem.events); result.packet = std::move(runtime.mem.packet);
    recording = nullptr;
    return result;
}
std::array<uint64_t, 10> expected(uint32_t bp, uint32_t bw, uint32_t psm) {
    // Original SDK SetDefStoreImage writes a1 directly into SBP, a2<<16 into
    // SBW, and a3<<24 into SPSM. Keep every other current runtime setup bit.
    return {0x1000000000008004ull, 0xeull,
            (uint64_t{1} << 48) | (uint64_t(psm & 63) << 24) | (uint64_t((bw ? bw : 1) & 63) << 16) | (bp & 0x3fff),
            0x50, 397ull | (430ull << 16), 0x51, 8ull | (8ull << 32), 0x52, 1ull, 0x53};
}
}

int main() try {
    unsigned cases = 0, changed = 0, fallback = 0;
    for (uint32_t bp : {0u, 1u, 31u, 32u, 64u, 0x1c00u, 0x2000u, 0x3fffu})
        for (unsigned layout = 0; layout < 3; ++layout)
            for (uint32_t bw : {0u, 8u}) for (uint32_t psm : {0u, 48u}) {
                if (layout == 2 && (bw || psm)) continue;
                auto stock = run(false, layout, bp, bw, psm, 0);
                auto fixed = run(true, layout, bp, bw, psm, 0);
                const auto packet = expected(bp, bw, psm);
                check(fixed.packet.size() == sizeof(packet) && std::memcmp(fixed.packet.data(), packet.data(), sizeof(packet)) == 0,
                      "Corrected packet differs from the authenticated SDK address units");
                check(stock.events == fixed.events && fixed.events == std::vector<std::string>{"sync", "alloc", "io", "io", "io", "transfer", "trace", "consume", "free"},
                      "Store operation order changed");
                check(stock.context.gpr == fixed.context.gpr, "Store return/register state changed");
                auto controlPacket = packet;
                controlPacket[2] = (controlPacket[2] & ~uint64_t{0x3fff}) | ((uint16_t(bp) * 8u) & 0x3fff);
                check(std::memcmp(stock.packet.data(), controlPacket.data(), sizeof(controlPacket)) == 0,
                      "The original control no longer reproduces the eightfold address defect");
                std::memcpy(stock.ram.data() + kPacket, fixed.ram.data() + kPacket, 80);
                std::memcpy(stock.ram.data() + kDestination, fixed.ram.data() + kDestination, 256);
                check(stock.ram == fixed.ram, "Address repair changed unrelated guest bytes");
                changed += stock.packet != fixed.packet; ++cases;
            }
    for (unsigned error = 1; error <= 6; ++error) {
        const auto stock = run(false, 0, 0x1c00, 8, 48, error);
        const auto fixed = run(true, 0, 0x1c00, 8, 48, error);
        check(stock.ram == fixed.ram && stock.context.gpr == fixed.context.gpr && stock.events == fixed.events &&
              stock.packet.empty() && fixed.packet.empty() && fixed.context.gpr[2] == 0xffffffffu,
              "Store error/fallback behavior changed"); ++fallback;
    }
    check(cases == 72 && changed > 0 && fallback == 6, "Wrong packet-fixture coverage");
    std::printf("72 exact Store packets; 6 unchanged error paths; SDK transfer blocks preserved\n");
    return 0;
} catch (const std::exception &error) { std::fprintf(stderr, "%s\n", error.what()); return 1; }
