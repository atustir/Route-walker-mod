#pragma once
#include <mutex>
#include <vector>

namespace routewalker {

enum class MineMode { HeadFront = 0, GoTo = 1, ThreeByThree = 2 };

struct Position {
    double x = 0;
    double y = 0;
    double z = 0;
};

struct Settings {
    bool autoWalk = true;
    bool autoMine = true;
    MineMode mineMode = MineMode::HeadFront;
    int reach = 1;
    bool bridge = true;
    int toolSlot = 1;
    int bridgeSlot = 2;
    bool showLine = true;
};

struct Snapshot {
    std::vector<Position> positions;
    Settings settings;
};

class RouteState {
public:
    static RouteState& instance() {
        static RouteState state;
        return state;
    }

    Snapshot snapshot() {
        std::lock_guard<std::mutex> lock(mutex_);
        return Snapshot{positions_, settings_};
    }

    template <class F>
    void edit(F&& fn) {
        std::lock_guard<std::mutex> lock(mutex_);
        fn(positions_, settings_);
    }

    void requestStart() {
        std::lock_guard<std::mutex> lock(mutex_);
        startRequested_ = true;
    }
    void requestStop() {
        std::lock_guard<std::mutex> lock(mutex_);
        stopRequested_ = true;
    }
    bool takeStartRequest() {
        std::lock_guard<std::mutex> lock(mutex_);
        bool v = startRequested_;
        startRequested_ = false;
        return v;
    }
    bool takeStopRequest() {
        std::lock_guard<std::mutex> lock(mutex_);
        bool v = stopRequested_;
        stopRequested_ = false;
        return v;
    }

private:
    std::mutex mutex_;
    std::vector<Position> positions_;
    Settings settings_;
    bool startRequested_ = false;
    bool stopRequested_ = false;
};

} // namespace routewalker
