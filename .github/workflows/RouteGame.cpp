#include "RouteGame.h"

#include <dlfcn.h>
#include <link.h>

#include <pl/memory/Hook.hpp>
#include <pl/memory/Signature.hpp>

#include <algorithm>
#include <atomic>
#include <cctype>
#include <chrono>
#include <climits>
#include <cmath>
#include <cstdarg>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <mutex>
#include <string>
#include <unordered_map>
#include <vector>

#include "GameMove.h"
#include "IGame.h"
#include "RouteAssist.h"
#include "RouteDriver.h"
#include "RouteSignatures.h"
#include "RouteState.h"
#include "RwConfig.h"
#include "RwDiag.h"
#include "RwSafe.h"

namespace routewalker {
namespace {

struct BlockPos {
    int x, y, z;
};

using TickFn = void (*)(void*, void*, void*, void*, void*, void*, void*, void*);
using GetBlockFn = const void* (*)(void*, const void*, int);
using IsSolidFn = bool (*)(void*, const void*);
using StartDestroyFn = bool (*)(void*, const void*, std::uint8_t, bool*);

constexpr const char* kLibrary = "libminecraftpe.so";

// UNVERIFIED offsets (BedrockTools 1.5.14). Only read, never written. The probe log checks them.
constexpr std::size_t kPlayerInventoryPtr = 0x590;
constexpr std::size_t kInventoryContainer = 0xB8;
constexpr std::size_t kContainerItems = 0x140;
constexpr std::size_t kItemStride = 0x98;
constexpr std::size_t kPlayerScanBytes = 0x1800;

TickFn gTickOrig = nullptr;
GetBlockFn gGetBlockOrig = nullptr;
GetBlockFn gGetBlockFn = nullptr;
IsSolidFn gIsSolid = nullptr;

std::atomic<bool> gEnabled{true};
std::atomic<bool> gTickHooked{false};
std::atomic<int> gCameraMode{0};
std::atomic<long long> gFirstTickMs{0};
std::atomic<void*> gLocalPlayer{nullptr};
std::atomic<long long> gLocalPlayerMs{0};
std::atomic<void*> gBlockSource{nullptr};
std::atomic<unsigned> gBsTick{0};
std::atomic<void*> gGameMode{nullptr};
std::atomic<unsigned> gTickCalls{0};
std::atomic<unsigned> gLocalTicks{0};
std::atomic<unsigned> gDestroyCalls{0};
std::atomic<unsigned> gWalkApplied{0};
std::atomic<unsigned> gWalkFailed{0};
std::atomic<unsigned> gBlockCalls{0};
std::atomic<bool> gUseBlocks{true};
std::atomic<bool> gMoveInputFound{false};
std::atomic<const void*> gAirBlock{nullptr};
std::atomic<bool> gNamesOk{false};

std::mutex gInstallMutex;
std::uintptr_t gLibBase = 0;
std::uintptr_t gCodeLow = 0;
std::uintptr_t gCodeHigh = 0;
int gResolveAttempts = 0;
bool gDisabled = false;
bool gUseFallback = false;
thread_local bool tInLocalTick = false;

guard::Stage gStageTick{"tickhook", 30};
guard::Stage gStageBlockHook{"blockhook", 30};
guard::Stage gStageGm{"gmhook", 1};
guard::Stage gStageWalk{"walk", 20};
guard::Stage gStageBlocks{"blocks", 20};
guard::Stage gStageInv{"inv", 1};
bool gWalkTick = false;
bool gWalkPrev = false;
bool gBlocksTick = false;
bool gBlocksPrev = false;

void armWalk() {
    if (!gWalkPrev && gStageWalk.done) gStageWalk.rearm();
    gStageWalk.start();
    gWalkTick = true;
}

void armBlocks() {
    if (!gBlocksPrev && gStageBlocks.done) gStageBlocks.rearm();
    gStageBlocks.start();
    gBlocksTick = true;
}

long long nowMs() {
    return std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now().time_since_epoch()).count();
}

int collectModule(struct dl_phdr_info* info, size_t, void*) {
    if (!info->dlpi_name || !std::strstr(info->dlpi_name, kLibrary)) return 0;
    gLibBase = info->dlpi_addr;
    for (int i = 0; i < info->dlpi_phnum; ++i) {
        const ElfW(Phdr)& ph = info->dlpi_phdr[i];
        if (ph.p_type != PT_LOAD || !(ph.p_flags & PF_X)) continue;
        const std::uintptr_t lo = info->dlpi_addr + ph.p_vaddr;
        const std::uintptr_t hi = lo + ph.p_memsz;
        if (!gCodeLow || lo < gCodeLow) gCodeLow = lo;
        if (hi > gCodeHigh) gCodeHigh = hi;
    }
    return 1;
}

std::uintptr_t rel(const void* p) {
    const auto v = reinterpret_cast<std::uintptr_t>(p);
    return (gLibBase && v >= gLibBase) ? v - gLibBase : v;
}

// ---- probe log -----------------------------------------------------------------------------

struct ProbeState {
    int lines = 0;
    int maxLines = 900;
    bool capped = false;
    std::uint32_t lastState = 0xFFFFFFFFu;
    std::uint32_t lastRaw = 0xFFFFFFFFu;
    float lastAx = -9.f;
    float lastAy = -9.f;
    int moveLogs = 0;
    bool wroteLastTick = false;
    std::vector<std::uint32_t> invWords;
    int invWordLogs = 0;
    bool invChainLogged = false;
    std::string lastHotbar;
    int hotbarLogs = 0;
    void* scannedBs = nullptr;
    void* scannedGm = nullptr;
    int airTries = 0;
    unsigned noBsTicks = 0;
    int bsLogs = 0;
};

ProbeState gProbe;

__attribute__((format(printf, 1, 2))) void plog(const char* fmt, ...) {
    if (gProbe.lines >= gProbe.maxLines) {
        if (!gProbe.capped) {
            gProbe.capped = true;
            diag::logf("probe line limit reached (%d). Raise probe_max_lines in RouteWalker_config.txt for more", gProbe.maxLines);
        }
        return;
    }
    char buf[1024];
    va_list ap;
    va_start(ap, fmt);
    std::vsnprintf(buf, sizeof buf, fmt, ap);
    va_end(ap);
    ++gProbe.lines;
    diag::logf("%s", buf);
}

// ---- block names -----------------------------------------------------------------------------

bool readChunked(const void* address, unsigned char* out, std::size_t size) {
    std::memset(out, 0, size);
    bool any = false;
    for (std::size_t at = 0; at < size; at += 0x40) {
        const std::size_t n = std::min<std::size_t>(0x40, size - at);
        if (mem::safeRead(static_cast<const unsigned char*>(address) + at, out + at, n)) any = true;
        else if (at == 0) return false;
    }
    return any;
}

bool findMinecraft(const unsigned char* b, std::size_t n, std::string& out) {
    static const char key[] = "minecraft:";
    for (std::size_t i = 0; i + 10 <= n; ++i) {
        if (std::memcmp(b + i, key, 10) != 0) continue;
        std::size_t j = i;
        out.clear();
        while (j < n && out.size() < 48 && (std::isalnum(b[j]) || b[j] == '_' || b[j] == ':')) out.push_back(static_cast<char>(b[j++]));
        return out.size() > 10;
    }
    return false;
}

struct NamePath {
    bool known = false;
    int a = -1;
    int b = -1;
};
NamePath gNamePath;
int gNameSearches = 0;

bool searchName(const void* blk, std::string& out, NamePath& path) {
    unsigned char b0[0x100];
    if (!readChunked(blk, b0, sizeof b0)) return false;
    if (findMinecraft(b0, sizeof b0, out)) {
        path = {true, -1, -1};
        return true;
    }
    for (int a = 0; a < 0x100; a += 8) {
        std::uint64_t p = 0;
        std::memcpy(&p, b0 + a, 8);
        if (!mem::plausiblePtr(p)) continue;
        unsigned char b1[0x100];
        if (!readChunked(reinterpret_cast<const void*>(static_cast<std::uintptr_t>(p)), b1, sizeof b1)) continue;
        if (findMinecraft(b1, sizeof b1, out)) {
            path = {true, a, -1};
            return true;
        }
        for (int b = 0; b < 0x100; b += 8) {
            std::uint64_t q = 0;
            std::memcpy(&q, b1 + b, 8);
            if (!mem::plausiblePtr(q)) continue;
            unsigned char b2[0x80];
            if (!readChunked(reinterpret_cast<const void*>(static_cast<std::uintptr_t>(q)), b2, sizeof b2)) continue;
            if (findMinecraft(b2, sizeof b2, out)) {
                path = {true, a, b};
                return true;
            }
        }
    }
    return false;
}

bool readByPath(const void* blk, const NamePath& path, std::string& out) {
    unsigned char buf[0x100];
    if (path.a < 0) {
        return readChunked(blk, buf, sizeof buf) && findMinecraft(buf, sizeof buf, out);
    }
    std::uint64_t p = 0;
    if (!mem::rd(blk, static_cast<std::size_t>(path.a), p) || !mem::plausiblePtr(p)) return false;
    const void* second = reinterpret_cast<const void*>(static_cast<std::uintptr_t>(p));
    if (path.b < 0) return readChunked(second, buf, sizeof buf) && findMinecraft(buf, sizeof buf, out);
    std::uint64_t q = 0;
    if (!mem::rd(second, static_cast<std::size_t>(path.b), q) || !mem::plausiblePtr(q)) return false;
    unsigned char b2[0x80];
    return readChunked(reinterpret_cast<const void*>(static_cast<std::uintptr_t>(q)), b2, sizeof b2) && findMinecraft(b2, sizeof b2, out);
}

std::string nameOf(const void* blk) {
    std::string out;
    if (!blk) return out;
    if (gNamePath.known && readByPath(blk, gNamePath, out)) return out;
    if (gNameSearches >= 8) return std::string();
    ++gNameSearches;
    NamePath found;
    if (searchName(blk, out, found)) {
        if (!gNamePath.known) {
            gNamePath = found;
            gNamesOk.store(true);
            diag::logf("block name found at block+%d -> +%d : %s (offsets are relative to the Block pointer)", found.a, found.b, out.c_str());
        }
        return out;
    }
    diag::logf("block name search failed for block %p (attempt %d)", blk, gNameSearches);
    return std::string();
}

std::unordered_map<const void*, BlockKind> gKindCache;

BlockKind nonSolidKind(const void* blk) {
    const auto it = gKindCache.find(blk);
    if (it != gKindCache.end()) return it->second;
    const std::string name = nameOf(blk);
    BlockKind kind = BlockKind::Other;
    if (name.find("lava") != std::string::npos) kind = BlockKind::Lava;
    else if (name.find("water") != std::string::npos) kind = BlockKind::Water;
    if (!name.empty() || gNameSearches >= 8) {
        gKindCache[blk] = kind;
        if (gKindCache.size() <= 40)
            diag::logf("block %p name=%s kind=%d (0 air,1 solid,2 lava,3 water,4 other)", blk, name.empty() ? "?" : name.c_str(), static_cast<int>(kind));
    }
    return kind;
}

BlockKind classify(void* bs, int x, int y, int z) {
    const BlockPos pos{x, y, z};
    const void* blk = gGetBlockFn(bs, &pos, 0);
    if (!blk) return BlockKind::Other;
    if (blk == gAirBlock.load()) return BlockKind::Air;
    if (gIsSolid(bs, &pos)) return BlockKind::Solid;
    return nonSolidKind(blk);
}

// ---- IGame -----------------------------------------------------------------------------------

class RealGame final : public IGame {
public:
    void begin(void* actor) {
        actor_ = actor;
        feetOk_ = game::readFeet(actor, feet_);
        usedBlocks_ = false;
    }
    bool usedBlocks() const { return usedBlocks_; }

