#include "RouteWalkerMod.h"

#include <chrono>

#include "RouteGame.h"
#include "RouteOverlayCamera.h"
#include "RouteOverlayHud.h"
#include "RouteWalkerUi.h"
#include "RwConfig.h"
#include "RwDiag.h"
#include "WindUI.h"

extern "C" {
bool WindUIBE_Load(JavaVM* vm, const void* reserved);
bool WindUIBE_Enable();
bool WindUIBE_Disable();
bool WindUIBE_Unload();
void WindUI_InstallDemo() {}
}

namespace routewalker {

namespace {

constexpr const char* kVersion = "1.1.2";

bool gWindUiLoaded = false;

void sleepSliced(std::atomic<bool>& stop, int ms) {
  for (int waited = 0; waited < ms && !stop; waited += 100) std::this_thread::sleep_for(std::chrono::milliseconds(100));
}

}  // namespace

RouteWalkerMod& RouteWalkerMod::instance() {
  static RouteWalkerMod mod;
  return mod;
}

RouteWalkerMod::RouteWalkerMod() : self_(*ll::mod::NativeMod::current()) {}

bool RouteWalkerMod::load() {
  gWindUiLoaded = WindUIBE_Load(self_.getJavaVM(), nullptr);
  return true;
}

bool RouteWalkerMod::enable() {
  stopWorker();
  stop_ = false;
  diag::init(self_.getDataDir(), kVersion);
  diag::logf("enable");
  if (gWindUiLoaded) {
    diag::logf("WindUI overlay enable %s", WindUIBE_Enable() ? "ok" : "FAILED");
  } else {
    diag::logf("WindUI bridge did not load (launcher overlay classes not found from the mod thread)");
  }
  config::ensureDefaultFile();
  config::reload();
  static bool scanned = false;
  if (!scanned) {
    scanned = true;
    guard::scan(config::get().probeRetry);
  }
  setOverlayCameraProvider(&overlayCamera);
  setGameEnabled(true);
  worker_ = std::thread([this] { bindLoop(); });
  cameraWorker_ = std::thread([this] { cameraLoop(); });
  configWorker_ = std::thread([this] { configLoop(); });
  return true;
}

void RouteWalkerMod::bindLoop() {
  if (!gWindUiLoaded) return;
  bool warned = false;
  for (int attempt = 0; attempt < 480 && !stop_; ++attempt) {
    if (WindUI_IsReady()) {
      diag::logf("WindUI overlay ready after %d ms", attempt * 500);
      RouteWalkerUi::instance().build();
      diag::logf("UI built");
      return;
    }
    if (!warned && attempt == 40) {
      warned = true;
      diag::logf("WindUI overlay still not ready after 20 s");
    }
    sleepSliced(stop_, 500);
  }
  if (!stop_) diag::logf("WindUI overlay never became ready in 4 minutes");
}

void RouteWalkerMod::cameraLoop() {
  bool cameraDone = false;
  bool gameDone = false;
  for (int attempt = 0; attempt < 240 && !stop_ && !(cameraDone && gameDone); ++attempt) {
    if (!cameraDone) {
      installOverlayCameraHook();
      if (overlayCameraReady()) {
        diag::logf("overlay camera hook installed");
        cameraDone = true;
      } else if (overlayCameraFailed()) {
        cameraDone = true;
      }
    }
    if (!gameDone) {
      const GameHookState state = installGameHooks();
      if (state != GameHookState::Retry) gameDone = true;
    }
    sleepSliced(stop_, 500);
  }
  if (!stop_ && !(cameraDone && gameDone)) diag::logf("hook setup did not finish in 2 minutes (camera=%d game=%d)", cameraDone ? 1 : 0, gameDone ? 1 : 0);
  bool registered = false;
  bool offLogged = false;
  while (!stop_) {
    const bool want = config::get().overlay && !guard::tripped("overlay");
    if (want && !registered && overlayCameraActive()) {
      diag::logf("registering the overlay module (if the game closes right after this line, the crash guard switches the overlay off for the next start)");
      registered = enableOverlay(self_.getId());
      if (registered) diag::logf("overlay module registered");
      else diag::logf("overlay module registration FAILED");
    } else if (!want && registered) {
      disableOverlay();
      registered = false;
      diag::logf("overlay module removed");
    } else if (!want && !offLogged) {
      offLogged = true;
      diag::logf("overlay is off (config overlay=0 or crash guard)");
    }
    sleepSliced(stop_, 500);
  }
}

void RouteWalkerMod::configLoop() {
  int ticks = 0;
  while (!stop_) {
    sleepSliced(stop_, 3000);
    if (stop_) break;
    config::reload();
    if (++ticks % 2 == 0) gameStatus();
  }
}

void RouteWalkerMod::stopWorker() {
  stop_ = true;
  if (worker_.joinable()) worker_.join();
  if (cameraWorker_.joinable()) cameraWorker_.join();
  if (configWorker_.joinable()) configWorker_.join();
}

bool RouteWalkerMod::disable() {
  stopWorker();
  setGameEnabled(false);
  disableOverlay();
  if (gWindUiLoaded) WindUIBE_Disable();
  diag::logf("disable");
  return true;
}

bool RouteWalkerMod::unload() {
  stopWorker();
  if (gWindUiLoaded) WindUIBE_Unload();
  return true;
}

}  // namespace routewalker
