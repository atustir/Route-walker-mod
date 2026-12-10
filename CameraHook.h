#pragma once
#include <atomic>
#include <cstdint>
#include <mutex>
#include <string>
#include <string_view>
#include <vector>

#include "RwDiag.h"

#ifndef RW_NO_PL
#include <dlfcn.h>

#include <pl/memory/Hook.hpp>
#include <pl/memory/Signature.hpp>
#endif

namespace routewalker::camhook {

using SteerFn = void (*)(void*);
using InputTickFn = void (*)(void*, void*, void*, void*, void*, void*, void*, void*);

inline constexpr std::string_view kSignature =
    "FD 7B BA A9 FC 6F 01 A9 FA 67 02 A9 F8 5F 03 A9 F6 57 04 A9 F4 4F 05 A9 FD 03 00 91 FF 03 0C D1 59 D0 3B D5 "
    "F3 03 00 AA 28 17 40 F9 A8 03 1F F8 08 C0 52 39 ?? ?? ?? ?? 00 E4 00 6F 28 00 40 F9";
inline constexpr std::uintptr_t kExpected = 0x9c50cd4;

inline std::atomic<SteerFn> gFn{nullptr};
inline std::atomic<void*> gCtx{nullptr};
inline std::atomic<int> gState{0};
inline std::atomic<unsigned> gFrames{0};
inline InputTickFn gOrig = nullptr;
inline int gAttempts = 0;
inline std::mutex gMutex;
inline guard::Stage gStage{"inputhook", 30};

inline bool installed() { return gState.load() == 2; }

#ifndef RW_NO_PL

inline void detour(void* a0, void* a1, void* a2, void* a3, void* a4, void* a5, void* a6, void* a7) {
  const InputTickFn orig = gOrig;
  if (!orig) return;
  orig(a0, a1, a2, a3, a4, a5, a6, a7);
  if (gFrames.fetch_add(1) == 0) diag::logf("camera hook: first game input frame seen");
  if (const SteerFn fn = gFn.load()) fn(gCtx.load());
  gStage.hit();
}

inline void ensure(SteerFn fn, void* ctx) {
  gCtx.store(ctx);
  gFn.store(fn);
  const int s = gState.load();
  if (s == 2 || s == 3) return;
  std::unique_lock<std::mutex> lock(gMutex, std::try_to_lock);
  if (!lock.owns_lock() || gState.load() != 0) return;
  if (guard::tripped("inputhook")) {
    gState.store(3);
    diag::logf("camera hook: OFF because of the crash guard 'inputhook' (set probe_retry=1 in RouteWalker_config.txt to retry)");
    return;
  }
  if (++gAttempts > 2) {
    gState.store(3);
    diag::logf("camera hook: signature not found, camera steering unavailable (movement uses the analog fallback)");
    return;
  }
  const std::vector<std::string> patterns{std::string(kSignature)};
  const auto resolved = pl::memory::resolveSignatures(patterns, "libminecraftpe.so");
  const auto it = resolved.find(patterns[0]);
  const std::uintptr_t addr = it != resolved.end() ? it->second : 0;
  Dl_info info{};
  const std::uintptr_t base =
      (addr && dladdr(reinterpret_cast<void*>(addr), &info) && info.dli_fbase) ? reinterpret_cast<std::uintptr_t>(info.dli_fbase) : 0;
  diag::logf("camera hook: InputUpdateTick=%#zx (expect %#zx) attempt %d", base ? addr - base : addr, kExpected, gAttempts);
  if (!addr) return;
  gStage.start();
  const int r = pl::memory::hook(reinterpret_cast<void*>(addr), reinterpret_cast<void*>(&detour), reinterpret_cast<void**>(&gOrig));
  diag::logf("camera hook: hook result %d (0 = ok)", r);
  if (r != 0 || !gOrig) {
    gOrig = nullptr;
    gStage.finish();
    gState.store(3);
    return;
  }
  gState.store(2);
}

#else

inline void ensure(SteerFn, void*) {}

#endif

}  // namespace routewalker::camhook