    bool blocksAvailable() const {
        if (!gUseBlocks.load() || guard::tripped("blocks") || guard::tripped("blockhook")) return false;
        return gGetBlockOrig && gGetBlockFn && gIsSolid;
    }

    bool blocksReady() const {
        if (!blocksAvailable()) return false;
        if (!gBlockSource.load() || !gAirBlock.load()) return false;
        return gLocalTicks.load() - gBsTick.load() <= 60;
    }

    bool inWorld() override { return actor_ && feetOk_; }
    Position playerFeet() override { return feet_; }

    bool onGround() override {
        if (!feetOk_) return false;
        if (blocksReady()) {
            armBlocks();
            usedBlocks_ = true;
            return classify(gBlockSource.load(), static_cast<int>(std::floor(feet_.x)), static_cast<int>(std::floor(feet_.y - 0.05)),
                            static_cast<int>(std::floor(feet_.z))) == BlockKind::Solid;
        }
        const double f = feet_.y - std::floor(feet_.y);
        return f < 0.03 || f > 0.97;
    }

    BlockKind blockAt(int x, int y, int z) override {
        if (!blocksReady()) return BlockKind::Other;
        armBlocks();
        usedBlocks_ = true;
        ++gBlockCalls;
        return classify(gBlockSource.load(), x, y, z);
    }

