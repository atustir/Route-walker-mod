#include "RouteDriver.h"

#include <atomic>

#include "RouteState.h"

namespace routewalker {
namespace {

RouteEngine gEngine;
std::atomic<IRouteAssist*> gAssist{nullptr};

} // namespace

void setRouteAssist(IRouteAssist* assist) {
    gAssist.store(assist);
}

void driverTick(IGame& game, IReporter& reporter) {
    RouteState& state = RouteState::instance();
    const bool stop = state.takeStopRequest();
    const bool start = state.takeStartRequest();
    if (gEngine.phase() == Phase::Idle && !start && !stop) return;
    if (gEngine.phase() == Phase::Paused && !start && !stop) return;
    gEngine.tick(game, gAssist.load(), reporter, state.snapshot(), start, stop);
}

} // namespace routewalker
