#include "RouteDriver.h"
#include "RouteWalkerUi.h"
#include "RwDiag.h"

namespace routewalker {
namespace {

class UiReporter : public IReporter {
public:
    void stopped(const std::string& reason, const std::string& note) override {
        diag::logf("route stopped: %s | %s", reason.c_str(), note.c_str());
        RouteWalkerUi::instance().showStopped(reason, note);
    }
    void clearStopped() override { RouteWalkerUi::instance().clearStopped(); }
    void progress(int done, int total) override {
        diag::logf("route progress %d/%d", done, total);
        RouteWalkerUi::instance().setProgress(done, total);
    }
    void finished(int total) override {
        diag::logf("route finished, %d positions", total);
        WindUI::Notify(WindUI::NotificationConfig{}.Title("Route complete")
                           .Content("Reached all " + std::to_string(total) + " positions.").Icon("check").Duration(6));
    }
};

UiReporter gReporter;

} // namespace

void tickRoute(IGame& game) {
    driverTick(game, gReporter);
}

} // namespace routewalker