    void walkToward(double x, double z) override {
        if (guard::tripped("walk")) return;
        armWalk();
        if (mover_.walk(actor_, x, z)) {
            ++gWalkApplied;
            wrote_ = true;
        } else if (++gWalkFailed <= 5) {
            diag::logf("walk write failed (attempt %u): MoveInput component or rotation not reachable", gWalkFailed.load());
        }
    }
    void stopWalking() override { mover_.stop(); }
    void jump() override { mover_.requestJump(); }
    void selectHotbar(int slot) override {
        if (!warnedHotbar_) {
            warnedHotbar_ = true;
            diag::logf("selectHotbar(%d) ignored: switching the hotbar slot is not implemented in this build", slot);
        }
    }
    int hotbarBlockId(int) override { return -1; }
    bool placeBlockAt(int, int, int) override { return false; }
    bool breakBlockAt(int, int, int) override { return false; }

    const char* unsupported(const char* feature) override {
        const std::string f = feature ? feature : "";
        if (f == "walk") {
            if (guard::tripped("walk")) return "Walking was switched off by the crash guard after the last crash. Set probe_retry=1 in RouteWalker_config.txt and restart the game.";
            if (!gMoveInputFound.load()) return "The walking input was not found in this game build. Send RouteWalker_diagnostic.txt for analysis.";
            if (blocksAvailable() && !blocksReady()) return "Block reading is not ready yet. Stay in the world for a few seconds and press Start again. If it keeps happening, send RouteWalker_diagnostic.txt.";
            if (!blocksAvailable() && !warnedBlind_) {
                warnedBlind_ = true;
                diag::logf("WARNING: route starts without block reading (no hole, ground or lava checks). Keep the path flat and away from lava");
            }
            return nullptr;
        }
        if (f == "mine") return "Auto mine is not in this build yet. Turn off Auto mine in the Control tab, then press Start.";
        if (f == "place") return "Bridging is not in this build yet. Turn off Bridge over holes in the Control tab, then press Start.";
        return nullptr;
    }

