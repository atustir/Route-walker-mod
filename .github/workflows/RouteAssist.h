#pragma once
#include <vector>

#include "RouteEngine.h"

namespace routewalker {

struct AssistConfig {
    double lookAhead = 0.8;
    double bridgeAhead = 1.0;
    int switchSettleTicks = 1;
    int placeWaitTicks = 8;
    int placeAttempts = 5;
    int breakFailTicks = 20;
    int breakTimeoutTicks = 1200;
};

class RouteAssist : public IRouteAssist {
public:
    explicit RouteAssist(AssistConfig cfg = {});
    AssistResult update(IGame& game, const StepContext& ctx) override;
    void reset() override;

private:
    struct Cell {
        int x = 0, y = 0, z = 0;
        bool operator==(const Cell& o) const { return x == o.x && y == o.y && z == o.z; }
    };

    bool mine(IGame& g, const StepContext& c, const Settings& s, int fy, AssistResult& out);
    bool nextMineCell(IGame& g, const StepContext& c, const Settings& s, int fy, Cell& out) const;
    bool bridge(IGame& g, const StepContext& c, const Settings& s, int fy, AssistResult& out);
    bool findHole(IGame& g, const StepContext& c, int fy, Cell& out) const;
    bool pickPlaceCell(IGame& g, const StepContext& c, int fy, const Cell& hole, Cell& out) const;
    bool pickBridgeSlot(IGame& g, const Settings& s, int& slot, AssistResult& out);
    int findSlot(IGame& g, int id, int preferred) const;
    bool ensureSlot(IGame& g, int slot);
    void clearMine();
    void clearBridge();

    AssistConfig cfg_;
    int selected_ = 0;
    int settle_ = 0;
    int bridgeId_ = -1;
    bool awaitingRefill_ = false;
    bool haveMine_ = false;
    Cell mineCell_;
    int mineTicks_ = 0;
    int mineFails_ = 0;
    bool havePlace_ = false;
    Cell placeCell_;
    int placeWait_ = 0;
    int placeTries_ = 0;
};

} // namespace routewalker
