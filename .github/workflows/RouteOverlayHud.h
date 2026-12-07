#pragma once
#include <string>

#include "RouteOverlayMath.h"

namespace routewalker {

void setOverlayCameraProvider(overlay::CameraProvider provider);
bool enableOverlay(const std::string& modId);
void disableOverlay();
void tickOverlay();

}  // namespace routewalker
