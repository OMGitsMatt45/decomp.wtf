#include "runtime/gs/gs_types.h"

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <stdexcept>
#include <utility>
#include <vector>

constexpr uint32_t kRamSize = 0x4000u;

struct R5900Context {
    std::array<uint32_t, 32> gpr{};
};

uint32_t getRegU32(R5900Context *context, unsigned reg) { return context->gpr[reg]; }
void setReturnS32(R5900Context *context, int32_t value) { context->gpr[2] = static_cast<uint32_t>(value); }
uint8_t *getMemPtr(uint8_t *memory, uint32_t address) { return address < kRamSize ? memory + address : nullptr; }
const uint8_t *getConstMemPtr(uint8_t *memory, uint32_t address) { return getMemPtr(memory, address); }

struct PS2Runtime {
    struct Memory {
        struct Display {
            uint64_t pmode{}, smode2{}, dispfb1{}, display1{}, dispfb2{}, display2{}, bgcolor{};
        } display;
        Display &gs() { return display; }
    } registers;

    struct Graphics {
        std::vector<std::pair<uint8_t, uint64_t>> writes;
        void writeRegister(uint8_t reg, uint64_t value) { writes.emplace_back(reg, value); }
    } graphics;

    Memory &memory() { return registers; }
    Graphics &gs() { return graphics; }
    bool syncCoreSubsystems() { return true; }
};

namespace ps2_stubs {

void sceGszbufaddr(uint8_t *, R5900Context *context, PS2Runtime *) { setReturnS32(context, 120); }

#include "draw_environment_runtime.inc"

} // namespace ps2_stubs