    bool takeWrote() {
        const bool w = wrote_;
        wrote_ = false;
        return w;
    }

private:
    void* actor_ = nullptr;
    Position feet_;
    bool feetOk_ = false;
    bool usedBlocks_ = false;
    bool wrote_ = false;
    bool warnedHotbar_ = false;
    bool warnedBlind_ = false;
    game::Mover mover_;
};

RealGame gGame;
RouteAssist gAssist;

// ---- block source capture --------------------------------------------------------------------

struct Candidate {
    void* ptr;
    unsigned count;
};
Candidate gCand[4];
int gCandN = 0;

void noteBlockSource(void* bs) {
    for (int i = 0; i < gCandN; ++i) {
        if (gCand[i].ptr == bs) {
            ++gCand[i].count;
            return;
        }
    }
    if (gCandN < 4) gCand[gCandN++] = Candidate{bs, 1};
}

const void* getBlockDetour(void* bs, const void* pos, int layer) {
    if (tInLocalTick) noteBlockSource(bs);
    return gGetBlockOrig ? gGetBlockOrig(bs, pos, layer) : nullptr;
}

void finalizeBlockSource() {
    if (gCandN == 0) {
        if (++gProbe.noBsTicks == 200 && !gBlockSource.load())
            diag::logf("no GetBlock calls were seen during 200 player ticks: block reading is unavailable (hook not on the used path?)");
        return;
    }
    Candidate best = gCand[0];
    for (int i = 1; i < gCandN; ++i)
        if (gCand[i].count > best.count) best = gCand[i];
    void* prev = gBlockSource.load();
    gBlockSource.store(best.ptr);
    gBsTick.store(gLocalTicks.load());
    if (prev != best.ptr && gProbe.bsLogs++ < 12) {
        std::string list;
        for (int i = 0; i < gCandN; ++i) {
            char tmp[48];
            std::snprintf(tmp, sizeof tmp, " %p x%u", gCand[i].ptr, gCand[i].count);
            list += tmp;
        }
        diag::logf("BlockSource now %p (candidates:%s)", best.ptr, list.c_str());
    }
    gCandN = 0;
}

// ---- GameMode capture ------------------------------------------------------------------------

template <int N>
struct StartDestroyHook {
    static inline StartDestroyFn orig = nullptr;
    static bool detour(void* gm, const void* pos, std::uint8_t face, bool* destroyed) {
        ++gDestroyCalls;
        gGameMode.store(gm);
        static std::atomic<int> logged{0};
        if (logged.fetch_add(1) < 6) {
            int p[3] = {0, 0, 0};
            mem::safeRead(pos, p, sizeof p);
            const void* vt = nullptr;
            mem::rd(gm, 0, vt);
            diag::logf("StartDestroyBlock hook %d: gamemode=%p vtable=%p face=%u pos=(%d,%d,%d)", N, gm, reinterpret_cast<const void*>(rel(vt)),
                       static_cast<unsigned>(face), p[0], p[1], p[2]);
        }
        const bool first = !gStageGm.begun;
        if (first) gStageGm.start();
        const bool r = orig ? orig(gm, pos, face, destroyed) : false;
        if (first) gStageGm.hit();
        return r;
    }
};

// ---- probe -----------------------------------------------------------------------------------

void scanActorFor(void* actor, const void* needle, const char* what) {
    if (!actor || !needle) return;
    unsigned char buf[kPlayerScanBytes];
    if (!readChunked(actor, buf, sizeof buf)) return;
    int found = 0;
    for (std::size_t off = 0; off + 8 <= sizeof buf; off += 8) {
        std::uint64_t v = 0;
        std::memcpy(&v, buf + off, 8);
        if (v == reinterpret_cast<std::uintptr_t>(needle)) {
            plog("SCAN: player+0x%zx holds the %s pointer %p", off, what, needle);
            ++found;
        }
    }
    if (!found) plog("SCAN: the %s pointer %p is not stored directly in the first 0x%zx bytes of the player", what, needle, kPlayerScanBytes);
}

void ensureAir(void* actor) {
    (void)actor;
    if (gAirBlock.load() || !gGetBlockFn || !gIsSolid || !gUseBlocks.load() || guard::tripped("blocks")) return;
    void* bs = gBlockSource.load();
    Position feet;
    if (!bs || !game::readFeet(actor, feet) || gProbe.airTries >= 6) return;
    ++gProbe.airTries;
    armBlocks();
    const int fx = static_cast<int>(std::floor(feet.x));
    const int fy = static_cast<int>(std::floor(feet.y + 0.001));
    const int fz = static_cast<int>(std::floor(feet.z));
    const BlockPos high{fx, 4000, fz};
    const BlockPos head{fx, fy + 1, fz};
    const BlockPos under{fx, fy - 1, fz};
    const void* a = gGetBlockFn(bs, &high, 0);
    const void* h = gGetBlockFn(bs, &head, 0);
    const void* u = gGetBlockFn(bs, &under, 0);
    const bool solidUnder = gIsSolid(bs, &under);
    const std::string na = nameOf(a);
    const std::string nh = nameOf(h);
    const std::string nu = nameOf(u);
    plog("air check #%d: high=%p(%s) head=%p(%s) under=%p(%s) solidUnder=%d", gProbe.airTries, a, na.empty() ? "?" : na.c_str(), h,
         nh.empty() ? "?" : nh.c_str(), u, nu.empty() ? "?" : nu.c_str(), solidUnder ? 1 : 0);
    const bool nameSaysAir = na.find("air") != std::string::npos;
    if (a && (nameSaysAir || (a == h && na.empty()))) {
        gAirBlock.store(a);
        diag::logf("air block = %p (%s). Block reading is READY", a, na.empty() ? "unnamed, matched by head-cell check" : na.c_str());
    }
}

void periodicLine(void* actor, unsigned n) {
    Position feet;
    Position eye;
    float yaw = 0;
    const bool f = game::readFeet(actor, feet);
    const bool e = game::readEye(actor, eye);
    const bool y = game::readYaw(actor, yaw);
    void* comp = game::findComponent(actor, game::input::ComponentId, game::input::ComponentSize);
    std::uint32_t raw = 0;
    float an[2] = {0, 0};
    if (comp) {
        mem::rd(comp, game::input::RawInputState, raw);
        mem::safeRead(static_cast<char*>(comp) + game::input::RawInputState + game::input::StateAnalog, an, sizeof an);
    }
    plog("t%u actor=%p feet=%s(%.3f,%.3f,%.3f) eye=%s(%.3f,%.3f,%.3f) yaw=%s%.1f moveInput=%s raw=0x%08x analog=(%.2f,%.2f) bs=%p blocksReady=%d names=%d gm=%p",
         n, actor, f ? "ok" : "BAD", feet.x, feet.y, feet.z, e ? "ok" : "BAD", eye.x, eye.y, eye.z, y ? "ok " : "BAD ", static_cast<double>(yaw),
         comp ? "found" : "MISSING", raw, static_cast<double>(an[0]), static_cast<double>(an[1]), gBlockSource.load(), gGame.blocksReady() ? 1 : 0,
         gNamesOk.load() ? 1 : 0, gGameMode.load());
}

void moveInputDiff(void* actor) {
    void* comp = game::findComponent(actor, game::input::ComponentId, game::input::ComponentSize);
    gMoveInputFound.store(comp != nullptr);
    if (!comp) return;
    std::uint32_t state = 0;
    std::uint32_t raw = 0;
    float an[2] = {0, 0};
    std::uint16_t compFlags = 0;
    mem::rd(comp, game::input::InputState, state);
    mem::rd(comp, game::input::RawInputState, raw);
    mem::safeRead(static_cast<char*>(comp) + game::input::RawInputState + game::input::StateAnalog, an, sizeof an);
    mem::rd(comp, 0x60, compFlags);
    if (gProbe.wroteLastTick) return;
    const bool changed = state != gProbe.lastState || raw != gProbe.lastRaw || std::fabs(an[0] - gProbe.lastAx) > 0.05f ||
                         std::fabs(an[1] - gProbe.lastAy) > 0.05f;
    if (!changed) return;
    gProbe.lastState = state;
    gProbe.lastRaw = raw;
    gProbe.lastAx = an[0];
    gProbe.lastAy = an[1];
    if (gProbe.moveLogs++ >= 150) return;
    plog("MOVEINPUT change: state=0x%08x raw=0x%08x analog=(%.2f,%.2f) compFlags=0x%04x | raw bits: up=%u down=%u left=%u right=%u jump=%u sprint=%u", state, raw,
         static_cast<double>(an[0]), static_cast<double>(an[1]), static_cast<unsigned>(compFlags), (raw >> game::input::Up) & 1u,
         (raw >> game::input::Down) & 1u, (raw >> game::input::Left) & 1u, (raw >> game::input::Right) & 1u, (raw >> game::input::JumpDown) & 1u,
         (raw >> game::input::SprintDown) & 1u);
}

void inventoryProbe(void* actor, unsigned n) {
    if (n % 5 != 2) return;
    gStageInv.start();
    std::uint64_t invPtr = 0;
    mem::rd(actor, kPlayerInventoryPtr, invPtr);
    if (!mem::plausiblePtr(invPtr)) {
        if (!gProbe.invChainLogged) {
            gProbe.invChainLogged = true;
            plog("INV: player+0x%zx is not a pointer (value 0x%llx): the inventory offset is wrong for this build", kPlayerInventoryPtr,
                 static_cast<unsigned long long>(invPtr));
        }
        gStageInv.hit();
        return;
    }
    const void* inv = reinterpret_cast<const void*>(static_cast<std::uintptr_t>(invPtr));
    std::uint32_t words[32] = {};
    if (readChunked(inv, reinterpret_cast<unsigned char*>(words), sizeof words)) {
        if (gProbe.invWords.empty()) {
            gProbe.invWords.assign(words, words + 32);
            plog("INV: PlayerInventory object %p first words:", inv);
            for (int i = 0; i < 32; i += 8)
                plog("INV:  +0x%02x: %08x %08x %08x %08x %08x %08x %08x %08x", i * 4, words[i], words[i + 1], words[i + 2], words[i + 3], words[i + 4],
                     words[i + 5], words[i + 6], words[i + 7]);
        } else {
            for (int i = 0; i < 32; ++i) {
                if (words[i] != gProbe.invWords[i]) {
                    if (gProbe.invWordLogs++ < 60) plog("INV: PlayerInventory+0x%02x changed %u -> %u (a small value here may be the selected slot)", i * 4, gProbe.invWords[i], words[i]);
                    gProbe.invWords[i] = words[i];
                }
            }
        }
    }
    std::uint64_t cont = 0;
    mem::rd(inv, kInventoryContainer, cont);
    std::uint64_t begin = 0;
    std::uint64_t end = 0;
    if (mem::plausiblePtr(cont)) {
        const void* c = reinterpret_cast<const void*>(static_cast<std::uintptr_t>(cont));
        mem::rd(c, kContainerItems, begin);
        mem::rd(c, kContainerItems + 8, end);
    }
    if (!gProbe.invChainLogged) {
        gProbe.invChainLogged = true;
        plog("INV chain: player+0x%zx=%p -> +0x%zx=0x%llx -> items +0x%zx begin=0x%llx end=0x%llx count=%llu", kPlayerInventoryPtr, inv, kInventoryContainer,
             static_cast<unsigned long long>(cont), kContainerItems, static_cast<unsigned long long>(begin), static_cast<unsigned long long>(end),
             static_cast<unsigned long long>(end > begin ? (end - begin) / kItemStride : 0));
    }
    if (mem::plausiblePtr(begin) && end > begin && (end - begin) / kItemStride >= 9 && (end - begin) / kItemStride <= 64) {
        std::string line = "HOTBAR:";
        for (int slot = 0; slot < 9; ++slot) {
            unsigned char st[0x30];
            const void* at = reinterpret_cast<const void*>(static_cast<std::uintptr_t>(begin + slot * kItemStride));
            if (!readChunked(at, st, sizeof st)) {
                line += " ?";
                continue;
            }
            std::uint64_t counter = 0;
            std::memcpy(&counter, st + 0x8, 8);
            std::uint64_t item = 0;
            if (mem::plausiblePtr(counter)) mem::rd(reinterpret_cast<const void*>(static_cast<std::uintptr_t>(counter)), 0, item);
            char tmp[80];
            std::snprintf(tmp, sizeof tmp, " %d:v%u,c%u,item=0x%llx", slot + 1, static_cast<unsigned>(st[0x23]), static_cast<unsigned>(st[0x22]),
                          static_cast<unsigned long long>(item));
            line += tmp;
        }
        if (line != gProbe.lastHotbar && gProbe.hotbarLogs++ < 40) {
            gProbe.lastHotbar = line;
            plog("%s", line.c_str());
        }
    }
    gStageInv.hit();
}

void pendingScans(void* actor) {
    void* bs = gBlockSource.load();
    if (bs && bs != gProbe.scannedBs) {
        gProbe.scannedBs = bs;
        scanActorFor(actor, bs, "BlockSource");
    }
    void* gm = gGameMode.load();
    if (gm && gm != gProbe.scannedGm) {
        gProbe.scannedGm = gm;
        scanActorFor(actor, gm, "GameMode");
    }
}

int gTestLastId = INT_MIN;
int gTestLeft = 0;
bool gTestJump = false;
Position gTestStart;

void walkTest(void* actor, const config::Values& c) {
    if (gTestLastId == INT_MIN) gTestLastId = config::initialWalkTestId();
    if (c.walkTestId != gTestLastId) {
        gTestLastId = c.walkTestId;
        if (c.walkTestId != 0 && !guard::tripped("walk")) {
            gTestLeft = c.walkTestTicks;
            gTestJump = c.walkTestMode == "jump";
            game::readFeet(actor, gTestStart);
            armWalk();
            diag::logf("WALK TEST #%d start: %d ticks mode=%s from (%.2f,%.2f,%.2f). The player should walk straight ahead", c.walkTestId, c.walkTestTicks,
                       c.walkTestMode.c_str(), gTestStart.x, gTestStart.y, gTestStart.z);
        }
    }
    if (gTestLeft <= 0) return;
    const bool jump = gTestJump && (gTestLeft % 10 == 0);
    armWalk();
    if (game::applyWalk(actor, true, jump)) {
        gGame.takeWrote();
        gProbe.wroteLastTick = true;
    } else if (++gWalkFailed <= 5) {
        diag::logf("walk test write failed");
    }
    if (--gTestLeft == 0) {
        Position end;
        const bool ok = game::readFeet(actor, end);
        diag::logf("WALK TEST end: now (%.2f,%.2f,%.2f) moved %.2f blocks horizontally, %.2f vertically (readFeet %s)", end.x, end.y, end.z,
                   std::hypot(end.x - gTestStart.x, end.z - gTestStart.z), end.y - gTestStart.y, ok ? "ok" : "BAD");
    }
}

// ---- tick ------------------------------------------------------------------------------------

bool isLocalPlayer(void* self) {
    const int mode = gCameraMode.load();
    if (!gUseFallback && mode >= 1) {
        if (mode < 2) return false;
        void* lp = gLocalPlayer.load();
        if (!lp || nowMs() - gLocalPlayerMs.load() > 2000) return false;
        return self == lp;
    }
    return game::findComponent(self, game::input::ComponentId, game::input::ComponentSize) != nullptr;
}

long long gLastLocalMs = 0;

void localTick(void* actor) {
    const unsigned n = ++gLocalTicks;
    const long long nowT = nowMs();
    if (gLastLocalMs && nowT - gLastLocalMs > 1500) {
        gBlockSource.store(nullptr);
        gBsTick.store(gLocalTicks.load());
        gGameMode.store(nullptr);
        gCandN = 0;
        gProbe.scannedBs = nullptr;
        gProbe.scannedGm = nullptr;
        RouteState::instance().requestStop();
        diag::logf("player ticks resumed after %lld ms (world change or pause): block source and game mode pointers reset, route stop requested", nowT - gLastLocalMs);
    }
    gLastLocalMs = nowT;
    const config::Values cfg = config::get();
    gProbe.maxLines = cfg.probeMaxLines;
    gUseBlocks.store(cfg.useBlocks);
    gGame.begin(actor);
    if (n == 1) {
        gStageTick.start();
        gStageBlockHook.start();
    }
    if (n == 1) diag::logf("first local player tick: actor=%p (the NormalTick hook works and the local player was recognised)", actor);
    ensureAir(actor);
    if (cfg.probe) {
        if (n == 1 || n % static_cast<unsigned>(cfg.probeIntervalTicks) == 1) periodicLine(actor, n);
        moveInputDiff(actor);
        if (cfg.probeInventory && !guard::tripped("inv")) inventoryProbe(actor, n);
        pendingScans(actor);
    } else {
        gMoveInputFound.store(game::findComponent(actor, game::input::ComponentId, game::input::ComponentSize) != nullptr);
    }
    gProbe.wroteLastTick = false;
    walkTest(actor, cfg);
    if (cfg.routeTick) {
        tickRoute(gGame);
        if (gGame.takeWrote()) gProbe.wroteLastTick = true;
    }
}

void afterLocalTick() {
    finalizeBlockSource();
    gStageTick.hit();
    gStageBlockHook.hit();
    if (gWalkTick) gStageWalk.hit();
    else gStageWalk.finish();
    if (gBlocksTick) gStageBlocks.hit();
    else gStageBlocks.finish();
    gWalkPrev = gWalkTick;
    gBlocksPrev = gBlocksTick;
    gWalkTick = false;
    gBlocksTick = false;
}

void tickDetour(void* self, void* a1, void* a2, void* a3, void* a4, void* a5, void* a6, void* a7) {
    if (!gTickOrig) return;
    if (!gEnabled.load() || tInLocalTick) {
        gTickOrig(self, a1, a2, a3, a4, a5, a6, a7);
        return;
    }
    const unsigned calls = ++gTickCalls;
    if (calls == 1) {
        gFirstTickMs.store(nowMs());
        diag::logf("NormalTick hook: first call this=%p camera-player=%p cameraMode=%d", self, gLocalPlayer.load(), gCameraMode.load());
    }
    if (!gUseFallback && gCameraMode.load() >= 1 && calls > 400 && gLocalTicks.load() == 0 && nowMs() - gFirstTickMs.load() > 8000) {
        gUseFallback = true;
        diag::logf("NormalTick ran %u times but never matched the camera's local player %p (cameraMode %d). Switching to the MoveInput-component check", calls,
                   gLocalPlayer.load(), gCameraMode.load());
    }
    const bool local = self && isLocalPlayer(self);
    if (local) {
        tInLocalTick = true;
        localTick(self);
    }
    gTickOrig(self, a1, a2, a3, a4, a5, a6, a7);
    if (local) {
        afterLocalTick();
        tInLocalTick = false;
    }
}

} // namespace

