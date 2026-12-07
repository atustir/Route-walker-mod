#pragma once
#include <atomic>
#include <thread>

#include <pl/Mod.hpp>

namespace routewalker {

class RouteWalkerMod {
public:
    static RouteWalkerMod& instance();

    RouteWalkerMod();

    bool load();
    bool enable();
    bool disable();
    bool unload();

private:
    void bindLoop();
    void cameraLoop();
    void configLoop();
    void stopWorker();

    ll::mod::NativeMod& self_;
    std::thread worker_;
    std::thread cameraWorker_;
    std::thread configWorker_;
    std::atomic<bool> stop_{false};
};

} // namespace routewalker
