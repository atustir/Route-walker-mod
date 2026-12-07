#include "RouteAssist.h"

#include <algorithm>
#include <cmath>
#include <string>

namespace routewalker {
namespace {

int fl(double v) { return static_cast<int>(std::floor(v)); }

AssistResult working() {
    AssistResult r;
    r.status = AssistStatus::Working;
    return r;
}

AssistResult pauseWith(std::string reason, std::string note) {
    AssistResult r;
    r.status = AssistStatus::Pause;
    r.reason = std::move(reason);
    r.note = std::move(note);
    return r;
}

bool supported(IGame& g, int x, int y, int z) {
    return g.blockAt(x + 1, y, z) == BlockKind::Solid || g.blockAt(x - 1, y, z) == BlockKind::Solid ||
           g.blockAt(x, y, z + 1) == BlockKind::Solid || g.blockAt(x, y, z - 1) == BlockKind::Solid ||
           g.blockAt(x, y - 1, z) == BlockKind::Solid || g.blockAt(x, y + 1, z) == BlockKind::Solid;
}

} // namespace

RouteAssist::RouteAssist(AssistConfig cfg) : cfg_(cfg) {}

void RouteAssist::reset() {
    selected_ = 0;
    settle_ = 0;
    bridgeId_ = -1;
    awaitingRefill_ = false;
    clearMine();
    clearBridge();
}

void RouteAssist::clearMine() {
    haveMine_ = false;
    mineTicks_ = 0;
    mineFails_ = 0;
}

void RouteAssist::clearBridge() {
    havePlace_ = false;
    placeWait_ = 0;
    placeTries_ = 0;
}

bool RouteAssist::ensureSlot(IGame& g, int slot) {
    if (selected_ != slot) {
        g.selectHotbar(slot);
        selected_ = slot;
        settle_ = cfg_.switchSettleTicks;
        return settle_ == 0;
    }
    if (settle_ > 0) {
        --settle_;
        return false;
    }
    return true;
}

AssistResult RouteAssist::update(IGame& game, const StepContext& ctx) {
    const Settings& s = *ctx.settings;
    const int fy = fl(ctx.pos.y + 0.001);
    AssistResult out;
    if (s.autoMine) {
        if (mine(game, ctx, s, fy, out)) return out;
    } else {
        clearMine();
    }
    if (s.bridge) {
        if (bridge(game, ctx, s, fy, out)) return out;
    } else {
        clearBridge();
    }
    return AssistResult{};
}

bool RouteAssist::nextMineCell(IGame& g, const StepContext& c, const Settings& s, int fy, Cell& out) const {
    const int reach = std::clamp(s.reach, 1, 5);
    const int side = s.mineMode == MineMode::ThreeByThree ? 1 : 0;
    int top = fy + 1;
    int bottom = fy + 1;
    if (s.mineMode == MineMode::GoTo) bottom = fy;
    if (s.mineMode == MineMode::ThreeByThree) {
        top = fy + 2;
        bottom = fy;
    }
    const double px = -c.dirZ;
    const double pz = c.dirX;
    const int ownX = fl(c.pos.x);
    const int ownZ = fl(c.pos.z);
    std::vector<Cell> seen;
    for (int d = 1; d <= reach; ++d) {
        const double dist = d - (1.0 - cfg_.lookAhead);
        if (dist > c.distance + 0.5) break;
        for (int k = -side; k <= side; ++k) {
            const int cx = fl(c.pos.x + c.dirX * dist + px * k);
            const int cz = fl(c.pos.z + c.dirZ * dist + pz * k);
            if (cx == ownX && cz == ownZ) continue;
            for (int y = top; y >= bottom; --y) {
                const Cell cell{cx, y, cz};
                if (std::find(seen.begin(), seen.end(), cell) != seen.end()) continue;
                seen.push_back(cell);
                if (g.blockAt(cx, y, cz) == BlockKind::Solid) {
                    out = cell;
                    return true;
                }
            }
        }
    }
    return false;
}

bool RouteAssist::mine(IGame& g, const StepContext& c, const Settings& s, int fy, AssistResult& out) {
    Cell t;
    if (!nextMineCell(g, c, s, fy, t)) {
        clearMine();
        return false;
    }
    if (const char* why = g.unsupported("mine")) {
        clearMine();
        out = pauseWith("mining is not available", why);
        return true;
    }
    if (!ensureSlot(g, std::clamp(s.toolSlot, 1, 9))) {
        out = working();
        return true;
    }
    if (!haveMine_ || !(t == mineCell_)) {
        mineCell_ = t;
        haveMine_ = true;
        mineTicks_ = 0;
        mineFails_ = 0;
    }
    ++mineTicks_;
    if (g.breakBlockAt(t.x, t.y, t.z)) mineFails_ = 0;
    else ++mineFails_;
    const std::string where = std::to_string(t.x) + " " + std::to_string(t.y) + " " + std::to_string(t.z);
    if (mineFails_ >= cfg_.breakFailTicks) {
        clearMine();
        out = pauseWith("cannot break block",
                        "The block at " + where + " cannot be broken (unbreakable or out of reach). Clear it or change the route, then press Start.");
        return true;
    }
    if (mineTicks_ >= cfg_.breakTimeoutTicks) {
        clearMine();
        out = pauseWith("mining takes too long",
                        "The block at " + where + " is not breaking with the tool in slot " + std::to_string(s.toolSlot) +
                            ". Use a better tool or change the route, then press Start.");
        return true;
    }
    out = working();
    return true;
}

bool RouteAssist::findHole(IGame& g, const StepContext& c, int fy, Cell& out) const {
    const double ahead[2] = {cfg_.lookAhead, cfg_.bridgeAhead};
    const int ownX = fl(c.pos.x);
    const int ownZ = fl(c.pos.z);
    Cell prev{0, 0, 0};
    bool havePrev = false;
    for (double d : ahead) {
        const Cell cell{fl(c.pos.x + c.dirX * d), fy - 1, fl(c.pos.z + c.dirZ * d)};
        if (havePrev && cell == prev) continue;
        prev = cell;
        havePrev = true;
        if (cell.x == ownX && cell.z == ownZ) continue;
        if (g.blockAt(cell.x, cell.y, cell.z) == BlockKind::Air && g.blockAt(cell.x, fy, cell.z) != BlockKind::Solid) {
            out = cell;
            return true;
        }
    }
    return false;
}

bool RouteAssist::pickPlaceCell(IGame& g, const StepContext& c, int fy, const Cell& hole, Cell& out) const {
    auto usable = [&](const Cell& k) {
        return g.blockAt(k.x, k.y, k.z) == BlockKind::Air && supported(g, k.x, k.y, k.z);
    };
    if (usable(hole)) {
        out = hole;
        return true;
    }
    const int gx = fl(c.pos.x);
    const int gz = fl(c.pos.z);
    const Cell a{gx + (c.dirX > 0 ? 1 : -1), fy - 1, gz};
    const Cell b{gx, fy - 1, gz + (c.dirZ > 0 ? 1 : -1)};
    const bool xFirst = std::fabs(c.dirX) >= std::fabs(c.dirZ);
    const Cell first = xFirst ? a : b;
    const Cell second = xFirst ? b : a;
    if (usable(first)) {
        out = first;
        return true;
    }
    if (usable(second)) {
        out = second;
        return true;
    }
    return false;
}

int RouteAssist::findSlot(IGame& g, int id, int preferred) const {
    if (selected_ >= 1 && g.hotbarBlockId(selected_) == id) return selected_;
    if (g.hotbarBlockId(preferred) == id) return preferred;
    for (int slot = 1; slot <= 9; ++slot) {
        if (g.hotbarBlockId(slot) == id) return slot;
    }
    return 0;
}

bool RouteAssist::pickBridgeSlot(IGame& g, const Settings& s, int& slot, AssistResult& out) {
    const int bs = std::clamp(s.bridgeSlot, 1, 9);
    if (bridgeId_ < 0) {
        const int id = g.hotbarBlockId(bs);
        if (id < 0) {
            out = pauseWith("bridge slot is empty",
                            "Hotbar slot " + std::to_string(bs) + " is empty. Put the bridge block in it, then press Start.");
            return false;
        }
        bridgeId_ = id;
    }
    slot = findSlot(g, bridgeId_, bs);
    if (slot == 0 && awaitingRefill_) {
        const int id = g.hotbarBlockId(bs);
        if (id >= 0) {
            bridgeId_ = id;
            slot = bs;
        }
    }
    if (slot != 0) {
        awaitingRefill_ = false;
        return true;
    }
    awaitingRefill_ = true;
    out = pauseWith("no bridge blocks left",
                    "No hotbar slot holds the bridge block anymore. Put more blocks in the hotbar (bridge block slot is " +
                        std::to_string(bs) + "), then press Start.");
    return false;
}

bool RouteAssist::bridge(IGame& g, const StepContext& c, const Settings& s, int fy, AssistResult& out) {
    if (!g.onGround()) return false;
    Cell hole;
    if (!findHole(g, c, fy, hole)) {
        clearBridge();
        return false;
    }
    if (const char* why = g.unsupported("place")) {
        clearBridge();
        out = pauseWith("bridging is not available", why);
        return true;
    }
    int slot = 0;
    if (!pickBridgeSlot(g, s, slot, out)) return true;
    if (!ensureSlot(g, slot)) {
        out = working();
        return true;
    }
    Cell place;
    if (!pickPlaceCell(g, c, fy, hole, place)) {
        out = pauseWith("cannot place bridge block",
                        "There is no solid block next to the hole to place the bridge block against. Fix the path, then press Start.");
        return true;
    }
    if (!havePlace_ || !(place == placeCell_)) {
        placeCell_ = place;
        havePlace_ = true;
        placeWait_ = 0;
        placeTries_ = 0;
    }
    if (placeWait_ > 0) {
        --placeWait_;
        out = working();
        return true;
    }
    if (placeTries_ >= cfg_.placeAttempts) {
        clearBridge();
        out = pauseWith("cannot place bridge block",
                        "Placing a block at " + std::to_string(place.x) + " " + std::to_string(place.y) + " " +
                            std::to_string(place.z) + " did not work. Check the bridge block slot, then press Start.");
        return true;
    }
    ++placeTries_;
    if (g.placeBlockAt(place.x, place.y, place.z)) placeWait_ = cfg_.placeWaitTicks;
    out = working();
    return true;
}

} // namespace routewalker