// ---- public ----------------------------------------------------------------------------------

void setGameEnabled(bool on) {
    gEnabled.store(on);
}

void setLocalPlayerPointer(void* player) {
    gLocalPlayer.store(player);
    gLocalPlayerMs.store(nowMs());
}

void markCameraProvidesPlayer(bool on) {
    gCameraMode.store(on ? 2 : 1);
}

void markCameraHooked() {
    int expected = 0;
    gCameraMode.compare_exchange_strong(expected, 1);
}

void gameStatus() {
    static unsigned lastCalls = ~0u;
    static unsigned lastLocal = ~0u;
    static unsigned lastWalk = ~0u;
    const unsigned calls = gTickCalls.load();
    const unsigned local = gLocalTicks.load();
    const unsigned walk = gWalkApplied.load();
    if (calls == lastCalls && local == lastLocal && walk == lastWalk) return;
    lastCalls = calls;
    lastLocal = local;
    lastWalk = walk;
    diag::logf("status: NormalTick calls=%u local=%u fallback=%d bs=%p air=%p blocksReady=%d names=%d moveInput=%d gm=%p destroyCalls=%u walkOk=%u walkFail=%u blockCalls=%u",
               calls, local, gUseFallback ? 1 : 0, gBlockSource.load(), gAirBlock.load(), gGame.blocksReady() ? 1 : 0, gNamesOk.load() ? 1 : 0,
               gMoveInputFound.load() ? 1 : 0, gGameMode.load(), gDestroyCalls.load(), walk, gWalkFailed.load(), gBlockCalls.load());
}

