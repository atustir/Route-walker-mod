#include "RouteEngine.h"

#include <cmath>
#include <cstdio>

namespace routewalker {
namespace {

constexpr int kDropScan = 4;
constexpr double kMoveEpsilon = 0.02;

bool passable(BlockKind kind) {
    return kind == BlockKind::Air || kind == BlockKind::Other || kind == BlockKind::Water;
}

std::string label(int index) {
    return "Position " + std::to_string(index + 1);
}

std::string num(double v) {
    char buf[32];
    std::snprintf(buf, sizeof buf, "%.1f", v);
    return buf;
}

} // namespace

RouteEngine::RouteEngine(EngineConfig cfg) : cfg_(cfg) {}

bool RouteEngine::arrivedXZ(const Position& p, const Position& t) const {
    return std::hypot(t.x - p.x, t.z - p.z) <= cfg_.arriveXZ;
}

void RouteEngine::reportProgress(IReporter& rep, int total) {
    if (lastDone_ == target_ && lastTotal_ == total) return;
    lastDone_ = target_;
    lastTotal_ = total;
    rep.progress(target_, total);
}

void RouteEngine::goIdle(IGame& game, IRouteAssist* assist) {
    phase_ = Phase::Idle;
    target_ = 0;
    stuck_ = 0;
    haveLast_ = false;
    game.stopWalking();
    if (assist) assist->reset();
}

void RouteEngine::pause(IGame& game, IReporter& rep, const std::string& reason, const std::string& note) {
    resume_ = phase_;
    phase_ = Phase::Paused;
    stuck_ = 0;
    haveLast_ = false;
    game.stopWalking();
    rep.stopped(reason, note);
}

void RouteEngine::finish(IGame& game, IRouteAssist* assist, IReporter& rep, int total) {
    lastDone_ = total;
    lastTotal_ = total;
    rep.progress(total, total);
    rep.finished(total);
    goIdle(game, assist);
}

bool RouteEngine::begin(IGame& game, IReporter& rep, const Snapshot& snap) {
    rep.clearStopped();
    const int total = static_cast<int>(snap.positions.size());
    if (!game.inWorld()) {
        rep.stopped("not in a world", "Join a world, then press Start.");
        return false;
    }
    if (const char* why = game.unsupported("walk")) {
        rep.stopped("walking is not available", why);
        return false;
    }
    if (total < 2) {
        rep.stopped("not enough positions", "Add Position 1 and Position 2 in the Route tab, then press Start.");
        return false;
    }
    if (!snap.settings.autoWalk) {
        rep.stopped("auto walk is off", "Turn on Auto walk in the Control tab, then press Start.");
        return false;
    }
    const Position pos = game.playerFeet();
    const Position& first = snap.positions[0];
    const bool atFirst = arrivedXZ(pos, first) && std::fabs(first.y - pos.y) <= cfg_.arriveY;
    phase_ = atFirst ? Phase::Walking : Phase::ToFirst;
    target_ = atFirst ? 1 : 0;
    stuck_ = 0;
    jumpCooldown_ = 0;
    haveLast_ = false;
    lastDone_ = -1;
    lastTotal_ = -1;
    reportProgress(rep, total);
    return true;
}

void RouteEngine::tick(IGame& game, IRouteAssist* assist, IReporter& rep, const Snapshot& snap, bool start, bool stop) {
    if (stop) {
        if (phase_ != Phase::Idle) goIdle(game, assist);
        rep.clearStopped();
    }
    if (start) {
        if (phase_ == Phase::Paused) {
            rep.clearStopped();
            phase_ = resume_;
            stuck_ = 0;
            haveLast_ = false;
        } else if (phase_ == Phase::Idle && !begin(game, rep, snap)) {
            return;
        }
    }
    if (phase_ == Phase::ToFirst || phase_ == Phase::Walking) step(game, assist, rep, snap);
}

void RouteEngine::step(IGame& game, IRouteAssist* assist, IReporter& rep, const Snapshot& snap) {
    const int total = static_cast<int>(snap.positions.size());
    if (!game.inWorld()) {
        pause(game, rep, "left the world", "The game world is not available. Rejoin the world, then press Start.");
        return;
    }
    if (total < 2 || target_ >= total) {
        pause(game, rep, "route changed",
              "The positions were edited while the route was running. Check the Route tab, then press Start.");
        return;
    }
    if (!snap.settings.autoWalk) {
        pause(game, rep, "auto walk is off", "Turn on Auto walk in the Control tab, then press Start.");
        return;
    }
    if (jumpCooldown_ > 0) --jumpCooldown_;

    const Position pos = game.playerFeet();
    while (arrivedXZ(pos, snap.positions[target_])) {
        const Position& t = snap.positions[target_];
        const double dy = std::fabs(t.y - pos.y);
        if (dy > cfg_.arriveY) {
            pause(game, rep, "wrong height",
                  label(target_) + " is " + num(dy) + " blocks above or below you. Climbing or digging down is not supported yet.");
            return;
        }
        if (target_ == total - 1) {
            finish(game, assist, rep, total);
            return;
        }
        ++target_;
        phase_ = Phase::Walking;
    }
    reportProgress(rep, total);

    const Position& t = snap.positions[target_];
    const double dx = t.x - pos.x;
    const double dz = t.z - pos.z;
    const double dist = std::hypot(dx, dz);
    if (dist < 1e-6) return;
    const double dirX = dx / dist;
    const double dirZ = dz / dist;

    if (assist) {
        StepContext ctx;
        ctx.pos = pos;
        ctx.dirX = dirX;
        ctx.dirZ = dirZ;
        ctx.distance = dist;
        ctx.targetIndex = target_;
        ctx.settings = &snap.settings;
        const AssistResult r = assist->update(game, ctx);
        if (r.status == AssistStatus::Pause) {
            pause(game, rep, r.reason.empty() ? std::string("route paused") : r.reason, r.note);
            return;
        }
        if (r.status == AssistStatus::Working) {
            game.stopWalking();
            stuck_ = 0;
            lastPos_ = pos;
            haveLast_ = true;
            return;
        }
    }

    const int fy = static_cast<int>(std::floor(pos.y + 0.001));
    const int ax = static_cast<int>(std::floor(pos.x + dirX * cfg_.lookAhead));
    const int az = static_cast<int>(std::floor(pos.z + dirZ * cfg_.lookAhead));
    const BlockKind feet = game.blockAt(ax, fy, az);
    const BlockKind head = game.blockAt(ax, fy + 1, az);
    const BlockKind above = game.blockAt(ax, fy + 2, az);
    const std::string lavaNote = "Lava is ahead on the way to " + label(target_) + ". Clear it or change the route, then press Start.";

    if (feet == BlockKind::Lava || head == BlockKind::Lava) {
        pause(game, rep, "lava ahead", lavaNote);
        return;
    }

    bool blocked = false;
    if (!passable(feet) || !passable(head)) {
        if (!passable(feet) && passable(head) && passable(above)) {
            if (game.onGround() && jumpCooldown_ == 0) {
                game.jump();
                jumpCooldown_ = cfg_.jumpCooldownTicks;
            }
        } else {
            blocked = true;
        }
    } else {
        bool landed = false;
        for (int i = 1; i <= kDropScan && !landed; ++i) {
            const BlockKind k = game.blockAt(ax, fy - i, az);
            if (k == BlockKind::Lava) {
                pause(game, rep, "lava ahead", lavaNote);
                return;
            }
            if (k == BlockKind::Solid || k == BlockKind::Water) landed = true;
        }
        if (!landed) {
            pause(game, rep, "hole ahead",
                  "There is a drop of 4 or more blocks ahead of " + label(target_) +
                      ". Turn on Bridge over holes and fill the bridge block slot, or change the route, then press Start.");
            return;
        }
    }

    if (blocked) game.stopWalking();
    else game.walkToward(t.x, t.z);

    const bool moved = haveLast_ && std::hypot(pos.x - lastPos_.x, pos.z - lastPos_.z) >= kMoveEpsilon;
    if (!blocked && (moved || !haveLast_)) stuck_ = 0;
    else ++stuck_;
    lastPos_ = pos;
    haveLast_ = true;

    if (stuck_ >= cfg_.stuckTicks) {
        if (blocked) {
            pause(game, rep, "path blocked",
                  label(target_) + " cannot be reached: a solid block is in the way. Turn on Auto mine or clear the way, then press Start.");
        } else {
            pause(game, rep, "not moving",
                  "The player stopped making progress toward " + label(target_) + ". Something may be in the way. Check the path, then press Start.");
        }
    }
}

} // namespace routewalker
