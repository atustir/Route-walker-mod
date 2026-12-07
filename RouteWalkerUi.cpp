#include "RouteWalkerUi.h"

#include <cmath>
#include <cstdlib>
#include <cstring>
#include <functional>
#include <unordered_map>

#include "RouteState.h"

namespace routewalker {

namespace {

constexpr size_t kMaxPositions = 20;
constexpr const char* kModeHead = "Head front";
constexpr const char* kModeGoTo = "Go to";
constexpr const char* kMode3x3 = "3 by 3";

using Handler = std::function<void(const char*)>;

std::mutex gHandlersMutex;
std::unordered_map<int, Handler> gHandlers;

void dispatch(int id, const char* value, void*) {
    Handler handler;
    {
        std::lock_guard<std::mutex> lock(gHandlersMutex);
        auto it = gHandlers.find(id);
        if (it == gHandlers.end()) return;
        handler = it->second;
    }
    handler(value ? value : "");
}

void bindHandler(WindUI::Element element, Handler handler) {
    {
        std::lock_guard<std::mutex> lock(gHandlersMutex);
        gHandlers[element.ID()] = std::move(handler);
    }
    element.OnChange(dispatch);
}

void destroyElement(WindUI::Element& element) {
    if (element.ID() == 0) return;
    {
        std::lock_guard<std::mutex> lock(gHandlersMutex);
        gHandlers.erase(element.ID());
    }
    element.Destroy();
    element = WindUI::Element();
}

bool parseBool(const char* v) {
    return std::strcmp(v, "true") == 0 || std::strcmp(v, "1") == 0 || std::strcmp(v, "on") == 0;
}

double parseNumber(const char* v, double fallback) {
    char* end = nullptr;
    double d = std::strtod(v, &end);
    return (end != v && std::isfinite(d)) ? d : fallback;
}

int parseSlot(const char* v, int fallback) {
    int n = static_cast<int>(std::lround(parseNumber(v, fallback)));
    return n < 1 ? 1 : (n > 9 ? 9 : n);
}

MineMode parseMode(const char* v) {
    if (std::strcmp(v, kModeGoTo) == 0) return MineMode::GoTo;
    if (std::strcmp(v, kMode3x3) == 0) return MineMode::ThreeByThree;
    return MineMode::HeadFront;
}

template <class Field>
Handler boolSetting(Field field) {
    return [field](const char* v) {
        bool on = parseBool(v);
        RouteState::instance().edit([&](auto&, Settings& s) { s.*field = on; });
    };
}

template <class Field>
Handler slotSetting(Field field) {
    return [field](const char* v) {
        RouteState::instance().edit([&](auto&, Settings& s) { s.*field = parseSlot(v, s.*field); });
    };
}

}  // namespace

RouteWalkerUi& RouteWalkerUi::instance() {
    static RouteWalkerUi ui;
    return ui;
}

void RouteWalkerUi::build() {
    std::lock_guard<std::mutex> lock(mutex_);
    if (built_) return;
    built_ = true;

    WindUI::Theme minimal;
    minimal.Name("Minimal Dark").Accent("#18181b").Background("#101010").Outline("#ffffff")
        .Text("#ffffff").Placeholder("#7a7a7a").Button("#52525b").Icon("#a1a1aa");
    WindUI::AddTheme(minimal);

    window_ = WindUI::CreateWindow(WindUI::WindowConfig{}
        .Title("Route Walker").Icon("home").Author("Auto Walk and Mine").Folder("RouteWalker")
        .Size(740, 490).MinSize(340, 260).MaxSize(1000, 720).Resizable(true).Theme("Dark")
        .SideBarWidth(170).HideSearchBar(true).Acrylic(false).NewElements(true)
        .Transparent(true).AutoScale(true));

    buildRouteTab();
    buildControlTab();
    buildAboutTab();
    window_.Tag(WindUI::ElementConfig{}.Title("v1.1.1"));
}

void RouteWalkerUi::buildRouteTab() {
    routeTab_ = window_.Tab(WindUI::TabConfig{}.Title("Route").Icon("home").ShowTabTitle(false));
    auto buttons = routeTab_.Group();
    bindHandler(buttons.Button(WindUI::ElementConfig{}.Title("Add position").Icon("check")),
                [this](const char*) { std::lock_guard<std::mutex> l(mutex_); addPositionLocked(); });
    bindHandler(buttons.Button(WindUI::ElementConfig{}.Title("Remove last").Icon("settings")),
                [this](const char*) { std::lock_guard<std::mutex> l(mutex_); removeLastLocked(); });
    bindHandler(buttons.Button(WindUI::ElementConfig{}.Title("Clear all").Icon("layers")),
                [this](const char*) { std::lock_guard<std::mutex> l(mutex_); clearAllLocked(); });
    addPositionLocked();
    addPositionLocked();
}

void RouteWalkerUi::addPositionLocked() {
    if (rows_.size() >= kMaxPositions) {
        WindUI::Notify(WindUI::NotificationConfig{}.Title("Limit reached")
            .Content("At most 20 positions.").Icon("bell").Duration(3));
        return;
    }
    const size_t index = rows_.size();
    const int uid = ++uid_;
    const std::string n = std::to_string(index + 1);

    Row row;
    row.section = routeTab_.Section(WindUI::SectionConfig{}.Title("Position " + n).Desc("X Y Z").Opened(true));
    auto stack = row.section.HStack();
    auto field = [&](const char* axis, int axisIndex) {
        auto input = stack.Input(WindUI::ElementConfig{}.Title(axis).Placeholder(axis).Numeric(true)
            .Value("0").Flag("rw.pos" + std::to_string(uid) + "." + axis));
        bindHandler(input, [index, axisIndex](const char* v) {
            RouteState::instance().edit([&](std::vector<Position>& pos, Settings&) {
                if (index >= pos.size()) return;
                double* target = axisIndex == 0 ? &pos[index].x : (axisIndex == 1 ? &pos[index].y : &pos[index].z);
                *target = parseNumber(v, *target);
            });
        });
        return input;
    };
    row.x = field("X", 0);
    row.y = field("Y", 1);
    row.z = field("Z", 2);
    rows_.push_back(row);
    RouteState::instance().edit([](std::vector<Position>& pos, Settings&) { pos.push_back(Position{}); });
}

void RouteWalkerUi::destroyRowLocked(Row& row) {
    destroyElement(row.x);
    destroyElement(row.y);
    destroyElement(row.z);
    row.section.Destroy();
}

void RouteWalkerUi::removeLastLocked() {
    if (rows_.empty()) return;
    destroyRowLocked(rows_.back());
    rows_.pop_back();
    RouteState::instance().edit([](std::vector<Position>& pos, Settings&) {
        if (!pos.empty()) pos.pop_back();
    });
}

void RouteWalkerUi::clearAllLocked() {
    for (auto& row : rows_) destroyRowLocked(row);
    rows_.clear();
    RouteState::instance().edit([](std::vector<Position>& pos, Settings&) { pos.clear(); });
}

void RouteWalkerUi::buildControlTab() {
    auto tab = window_.Tab(WindUI::TabConfig{}.Title("Control").Icon("layers").ShowTabTitle(true));

    statusBox_ = tab.VStack();
    progress_ = tab.ProgressBar(WindUI::ElementConfig{}.Title("Route progress (not started)").Progress(0));

    auto buttons = tab.Group();
    bindHandler(buttons.Button(WindUI::ElementConfig{}.Title("Start").Icon("check")),
                [this](const char*) { onStart(); });
    bindHandler(buttons.Button(WindUI::ElementConfig{}.Title("Stop").Icon("settings")),
                [this](const char*) { onStop(); });

    auto walking = tab.Section(WindUI::SectionConfig{}.Title("Walking").Opened(true));
    bindHandler(walking.Toggle(WindUI::ElementConfig{}.Title("Auto walk")
        .Desc("Walk through the positions in order. If you are not at Position 1, you walk there first")
        .Value(true).Flag("rw.walk")), boolSetting(&Settings::autoWalk));

    auto mining = tab.Section(WindUI::SectionConfig{}.Title("Mining").Opened(true));
    bindHandler(mining.Toggle(WindUI::ElementConfig{}.Title("Auto mine")
        .Desc("Break blocks in the way while the tool slot is selected")
        .Value(true).Flag("rw.mine")), boolSetting(&Settings::autoMine));
    bindHandler(mining.Dropdown(WindUI::ElementConfig{}.Title("Mine mode")
        .Desc("Head front: block in front of the head. Go to: only blocks in your way (feet and head). 3 by 3: 3x3 area, middle at head height")
        .Values(std::vector<std::string>{kModeHead, kModeGoTo, kMode3x3})
        .Value(kModeHead).Flag("rw.mode")), [](const char* v) {
            MineMode mode = parseMode(v);
            RouteState::instance().edit([&](auto&, Settings& s) { s.mineMode = mode; });
        });
    bindHandler(mining.Slider(WindUI::ElementConfig{}.Title("Reach distance (blocks ahead)")
        .Desc("How many blocks ahead are checked and broken")
        .Range(1, 5, 1, 1).Flag("rw.reach")), [](const char* v) {
            int reach = static_cast<int>(std::lround(parseNumber(v, 1)));
            reach = reach < 1 ? 1 : (reach > 5 ? 5 : reach);
            RouteState::instance().edit([&](auto&, Settings& s) { s.reach = reach; });
        });

    auto bridge = tab.Section(WindUI::SectionConfig{}.Title("Bridge").Opened(true));
    bindHandler(bridge.Toggle(WindUI::ElementConfig{}.Title("Bridge over holes")
        .Desc("Place a block when there is a hole 1 block ahead")
        .Value(true).Flag("rw.bridge")), boolSetting(&Settings::bridge));

    auto display = tab.Section(WindUI::SectionConfig{}.Title("Route display").Opened(true));
    bindHandler(display.Toggle(WindUI::ElementConfig{}.Title("Show route line")
        .Desc("On: a line between the positions, visible through blocks. Off: each position block gets an outline and its number (1 to the last position)")
        .Value(true).Flag("rw.line")), boolSetting(&Settings::showLine));

    auto hotbar = tab.Section(WindUI::SectionConfig{}.Title("Hotbar slots").Opened(true));
    bindHandler(hotbar.Slider(WindUI::ElementConfig{}.Title("Tool slot")
        .Desc("Hotbar slot (1-9) holding the pickaxe or tool")
        .Range(1, 9, 1, 1).Flag("rw.toolslot")), slotSetting(&Settings::toolSlot));
    bindHandler(hotbar.Slider(WindUI::ElementConfig{}.Title("Bridge block slot")
        .Desc("Hotbar slot (1-9) holding the bridge block")
        .Range(1, 9, 2, 1).Flag("rw.bridgeslot")), slotSetting(&Settings::bridgeSlot));
}

void RouteWalkerUi::buildAboutTab() {
    auto tab = window_.Tab(WindUI::TabConfig{}.Title("About").Icon("bird").ShowTabTitle(true));
    tab.Paragraph(WindUI::ElementConfig{}.Title("Route Walker")
        .Desc("v1.1.1: walking between positions plus a diagnostic log. Auto mine and bridging are not in this build yet (turn them off in the Control tab). "
              "Log: Download/RouteWalker_diagnostic.txt. Settings: Download/RouteWalker_config.txt. Needs the WindUI levipack installed and enabled."));
}

void RouteWalkerUi::onStart() {
    clearStopped();
    Snapshot snap = RouteState::instance().snapshot();
    if (snap.positions.size() < 2) {
        showStopped("not enough positions", "Add Position 1 and Position 2 in the Route tab, then press Start.");
        return;
    }
    if (snap.settings.autoMine && snap.settings.bridge && snap.settings.toolSlot == snap.settings.bridgeSlot) {
        showStopped("same slot for tool and bridge block",
                    "Pick two different hotbar slots in the Control tab.");
        return;
    }
    RouteState::instance().requestStart();
    setProgress(0, static_cast<int>(snap.positions.size()));
}

void RouteWalkerUi::onStop() {
    RouteState::instance().requestStop();
}

void RouteWalkerUi::showStopped(const std::string& reason, const std::string& note) {
    std::lock_guard<std::mutex> lock(mutex_);
    showStoppedLocked(reason, note);
}

void RouteWalkerUi::clearStopped() {
    std::lock_guard<std::mutex> lock(mutex_);
    clearStoppedLocked();
}

void RouteWalkerUi::showStoppedLocked(const std::string& reason, const std::string& note) {
    if (!built_) return;
    clearStoppedLocked();
    banner_ = statusBox_.Button(WindUI::ElementConfig{}.Title("Route stopped: " + reason)
        .Icon("bell").Variant("Destructive"));
    note_ = statusBox_.Paragraph(WindUI::ElementConfig{}.Title("Note").Desc(note));
    bannerShown_ = true;
    WindUI::Notify(WindUI::NotificationConfig{}.Title("Route stopped").Content(note).Icon("bell").Duration(5));
}

void RouteWalkerUi::clearStoppedLocked() {
    if (!bannerShown_) return;
    destroyElement(banner_);
    destroyElement(note_);
    bannerShown_ = false;
}

void RouteWalkerUi::setProgress(int done, int total) {
    std::lock_guard<std::mutex> lock(mutex_);
    if (!built_) return;
    int pct = total > 0 ? (done * 100) / total : 0;
    pct = pct < 0 ? 0 : (pct > 100 ? 100 : pct);
    progress_.SetTitle("Route progress (" + std::to_string(done) + " of " + std::to_string(total) + ")");
    progress_.SetValue(pct);
}

}  // namespace routewalker
