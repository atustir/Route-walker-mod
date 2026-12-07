#include "RouteOverlayCamera.h"

#include <dlfcn.h>
#include <link.h>

#include <pl/memory/Hook.hpp>
#include <pl/memory/Signature.hpp>

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <mutex>
#include <string>
#include <string_view>
#include <vector>

#include "RouteGame.h"
#include "RouteOverlayHud.h"
#include "RwConfig.h"
#include "RwDiag.h"
#include "RwSafe.h"

namespace routewalker {
namespace {

constexpr const char* kLibrary = "libminecraftpe.so";

namespace sig {
constexpr std::string_view SetupCamera =
    "FF 03 04 D1 EE 3B 00 FD ED 33 08 6D EB 2B 09 6D E9 23 0A 6D FD 7B 0B A9 FA 67 0C A9 F8 5F 0D A9 "
    "F6 57 0E A9 F4 4F 0F A9 FD C3 02 91 59 D0 3B D5 F3 03 00 AA E0 03 01 AA 28 17 40 F9 F7 03 01 AA";
constexpr std::string_view MatrixTop = "0A ?? 42 A9 E8 03 00 AA 0B 04 40 F9 29 01 0A 8B";
} // namespace sig

namespace off {
constexpr std::size_t PointABase = 0x61c;
constexpr std::size_t OwnerBase = 0x1100;
constexpr std::size_t ClientInstanceGetLocalPlayer = 0x130;
} // namespace off

using SetupCameraFn = void (*)(void*, void*, float);
using MatrixTopFn = float* (*)(void*);
using GetLocalPlayerFn = void* (*)(void*);

SetupCameraFn gOriginal = nullptr;
MatrixTopFn gMatrixTop = nullptr;
std::size_t gPointAOffset = 0;
std::size_t gOwnerOffset = 0;
std::atomic_bool gInstalled{false};
std::atomic_bool gFailed{false};
int gAttempts = 0;

std::uintptr_t gCodeLow = 0;
std::uintptr_t gCodeHigh = 0;

std::mutex gMutex;
double gX = 0, gY = 0, gZ = 0, gYawDeg = 0, gPitchDeg = 0;
bool gValid = false;
std::chrono::steady_clock::time_point gLastUpdate{};
constexpr auto kStaleAfter = std::chrono::milliseconds(1500);

template <typename T>
T* field(void* base, std::size_t byteOffset) {
    return reinterpret_cast<T*>(static_cast<char*>(base) + byteOffset);
}

int collectCode(struct dl_phdr_info* info, size_t, void*) {
    if (!info->dlpi_name || !std::strstr(info->dlpi_name, kLibrary)) return 0;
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

bool inGameCode(const void* p) {
    const auto v = reinterpret_cast<std::uintptr_t>(p);
    return gCodeLow && v >= gCodeLow && v < gCodeHigh;
}

bool detectLayout(std::uintptr_t setupCamera) {
    const auto* code = reinterpret_cast<const std::uint32_t*>(setupCamera);
    constexpr std::size_t kWords = 0x700 / 4;
    std::size_t ownerOffset = 0;
    for (std::size_t i = 0; i < kWords; ++i) {
        const std::uint32_t w = code[i];
        if (!ownerOffset && (w & 0xFFC003E0u) == (0xF9400000u | (19u << 5))) {
            const std::size_t imm = ((w >> 10) & 0xFFFu) * 8u;
            if (imm == off::OwnerBase || imm == off::OwnerBase - 8) ownerOffset = imm;
        }
    }
    if (!ownerOffset) return false;
    gOwnerOffset = ownerOffset;
    gPointAOffset = off::PointABase + (ownerOffset - off::OwnerBase);
    return true;
}

void* resolveLocalPlayer(void* camera) {
    void* owner = nullptr;
    void** vtable = nullptr;
    void* fn = nullptr;
    if (!mem::safeRead(field<void*>(camera, gOwnerOffset), &owner, sizeof owner) || !owner) return nullptr;
    if (!mem::safeRead(owner, &vtable, sizeof vtable) || !vtable) return nullptr;
    if (!mem::safeRead(field<void*>(vtable, off::ClientInstanceGetLocalPlayer), &fn, sizeof fn) || !inGameCode(fn)) return nullptr;
    return reinterpret_cast<GetLocalPlayerFn>(fn)(owner);
}

std::atomic<unsigned> gCalls{0};
std::atomic<unsigned> gPlayerFails{0};
bool gPlayerLogged = false;

void setupCameraDetour(void* camera, void* context, float extra) {
    if (gOriginal) gOriginal(camera, context, extra);
    if (!camera || !context || !gMatrixTop || !gPointAOffset) return;

    const unsigned n = ++gCalls;
    if (n == 1) diag::logf("setupCamera hook: first call camera=%p", camera);

    float* m = gMatrixTop(context);
    if (!m) return;
    float pos[3];
    if (!mem::safeRead(field<float>(camera, gPointAOffset), pos, sizeof(pos))) return;
    if (!std::isfinite(pos[0]) || !std::isfinite(pos[1]) || !std::isfinite(pos[2])) return;

    if (n % 8 == 1) {
        void* player = resolveLocalPlayer(camera);
        if (player) {
            setLocalPlayerPointer(player);
            markCameraProvidesPlayer(true);
            if (!gPlayerLogged) {
                gPlayerLogged = true;
                diag::logf("local player from ClientInstance vtable+0x130: %p (camera pos %.2f %.2f %.2f)", player, static_cast<double>(pos[0]),
                           static_cast<double>(pos[1]), static_cast<double>(pos[2]));
            }
        } else if (++gPlayerFails == 3 || gPlayerFails == 200) {
            diag::logf("local player could not be resolved from the camera (%u failures). The MoveInput fallback will be used", gPlayerFails.load());
        }
    }

    constexpr double kRadToDeg = 180.0 / 3.14159265358979323846;
    const double fx = -static_cast<double>(m[2]);
    const double fy = -static_cast<double>(m[6]);
    const double fz = -static_cast<double>(m[10]);
    const double pitch = std::asin(std::clamp(-fy, -1.0, 1.0));
    const double yaw = std::atan2(-fx, fz);

    {
        std::lock_guard<std::mutex> lock(gMutex);
        gX = pos[0];
        gY = pos[1];
        gZ = pos[2];
        gYawDeg = yaw * kRadToDeg;
        gPitchDeg = pitch * kRadToDeg;
        gValid = true;
        gLastUpdate = std::chrono::steady_clock::now();
    }
    tickOverlay();
}

} // namespace

bool overlayCameraReady() { return gInstalled.load(); }
bool overlayCameraFailed() { return gFailed.load(); }
bool overlayCameraActive() { return gCalls.load() > 0; }

bool overlayCamera(overlay::Camera& out) {
    std::lock_guard<std::mutex> lock(gMutex);
    if (!gValid || std::chrono::steady_clock::now() - gLastUpdate > kStaleAfter) return false;
    out.x = gX;
    out.y = gY;
    out.z = gZ;
    out.yawDeg = gYawDeg;
    out.pitchDeg = gPitchDeg;
    const config::Hot& hot = config::hot();
    out.fovYDeg = static_cast<double>(hot.fov.load());
    out.width = hot.width.load();
    out.height = hot.height.load();
    return true;
}

void installOverlayCameraHook() {
    if (gInstalled.load() || gFailed.load()) return;
    void* handle = dlopen(kLibrary, RTLD_NOW | RTLD_NOLOAD);
    if (!handle) return;
    dlclose(handle);

    ++gAttempts;
    gCodeLow = gCodeHigh = 0;
    dl_iterate_phdr(collectCode, nullptr);

    const std::vector<std::string> patterns{std::string(sig::SetupCamera), std::string(sig::MatrixTop)};
    const auto resolved = pl::memory::resolveSignatures(patterns, kLibrary);
    const auto find = [&](std::string_view pattern) -> std::uintptr_t {
        const auto it = resolved.find(std::string(pattern));
        return it != resolved.end() ? it->second : 0;
    };
    const std::uintptr_t setupCamera = find(sig::SetupCamera);
    const std::uintptr_t matrixTop = find(sig::MatrixTop);
    const bool layout = setupCamera && matrixTop && detectLayout(setupCamera);
    diag::logf("camera hook try %d: setupCamera=%#zx matrixTop=%#zx layout=%d ownerOffset=%#zx pointAOffset=%#zx", gAttempts, setupCamera, matrixTop,
               layout ? 1 : 0, gOwnerOffset, gPointAOffset);
    if (!layout) {
        if (gAttempts >= 8) {
            gFailed.store(true);
            diag::logf("camera hook: giving up, the setupCamera signature or layout does not match this game build. The overlay is disabled");
        }
        return;
    }

    gMatrixTop = reinterpret_cast<MatrixTopFn>(matrixTop);
    const int r = pl::memory::hook(reinterpret_cast<void*>(setupCamera), reinterpret_cast<void*>(setupCameraDetour), reinterpret_cast<void**>(&gOriginal));
    diag::logf("camera hook result %d (0 = ok)", r);
    if (r != 0) {
        gFailed.store(true);
        return;
    }
    gInstalled.store(true);
    markCameraHooked();
}

} // namespace routewalker
