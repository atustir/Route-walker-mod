#pragma once
#include <string>

#include "IGame.h"
#include "RouteState.h"

namespace routewalker {

class IReporter {
public:
    virtual ~IReporter() = default;
    virtual void stopped(const std::string& reason, const std::string& note) = 0;
    virtual void clearStopped() = 0;
    virtual void progress(int done, int total) = 0;
    virtual void finished(int total) = 0;
};

// Mining, bridging, hotbar switching. Called once per tick, before the engine moves.
// Clear: nothing to do, engine may walk. Working: assist is busy (mining/placing), engine holds still.
// Pause: engine pauses the route and shows reason + note (e.g. "no bridge blocks left").
enum class AssistStatus { Clear, Working, Pause };

struct AssistResult {
    AssistStatus status = AssistStatus::Clear;
    std::string reason;
    std::string note;
};

struct StepContext {
    Position pos;
    double dirX = 0;
    double dirZ = 0;
    double distance = 0;
    int targetIndex = 0;
    const Settings* settings = nullptr;
};

class IRouteAssist {
public:
    virtual ~IRouteAssist() = default;
    virtual AssistResult update(IGame& game, const StepContext& ctx) = 0;
    // Called when the route ends or is stopped (not when merely paused).
    virtual void reset() {}
};

struct EngineConfig {
    double arriveXZ = 0.5;
    double arriveY = 2.0;
    double lookAhead = 0.8;
    int stuckTicks = 40;
    int jumpCooldownTicks = 12;
};

enum class Phase { Idle, ToFirst, Walking, Paused };

class RouteEngine {
public:
    explicit RouteEngine(EngineConfig cfg = {});

    // Idle and Paused never touch the game. Paused resumes only on start=true.
    void tick(IGame& game, IRouteAssist* assist, IReporter& reporter, const Snapshot& snap, bool start, bool stop);

    Phase phase() const { return phase_; }
    int targetIndex() const { return target_; }

private:
    bool begin(IGame& game, IReporter& rep, const Snapshot& snap);
    void step(IGame& game, IRouteAssist* assist, IReporter& rep, const Snapshot& snap);
    void pause(IGame& game, IReporter& rep, const std::string& reason, const std::string& note);
    void finish(IGame& game, IRouteAssist* assist, IReporter& rep, int total);
    void goIdle(IGame& game, IRouteAssist* assist);
    void reportProgress(IReporter& rep, int total);
    bool arrivedXZ(const Position& p, const Position& t) const;

    EngineConfig cfg_;
    Phase phase_ = Phase::Idle;
    Phase resume_ = Phase::Walking;
    int target_ = 0;
    int stuck_ = 0;
    int jumpCooldown_ = 0;
    int lastDone_ = -1;
    int lastTotal_ = -1;
    bool haveLast_ = false;
    Position lastPos_;
};

} // namespace routewalker
