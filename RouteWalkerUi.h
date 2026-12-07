#pragma once
#include <mutex>
#include <string>
#include <vector>

#include "WindUI.hpp"

namespace routewalker {

class RouteWalkerUi {
public:
    static RouteWalkerUi& instance();

    void build();
    void showStopped(const std::string& reason, const std::string& note);
    void clearStopped();
    void setProgress(int done, int total);

private:
    struct Row {
        WindUI::Container section;
        WindUI::Element x;
        WindUI::Element y;
        WindUI::Element z;
    };

    void buildRouteTab();
    void buildControlTab();
    void buildAboutTab();
    void addPositionLocked();
    void removeLastLocked();
    void clearAllLocked();
    void destroyRowLocked(Row& row);
    void showStoppedLocked(const std::string& reason, const std::string& note);
    void clearStoppedLocked();
    void onStart();
    void onStop();

    std::mutex mutex_;
    bool built_ = false;
    int uid_ = 0;
    WindUI::Window window_;
    WindUI::Tab routeTab_;
    WindUI::Container statusBox_;
    WindUI::Element progress_;
    WindUI::Element banner_;
    WindUI::Element note_;
    bool bannerShown_ = false;
    std::vector<Row> rows_;
};

}  // namespace routewalker
