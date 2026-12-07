#pragma once
#include <android/log.h>
#include <unistd.h>

#include <chrono>
#include <cstdarg>
#include <cstdio>
#include <ctime>
#include <filesystem>
#include <fstream>
#include <mutex>
#include <string>
#include <vector>

namespace routewalker::diag {

inline constexpr const char* kPublicLog = "/storage/emulated/0/Download/RouteWalker_diagnostic.txt";

struct State {
    std::mutex mutex;
    std::string dataFile;
    std::string dataDir;
};

inline State& state() {
    static State s;
    return s;
}

inline std::string dataDir() {
    State& s = state();
    std::lock_guard<std::mutex> lock(s.mutex);
    return s.dataDir;
}

inline void trimIfLarge(const std::string& path) {
    std::error_code ec;
    const auto size = std::filesystem::file_size(path, ec);
    if (!ec && size > 400 * 1024) std::filesystem::resize_file(path, 0, ec);
}

inline std::string stamp() {
    using namespace std::chrono;
    const auto now = system_clock::now();
    const std::time_t t = system_clock::to_time_t(now);
    std::tm tmv{};
    localtime_r(&t, &tmv);
    const int ms = static_cast<int>(duration_cast<milliseconds>(now.time_since_epoch()).count() % 1000);
    char buf[32];
    std::snprintf(buf, sizeof buf, "%02d:%02d:%02d.%03d", tmv.tm_hour, tmv.tm_min, tmv.tm_sec, ms);
    return buf;
}

inline void writeLine(const std::string& line) {
    State& s = state();
    std::lock_guard<std::mutex> lock(s.mutex);
    if (!s.dataFile.empty()) {
        std::ofstream out(s.dataFile, std::ios::app);
        if (out) out << line << '\n';
    }
    {
        std::ofstream out(kPublicLog, std::ios::app);
        if (out) out << line << '\n';
    }
    __android_log_print(ANDROID_LOG_INFO, "RouteWalker", "%s", line.c_str());
}

__attribute__((format(printf, 1, 2))) inline void logf(const char* fmt, ...) {
    char buf[1536];
    va_list ap;
    va_start(ap, fmt);
    std::vsnprintf(buf, sizeof buf, fmt, ap);
    va_end(ap);
    writeLine(stamp() + " " + buf);
}

inline void init(const std::filesystem::path& dir, const char* version) {
    {
        State& s = state();
        std::lock_guard<std::mutex> lock(s.mutex);
        std::error_code ec;
        std::filesystem::create_directories(dir, ec);
        s.dataDir = dir.string();
        s.dataFile = (dir / "route_walker_diag.txt").string();
        trimIfLarge(s.dataFile);
        trimIfLarge(kPublicLog);
    }
    logf("---- build %s %s ---- v%s pid %d", __DATE__, __TIME__, version, static_cast<int>(getpid()));
    logf("data dir: %s", dir.string().c_str());
    logf("public log: %s", kPublicLog);
}

} // namespace routewalker::diag

namespace routewalker::guard {

inline const char* const kNames[] = {"tickhook", "blockhook", "gmhook", "walk", "blocks", "inv", "overlay"};

struct Registry {
    std::mutex mutex;
    std::vector<std::string> tripped;
};

inline Registry& registry() {
    static Registry r;
    return r;
}

inline std::string flagPath(const char* name) {
    return diag::dataDir() + "/guard_" + name + ".flag";
}

inline void scan(bool retry) {
    Registry& r = registry();
    std::lock_guard<std::mutex> lock(r.mutex);
    r.tripped.clear();
    for (const char* name : kNames) {
        const std::string path = flagPath(name);
        std::error_code ec;
        if (!std::filesystem::exists(path, ec)) continue;
        if (retry) {
            std::filesystem::remove(path, ec);
            diag::logf("crash guard '%s': flag cleared because probe_retry=1", name);
        } else {
            r.tripped.emplace_back(name);
            diag::logf("crash guard '%s': the previous run did not get past this step, so it is switched OFF. "
                       "Set probe_retry=1 in RouteWalker_config.txt to try it again",
                       name);
        }
    }
}

inline bool tripped(const char* name) {
    Registry& r = registry();
    std::lock_guard<std::mutex> lock(r.mutex);
    for (const auto& n : r.tripped)
        if (n == name) return true;
    return false;
}

inline void begin(const char* name) {
    std::ofstream out(flagPath(name), std::ios::trunc);
    if (out) out << diag::stamp() << '\n';
}

inline void ok(const char* name) {
    std::error_code ec;
    std::filesystem::remove(flagPath(name), ec);
}

struct Stage {
    const char* name;
    int need;
    int count = 0;
    bool begun = false;
    bool done = false;
    void start() {
        if (begun) return;
        begun = true;
        begin(name);
    }
    void finish() {
        if (!begun || done) return;
        done = true;
        ok(name);
    }
    void rearm() {
        begun = false;
        done = false;
        count = 0;
    }
    void hit() {
        if (!begun || done) return;
        if (++count >= need) {
            done = true;
            ok(name);
            diag::logf("crash guard '%s' cleared after %d good steps", name, need);
        }
    }
};

} // namespace routewalker::guard
