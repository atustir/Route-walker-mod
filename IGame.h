#pragma once
#include "RouteState.h"

namespace routewalker {

enum class BlockKind { Air, Solid, Lava, Water, Other };

// Game-thread only. Positions are the player's FEET in world coordinates.
// Other = non-liquid block the engine treats as passable (plants, snow layer, unknown shapes).
class IGame {
public:
    virtual ~IGame() = default;
    virtual bool inWorld() = 0;
    virtual Position playerFeet() = 0;
    virtual bool onGround() = 0;
    virtual BlockKind blockAt(int x, int y, int z) = 0;
    // Request forward movement toward (x,z) for THIS tick (turn to face it too). Must lapse if not repeated next tick.
    virtual void walkToward(double x, double z) = 0;
    virtual void stopWalking() = 0;
    virtual void jump() = 0;
    // Slots are 1-9. hotbarBlockId returns -1 for an empty slot.
    virtual void selectHotbar(int slot) = 0;
    virtual int hotbarBlockId(int slot) = 0;
    virtual bool placeBlockAt(int x, int y, int z) = 0;
    virtual bool breakBlockAt(int x, int y, int z) = 0;
    // feature: "walk", "mine" or "place". Non-null = not available, the text is shown to the user.
    virtual const char* unsupported(const char* feature) {
        (void)feature;
        return nullptr;
    }
};

} // namespace routewalker