GameHookState installGameHooks() {
    std::lock_guard<std::mutex> lock(gInstallMutex);
    if (gTickHooked.load()) return GameHookState::Ready;
    if (gDisabled) return GameHookState::Disabled;
    const config::Values cfg = config::get();
    if (guard::tripped("tickhook")) {
        gDisabled = true;
        diag::logf("game hooks are OFF because of the crash guard (see the earlier 'crash guard' line)");
        return GameHookState::Disabled;
    }
    void* handle = dlopen(kLibrary, RTLD_NOW | RTLD_NOLOAD);
    if (!handle) return GameHookState::Retry;
    dlclose(handle);
    if (++gResolveAttempts > 6) {
        gDisabled = true;
        diag::logf("game hooks: signatures not found after 6 tries, giving up");
        return GameHookState::Disabled;
    }

    gLibBase = 0;
    gCodeLow = gCodeHigh = 0;
    dl_iterate_phdr(collectModule, nullptr);
    const std::vector<std::string> patterns{std::string(sig::NormalTick), std::string(sig::GetBlock), std::string(sig::IsSolidBlockingBlock),
                                            std::string(sig::GameModeStartDestroyBlock), std::string(sig::SurvivalModeStartDestroyBlock)};
    const auto resolved = pl::memory::resolveSignatures(patterns, kLibrary);
    const auto find = [&](std::string_view pattern) -> std::uintptr_t {
        const auto it = resolved.find(std::string(pattern));
        return it != resolved.end() ? it->second : 0;
    };
    const std::uintptr_t tick = find(sig::NormalTick);
    const std::uintptr_t getBlock = find(sig::GetBlock);
    const std::uintptr_t isSolid = find(sig::IsSolidBlockingBlock);
    const std::uintptr_t startA = find(sig::GameModeStartDestroyBlock);
    const std::uintptr_t startB = find(sig::SurvivalModeStartDestroyBlock);
    diag::logf("game signatures (try %d, lib base %#zx): NormalTick=%#zx (expect %#zx) GetBlock=%#zx (expect %#zx) IsSolid=%#zx (expect %#zx) "
               "StartDestroy=%#zx (expect %#zx) SurvivalStartDestroy=%#zx (expect %#zx)",
               gResolveAttempts, gLibBase, rel(reinterpret_cast<void*>(tick)), sig::NormalTickExpected, rel(reinterpret_cast<void*>(getBlock)),
               sig::GetBlockExpected, rel(reinterpret_cast<void*>(isSolid)), sig::IsSolidBlockingBlockExpected, rel(reinterpret_cast<void*>(startA)),
               sig::GameModeStartDestroyBlockExpected, rel(reinterpret_cast<void*>(startB)), sig::SurvivalModeStartDestroyBlockExpected);
    diag::logf("memory access: process_vm_readv %s", mem::syscallWorks() ? "works (safe reads)" : "BLOCKED (reads can crash the game)");
    if (!tick) return GameHookState::Retry;

    gIsSolid = reinterpret_cast<IsSolidFn>(isSolid);
    gGetBlockFn = reinterpret_cast<GetBlockFn>(getBlock);
    gUseBlocks.store(cfg.useBlocks);

    if (cfg.hookBlocks && getBlock && isSolid && !guard::tripped("blockhook")) {
        guard::begin("blockhook");
        const int r = pl::memory::hook(reinterpret_cast<void*>(getBlock), reinterpret_cast<void*>(getBlockDetour), reinterpret_cast<void**>(&gGetBlockOrig));
        diag::logf("GetBlock hook result %d (0 = ok)", r);
        guard::ok("blockhook");
        if (r == 0 && gGetBlockOrig) gGetBlockFn = gGetBlockOrig;
    } else {
        diag::logf("GetBlock hook skipped (hook_blocks=%d found=%d tripped=%d): block reading will be unavailable", cfg.hookBlocks ? 1 : 0, getBlock ? 1 : 0,
                   guard::tripped("blockhook") ? 1 : 0);
    }
    if (cfg.hookGameMode && !guard::tripped("gmhook")) {
        if (startA) {
            const int r = pl::memory::hook(reinterpret_cast<void*>(startA), reinterpret_cast<void*>(&StartDestroyHook<0>::detour),
                                           reinterpret_cast<void**>(&StartDestroyHook<0>::orig));
            diag::logf("GameMode StartDestroyBlock hook result %d", r);
        }
        if (startB) {
            const int r = pl::memory::hook(reinterpret_cast<void*>(startB), reinterpret_cast<void*>(&StartDestroyHook<1>::detour),
                                           reinterpret_cast<void**>(&StartDestroyHook<1>::orig));
            diag::logf("SurvivalMode StartDestroyBlock hook result %d", r);
        }
    }

    guard::begin("tickhook");
    const int r = pl::memory::hook(reinterpret_cast<void*>(tick), reinterpret_cast<void*>(tickDetour), reinterpret_cast<void**>(&gTickOrig));
    diag::logf("NormalTick hook result %d (0 = ok)", r);
    guard::ok("tickhook");
    if (r != 0 || !gTickOrig) {
        gDisabled = true;
        return GameHookState::Disabled;
    }
    setRouteAssist(&gAssist);
    gTickHooked.store(true);
    diag::logf("game hooks installed. Enter a world and the first-tick line should follow");
    return GameHookState::Ready;
}

} // namespace routewalker
