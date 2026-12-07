#pragma once

namespace routewalker {

enum class GameHookState { Retry, Ready, Disabled };

GameHookState installGameHooks();
void setGameEnabled(bool on);
void setLocalPlayerPointer(void* player);
void markCameraProvidesPlayer(bool on);
void markCameraHooked();
void gameStatus();

} // namespace routewalker