namespace {

using namespace ps2_stubs;
constexpr uint32_t kEnv = 0x400u;
constexpr uint32_t kStack = 0x100u;
constexpr uint64_t kEopPackedAd = (uint64_t{1} << 60) | (uint64_t{1} << 15);
constexpr uint64_t kQ1 = uint64_t{0x3f800000u} << 32;
constexpr std::array<uint8_t, 8> kDraw = {
    GS_REG_FRAME_1, GS_REG_ZBUF_1, GS_REG_XYOFFSET_1, GS_REG_SCISSOR_1,
    GS_REG_PRMODECONT, GS_REG_COLCLAMP, GS_REG_DTHE, GS_REG_TEST_1,
};
constexpr std::array<uint8_t, 6> kClear = {
    GS_REG_TEST_1, GS_REG_PRIM, GS_REG_RGBAQ, GS_REG_XYZ2, GS_REG_XYZ2, GS_REG_TEST_1,
};

static_assert(sizeof(GsDBuffMem) == 0x230u);
static_assert(offsetof(GsDBuffMem, giftag0) == 0x50u && offsetof(GsDBuffMem, giftag1) == 0x140u);
static_assert(offsetof(GsDBuffMem, clear0) == 0xe0u && offsetof(GsDBuffMem, clear1) == 0x1d0u);

void check(bool result, const char *message) {
    if (!result)
        throw std::runtime_error(message);
}

void put32(std::array<uint8_t, kRamSize> &memory, uint32_t address, uint32_t word) {
    std::memcpy(memory.data() + address, &word, sizeof(word));
}

GsDBuffMem setup(std::array<uint8_t, kRamSize> &memory, PS2Runtime &runtime,
                 bool registerArgs, uint32_t clearArg) {
    R5900Context context{};
    context.gpr[4] = kEnv;
    context.gpr[6] = 640u;
    context.gpr[7] = 448u;
    context.gpr[29] = kStack;
    if (registerArgs) {
        context.gpr[8] = 2u;
        context.gpr[9] = 58u;
        context.gpr[10] = clearArg;
    }

    memory.fill(0xcd);
    put32(memory, kStack + 16u, registerArgs ? 3u : 2u);
    put32(memory, kStack + 20u, registerArgs ? 48u : 58u);
    put32(memory, kStack + 24u, registerArgs ? (clearArg == 1u ? 0u : 1u) : clearArg);
    sceGsSetDefDBuff(memory.data(), &context, &runtime);
    check(context.gpr[2] == 0u, "Draw environment setup failed");
    check(memory[kEnv - 1u] == 0xcdu && memory[kEnv + sizeof(GsDBuffMem)] == 0xcdu, "DBuff changed adjacent guest memory");

    GsDBuffMem db{};
    std::memcpy(&db, memory.data() + kEnv, sizeof(db));
    const bool seeded = static_cast<uint16_t>(clearArg) != 0u;
    const auto tag = kEopPackedAd | (seeded ? 14u : 8u);
    check(db.giftag0.lo == tag && db.giftag1.lo == tag && db.giftag0.hi == 0xeu && db.giftag1.hi == 0xeu,
          "Both GIF tags must contain the exact packed A+D count and descriptor");
    for (const auto *draw : {&db.draw0, &db.draw1}) {
        std::array<GsRegPairMem, kDraw.size()> records{};
        std::memcpy(records.data(), draw, sizeof(records));
        for (size_t index = 0; index < records.size(); ++index)
            check(records[index].reg == kDraw[index], "The eight draw register pairs changed");
        check(draw->test1.value == 0x50000u && ((draw->zbuf1.value >> 24) & 15u) == 10u,
              "Trailing ABI did not preserve ZTEST or ZPSM");
    }
    for (const auto *clear : {&db.clear0, &db.clear1}) {
        if (!seeded) {
            const GsClearMem blank{};
            check(std::memcmp(clear, &blank, sizeof(blank)) == 0, "An untagged clear payload was initialized");
            continue;
        }
        std::array<GsRegPairMem, kClear.size()> records{};
        std::memcpy(records.data(), clear, sizeof(records));
        for (size_t index = 0; index < records.size(); ++index)
            check(records[index].reg == kClear[index], "A clear must consist of six valid context-1 register pairs");
        check(clear->testa.value == 0x30000u && clear->testb.value == 0x50000u &&
                  clear->prim.value == GS_PRIM_SPRITE && clear->rgbaq.value == kQ1 &&
                  clear->xyz2a.value == 0x72006c00u && clear->xyz2b.value == 0x8e009400u,
              "Seeded clear packet does not match the stock TEST, SPRITE, RGBAQ or vertex values");
    }
    return db;
}

void swap(std::array<uint8_t, kRamSize> &memory, PS2Runtime &runtime,
          const GsDBuffMem &db, uint32_t which, bool expectClear) {
    std::memcpy(memory.data() + kEnv, &db, sizeof(db));
    runtime.graphics.writes.clear();
    R5900Context context{};
    context.gpr[4] = kEnv;
    context.gpr[5] = which;
    sceGsSwapDBuff(memory.data(), &context, &runtime);
    const auto &draw = which ? db.draw1 : db.draw0;
    const auto &clear = which ? db.clear1 : db.clear0;
    const auto &writes = runtime.graphics.writes;
    check(runtime.registers.display.dispfb1 == db.disp[which].dispfb && context.gpr[2] == (which ^ 1u),
          "Swap used the wrong display page or next-buffer return value");
    check(writes.size() == kDraw.size() + (expectClear ? kClear.size() : 0u) && writes.front().second == draw.frame1.value,
          "Swap wrote the wrong draw or clear payload length");
    for (size_t index = 0; index < kDraw.size(); ++index)
        check(writes[index].first == kDraw[index], "Swap changed the selected draw order");
    if (expectClear) {
        for (size_t index = 0; index < kClear.size(); ++index)
            check(writes[kDraw.size() + index].first == kClear[index], "Clear did not follow the selected draw environment");
        check(writes[kDraw.size() + 2u].second == clear.rgbaq.value, "Swap consumed the other buffer's clear color");
    }
}

} // namespace

int main() try {
    std::array<uint8_t, kRamSize> memory{};
    PS2Runtime runtime;
    setup(memory, runtime, true, 0u);
    setup(memory, runtime, true, 0x10000u);
    setup(memory, runtime, false, 0u);
    setup(memory, runtime, false, 1u);
    auto db = setup(memory, runtime, true, 1u);
    db.disp[0].dispfb |= 51u;
    db.disp[1].dispfb |= 71u;
    db.draw0.frame1.value |= 81u;
    db.draw1.frame1.value |= 91u;
    db.clear0.rgbaq.value |= 0x10203040u;
    db.clear1.rgbaq.value |= 0x50403020u;
    swap(memory, runtime, db, 0u, true);
    swap(memory, runtime, db, 1u, true);
    db.giftag0.lo = kEopPackedAd | 8u;
    swap(memory, runtime, db, 0u, false);
    swap(memory, runtime, db, 1u, true);
    db.clear1.xyz2b.reg = GS_REG_RGBAQ;
    swap(memory, runtime, db, 1u, false);
    return 0;
} catch (const std::exception &error) {
    std::fprintf(stderr, "%s\n", error.what());
    return 1;
}
