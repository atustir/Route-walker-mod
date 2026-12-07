#include "RouteOverlayHud.h"

#include <atomic>
#include <mutex>
#include <vector>

#include <pl/ModMenu.hpp>

#include "RouteState.h"
#include "RwConfig.h"
#include "RwDiag.h"

namespace routewalker {

namespace {

constexpr const char* kModuleId = "route_walker_overlay";

std::mutex gMutex;
std::atomic<overlay::CameraProvider> gProvider{nullptr};
bool gEnabled = false;
bool gHadContent = false;
int gContentLogs = 0;
bool gNoCameraLogged = false;
guard::Stage gGuard{"overlay", 120};

pl::modmenu::DrawCommand toCommand(const overlay::Prim& p) {
    const bool absolute = config::hot().lineAbs.load();
    pl::modmenu::DrawCommand c;
    c.type = pl::modmenu::DrawCommandType::Line;
    c.x = p.x1;
    c.y = p.y1;
    c.w = absolute ? p.x2 : p.x2 - p.x1;
    c.h = absolute ? p.y2 : p.y2 - p.y1;
    c.x3 = p.x2;
    c.y3 = p.y2;
    c.color = p.color;
    c.size = p.thickness;
    return c;
}

void submit(const std::vector<overlay::Prim>& prims) {
    std::vector<pl::modmenu::DrawCommand> cmds;
    cmds.reserve(prims.size());
    for (const auto& p : prims) cmds.push_back(toCommand(p));
    pl::modmenu::submitDrawCommands(kModuleId, cmds);
}

} // namespace

void setOverlayCameraProvider(overlay::CameraProvider provider) {
    gProvider.store(provider);
}

bool enableOverlay(const std::string& modId) {
    std::lock_guard<std::mutex> lock(gMutex);
    if (gEnabled) return true;
    gGuard.rearm();
    gGuard.start();
    const bool ok = pl::modmenu::ModuleBuilder(kModuleId, "Route Walker overlay")
                        .modId(modId)
                        .description("Route line, or numbered outlines on the position blocks.")
                        .defaultEnabled(true)
                        .hideInHudEditor()
                        .registerModule();
    if (ok) pl::modmenu::setModuleEnabled(kModuleId, true);
    else gGuard.finish();
    gEnabled = ok;
    gHadContent = false;
    return ok;
}

void disableOverlay() {
    std::lock_guard<std::mutex> lock(gMutex);
    if (!gEnabled) return;
    pl::modmenu::submitDrawCommands(kModuleId, {});
    pl::modmenu::unregisterModule(kModuleId);
    gGuard.finish();
    gEnabled = false;
    gHadContent = false;
}

void tickOverlay() {
    std::lock_guard<std::mutex> lock(gMutex);
    if (!gEnabled) return;
    gGuard.hit();
    overlay::Camera cam;
    overlay::CameraProvider provider = gProvider.load();
    if (!provider || !provider(cam)) {
        if (!gNoCameraLogged) {
            gNoCameraLogged = true;
            diag::logf("overlay: no camera data yet");
        }
        if (gHadContent) submit({});
        gHadContent = false;
        return;
    }
    const Snapshot snap = RouteState::instance().snapshot();
    const std::vector<overlay::Prim> prims = overlay::build(cam, snap.positions, snap.settings.showLine);
    if (prims.empty() && !gHadContent) return;
    submit(prims);
    if (!prims.empty() && !gHadContent && gContentLogs++ < 6) {
        diag::logf("overlay: drawing %zu primitives (%zu positions, fov=%.1f size=%.0fx%.0f lineAbs=%d). If lines are off-screen, edit fov/width/height/line_end_absolute in the config file",
                   prims.size(), snap.positions.size(), cam.fovYDeg, static_cast<double>(cam.width), static_cast<double>(cam.height),
                   config::hot().lineAbs.load() ? 1 : 0);
    }
    gHadContent = !prims.empty();
}

} // namespace routewalker
