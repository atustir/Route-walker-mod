#pragma once
#include <algorithm>
#include <atomic>
#include <cctype>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <mutex>
#include <sstream>
#include <string>

#include "RwDiag.h"

namespace routewalker::config {

inline constexpr const char* kPublicFile = "/storage/emulated/0/Download/RouteWalker_config.txt";

struct Values {
    double fov = 70.0;
    float width = 1920.f;
    float height = 1080.f;
    bool lineEndAbsolute = true;
    bool routeTick = true;
    bool hookBlocks = true;
    bool hookGameMode = true;
    bool useBlocks = true;
    bool overlay = false;
    bool probe = true;
    bool probeRetry = false;
    bool probeInventory = true;
    int probeIntervalTicks = 20;
    int probeMaxLines = 900;
    int walkTestId = 0;
    int walkTestTicks = 40;
    std::string walkTestMode = "forward";
};

struct Hot {
    std::atomic<float> fov{70.f};
    std::atomic<float> width{1920.f};
    std::atomic<float> height{1080.f};
    std::atomic<bool> lineAbs{true};
};

struct Holder {
    std::mutex mutex;
    Values values;
    std::string text;
    bool haveText = false;
    bool warnedUnreadable = false;
    bool firstLoadDone = false;
    int firstWalkTestId = 0;
};

inline Holder& holder() {
    static Holder h;
    return h;
}

inline Hot& hot() {
    static Hot h;
    return h;
}

inline const char* defaultText() {
    return "# Route Walker settings. Save the file; the mod reloads it within 3 seconds.\n"
           "# overlay: vertical field of view in degrees (your in-game FOV slider value)\n"
           "fov=70\n"
           "# overlay: screen size in pixels\n"
           "width=1920\n"
           "height=1080\n"
           "# overlay: 1 = line end is an absolute point, 0 = line end is a size (flip if lines look wrong)\n"
           "line_end_absolute=1\n"
           "# 0 = never run the route engine (log only)\n"
           "route_tick=1\n"
           "# 0 = do not hook the block reader / the destroy-block functions (needs a game restart)\n"
           "hook_blocks=1\n"
           "hook_gamemode=1\n"
           "# 1 = draw the route overlay. It uses the launcher's Mod Menu API, which crashed the game once on launcher 1.7.2, so it is OFF by default\n"
           "overlay=0\n"
           "# 0 = never call the block functions\n"
           "use_blocks=1\n"
           "# log game data to the diagnostic file (0 = off)\n"
           "probe=1\n"
           "# set 1 once to switch back on a step that the crash guard turned off\n"
           "probe_retry=0\n"
           "probe_inventory=1\n"
           "probe_interval_ticks=20\n"
           "probe_max_lines=900\n"
           "# walk test: change the number to run it once while standing in a world. mode: forward or jump\n"
           "walk_test_id=0\n"
           "walk_test_ticks=40\n"
           "walk_test_mode=forward\n";
}

inline std::string trim(const std::string& s) {
    std::size_t a = 0;
    std::size_t b = s.size();
    while (a < b && std::isspace(static_cast<unsigned char>(s[a]))) ++a;
    while (b > a && std::isspace(static_cast<unsigned char>(s[b - 1]))) --b;
    return s.substr(a, b - a);
}

inline bool toBool(const std::string& v) {
    return v == "1" || v == "true" || v == "on" || v == "yes";
}

inline Values parse(const std::string& text) {
    Values v;
    std::istringstream in(text);
    std::string line;
    while (std::getline(in, line)) {
        line = trim(line);
        if (line.empty() || line[0] == '#') continue;
        const std::size_t eq = line.find('=');
        if (eq == std::string::npos) continue;
        const std::string key = trim(line.substr(0, eq));
        const std::string val = trim(line.substr(eq + 1));
        const double num = std::strtod(val.c_str(), nullptr);
        if (key == "fov") v.fov = std::clamp(num, 10.0, 150.0);
        else if (key == "width") v.width = static_cast<float>(std::clamp(num, 100.0, 10000.0));
        else if (key == "height") v.height = static_cast<float>(std::clamp(num, 100.0, 10000.0));
        else if (key == "line_end_absolute") v.lineEndAbsolute = toBool(val);
        else if (key == "route_tick") v.routeTick = toBool(val);
        else if (key == "hook_blocks") v.hookBlocks = toBool(val);
        else if (key == "hook_gamemode") v.hookGameMode = toBool(val);
        else if (key == "use_blocks") v.useBlocks = toBool(val);
        else if (key == "overlay") v.overlay = toBool(val);
        else if (key == "probe") v.probe = toBool(val);
        else if (key == "probe_retry") v.probeRetry = toBool(val);
        else if (key == "probe_inventory") v.probeInventory = toBool(val);
        else if (key == "probe_interval_ticks") v.probeIntervalTicks = static_cast<int>(std::clamp(num, 1.0, 2000.0));
        else if (key == "probe_max_lines") v.probeMaxLines = static_cast<int>(std::clamp(num, 0.0, 5000.0));
        else if (key == "walk_test_id") v.walkTestId = static_cast<int>(num);
        else if (key == "walk_test_ticks") v.walkTestTicks = static_cast<int>(std::clamp(num, 1.0, 200.0));
        else if (key == "walk_test_mode") v.walkTestMode = val;
    }
    return v;
}

inline bool readFile(const std::string& path, std::string& out) {
    std::ifstream in(path, std::ios::binary);
    if (!in) return false;
    std::ostringstream ss;
    ss << in.rdbuf();
    out = ss.str();
    return true;
}

inline std::string fallbackFile() {
    return diag::dataDir() + "/route_walker_config.txt";
}

inline void ensureDefaultFile() {
    std::error_code ec;
    if (std::filesystem::exists(kPublicFile, ec)) return;
    std::ofstream out(kPublicFile, std::ios::trunc);
    if (out) {
        out << defaultText();
        diag::logf("created default config %s", kPublicFile);
        return;
    }
    const std::string alt = fallbackFile();
    std::ofstream out2(alt, std::ios::trunc);
    if (out2) {
        out2 << defaultText();
        diag::logf("cannot write %s, created %s instead", kPublicFile, alt.c_str());
    } else {
        diag::logf("cannot create any config file, using built-in defaults");
    }
}

inline Values get() {
    Holder& h = holder();
    std::lock_guard<std::mutex> lock(h.mutex);
    return h.values;
}

inline int initialWalkTestId() {
    Holder& h = holder();
    std::lock_guard<std::mutex> lock(h.mutex);
    return h.firstWalkTestId;
}

inline void reload() {
    Holder& h = holder();
    std::string text;
    std::string from = kPublicFile;
    if (!readFile(kPublicFile, text)) {
        const std::string alt = fallbackFile();
        if (!readFile(alt, text)) {
            bool warn = false;
            {
                std::lock_guard<std::mutex> lock(h.mutex);
                warn = !h.warnedUnreadable;
                h.warnedUnreadable = true;
            }
            if (warn) diag::logf("config not readable (%s), using defaults", kPublicFile);
            return;
        }
        from = alt;
    }
    Values v;
    {
        std::lock_guard<std::mutex> lock(h.mutex);
        if (h.haveText && text == h.text) return;
        v = parse(text);
        h.values = v;
        h.text = text;
        h.haveText = true;
        if (!h.firstLoadDone) {
            h.firstLoadDone = true;
            h.firstWalkTestId = v.walkTestId;
        }
    }
    Hot& hotValues = hot();
    hotValues.fov.store(static_cast<float>(v.fov));
    hotValues.width.store(v.width);
    hotValues.height.store(v.height);
    hotValues.lineAbs.store(v.lineEndAbsolute);
    diag::logf("config loaded from %s: fov=%.1f size=%.0fx%.0f lineAbs=%d routeTick=%d hookBlocks=%d hookGM=%d "
               "useBlocks=%d overlay=%d probe=%d retry=%d inv=%d interval=%d maxLines=%d walkTest=%d/%d/%s",
               from.c_str(), v.fov, static_cast<double>(v.width), static_cast<double>(v.height),
               v.lineEndAbsolute ? 1 : 0, v.routeTick ? 1 : 0, v.hookBlocks ? 1 : 0, v.hookGameMode ? 1 : 0,
               v.useBlocks ? 1 : 0, v.overlay ? 1 : 0, v.probe ? 1 : 0, v.probeRetry ? 1 : 0, v.probeInventory ? 1 : 0,
               v.probeIntervalTicks, v.probeMaxLines, v.walkTestId, v.walkTestTicks, v.walkTestMode.c_str());
}

} // namespace routewalker::config
