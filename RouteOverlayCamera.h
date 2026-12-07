#pragma once
#include "RouteOverlayMath.h"

namespace routewalker {

void installOverlayCameraHook();
bool overlayCameraReady();
bool overlayCameraFailed();
bool overlayCameraActive();
bool overlayCamera(overlay::Camera& out);

} // namespace routewalker
