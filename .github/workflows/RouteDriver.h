#pragma once
#include "IGame.h"
#include "RouteEngine.h"

namespace routewalker {

void setRouteAssist(IRouteAssist* assist);

// Call once per game tick on the game thread. Idle with no pending request touches nothing.
void driverTick(IGame& game, IReporter& reporter);

// Same, reporting to RouteWalkerUi (defined in RouteUiReporter.cpp).
void tickRoute(IGame& game);

} // namespace routewalker
