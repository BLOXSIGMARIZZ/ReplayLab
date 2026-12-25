#include <Geode/Geode.hpp>
#include <Geode/modify/GJBaseGameLayer.hpp>
#include <Geode/modify/PlayLayer.hpp>
#include <Geode/modify/PauseLayer.hpp>
#include <Geode/modify/CCScheduler.hpp>
#include <Geode/ui/TextInput.hpp>
#include <algorithm>
#include <map>
#include <sstream>

using namespace geode::prelude;

struct Input { unsigned tick; int button; bool down; bool p1; };
enum class Mode { Idle, Record, Play };

static Mode g_mode = Mode::Idle;
static std::vector<Input> g_inputs;
static size_t g_next = 0;
static bool g_injecting = false;
static bool g_botUsed = false;
static float g_speed = 1.f;
static std::string g_name = "macro1";

static unsigned tickOf(GJBaseGameLayer* layer) {
    return layer->m_gameState.m_currentProgress;
}

static void seek(unsigned tick) {
    g_next = std::lower_bound(g_inputs.begin(), g_inputs.end(), tick,
        [](Input const& i, unsigned t) { return i.tick < t; }) - g_inputs.begin();
}

static asp::fs::Path pathFor(std::string const& name) {
    return Mod::get()->getSaveDir() / (name + ".rlab");
}

static bool saveMacro() {
    if (g_name.empty() || g_inputs.empty()) return false;
    std::ostringstream out;
    for (auto const& i : g_inputs)
        out << i.tick << ' ' << i.button << ' ' << i.down << ' ' << i.p1 << '\n';
    return utils::file::writeString(pathFor(g_name), out.str()).isOk();
}

static bool loadMacro() {
    auto res = utils::file::readString(pathFor(g_name));
    if (!res) return false;
    std::istringstream in(res.unwrap());
    g_inputs.clear();
    Input i;
    while (in >> i.tick >> i.button >> i.down >> i.p1) g_inputs.push_back(i);
    g_next = 0;
    return !g_inputs.empty();
}

static std::string nextSavedName() {
    std::vector<std::string> names;
    auto res = utils::file::readDirectory(Mod::get()->getSaveDir());
    if (res) {
        for (auto const& p : res.unwrap())
            if (p.extension() == "rlab") names.emplace_back(*p.stem());
    }
    if (names.empty()) return g_name;
    std::sort(names.begin(), names.end());
    auto it = std::upper_bound(names.begin(), names.end(), g_name);
    return it == names.end() ? names.front() : *it;
}

class $modify(GJBaseGameLayer) {
    void handleButton(bool down, int button, bool isPlayer1) {
        bool inLevel = PlayLayer::get() && static_cast<GJBaseGameLayer*>(PlayLayer::get()) == this;
        if (inLevel && g_mode == Mode::Play && !g_injecting) return;
        if (inLevel && g_mode == Mode::Record)
            g_inputs.push_back({ tickOf(this), button, down, isPlayer1 });
        GJBaseGameLayer::handleButton(down, button, isPlayer1);
    }

    void processQueuedButtons(float dt, bool clearInputQueue) {
        if (g_mode == Mode::Play && PlayLayer::get() && static_cast<GJBaseGameLayer*>(PlayLayer::get()) == this) {
            auto now = tickOf(this);
            while (g_next < g_inputs.size() && g_inputs[g_next].tick <= now) {
                auto i = g_inputs[g_next++];
                g_injecting = true;
                this->handleButton(i.down, i.button, i.p1);
                g_injecting = false;
                g_botUsed = true;
            }
        }
        GJBaseGameLayer::processQueuedButtons(dt, clearInputQueue);
    }
};

class $modify(PlayLayer) {
    void resetLevel() {
        PlayLayer::resetLevel();
        auto now = tickOf(this);
        if (now == 0) g_botUsed = false;
        if (g_mode == Mode::Play) seek(now);
        if (g_mode == Mode::Record) {
            // practice fix: forget everything after the checkpoint we respawned at
            seek(now);
            g_inputs.erase(g_inputs.begin() + g_next, g_inputs.end());
            std::map<std::pair<int, bool>, bool> held;
            for (auto const& i : g_inputs) held[{ i.button, i.p1 }] = i.down;
            for (auto const& [key, down] : held)
                if (down) g_inputs.push_back({ now, key.first, false, key.second });
        }
    }

    // safe mode: runs that used playback or speed control are treated as test runs
    void levelComplete() {
        bool old = m_isTestMode;
        if (g_botUsed) m_isTestMode = true;
        PlayLayer::levelComplete();
        m_isTestMode = old;
    }

    void onQuit() {
        g_mode = Mode::Idle;
        g_speed = 1.f;
        PlayLayer::onQuit();
    }
};

class $modify(CCScheduler) {
    void update(float dt) {
        if (PlayLayer::get() && g_speed != 1.f) {
            g_botUsed = true;
            dt *= g_speed;
        }
        CCScheduler::update(dt);
    }
};

class BotPopup : public geode::Popup {
    CCLabelBMFont* m_status = nullptr;
    geode::TextInput* m_input = nullptr;

    void addButton(char const* text, CCPoint pos, geode::Function<void()> fn) {
        auto spr = ButtonSprite::create(text);
        spr->setScale(.7f);
        auto btn = CCMenuItemExt::createSpriteExtra(spr, [fn = std::move(fn)](CCMenuItemSpriteExtra*) mutable { fn(); });
        btn->setPosition(pos);
        m_buttonMenu->addChild(btn);
    }

    void refresh() {
        char const* mode = g_mode == Mode::Record ? "RECORDING" : g_mode == Mode::Play ? "PLAYING" : "IDLE";
        m_status->setString(fmt::format("{}  |  {} inputs  |  speed {:.2f}x", mode, g_inputs.size(), g_speed).c_str());
    }

    static void toast(std::string const& text) {
        Notification::create(text)->show();
    }

    bool init() {
        if (!Popup::init(360.f, 240.f)) return false;
        this->setTitle("ReplayLab");

        m_status = CCLabelBMFont::create("", "bigFont.fnt");
        m_status->setScale(.4f);
        m_status->setPosition({ 180, 190 });
        m_mainLayer->addChild(m_status);

        addButton("Record", { 80, 155 }, [this] {
            g_inputs.clear();
            g_next = 0;
            g_mode = Mode::Record;
            refresh();
            toast("Restart the level to record");
        });
        addButton("Play", { 180, 155 }, [this] {
            if (g_inputs.empty()) return toast("Nothing to play");
            g_next = 0;
            g_mode = Mode::Play;
            refresh();
            toast("Restart the level to play");
        });
        addButton("Stop", { 280, 155 }, [this] { g_mode = Mode::Idle; refresh(); });

        m_input = geode::TextInput::create(220.f, "macro name");
        m_input->setCommonFilter(CommonFilter::Name);
        m_input->setString(g_name);
        m_input->setCallback([](std::string const& s) { g_name = s; });
        m_input->setPosition({ 180, 112 });
        m_mainLayer->addChild(m_input);

        addButton("Save", { 80, 72 }, [] { toast(saveMacro() ? "Saved" : "Could not save"); });
        addButton("Load", { 180, 72 }, [this] {
            toast(loadMacro() ? "Loaded" : "Could not load");
            refresh();
        });
        addButton("Next", { 280, 72 }, [this] {
            g_name = nextSavedName();
            m_input->setString(g_name);
        });

        addButton("Slower", { 80, 30 }, [this] { g_speed = std::max(.25f, g_speed - .25f); refresh(); });
        addButton("1x", { 180, 30 }, [this] { g_speed = 1.f; refresh(); });
        addButton("Faster", { 280, 30 }, [this] { g_speed = std::min(2.f, g_speed + .25f); refresh(); });

        refresh();
        return true;
    }

public:
    static BotPopup* create() {
        auto ret = new BotPopup();
        if (ret->init()) {
            ret->autorelease();
            return ret;
        }
        delete ret;
        return nullptr;
    }
};

class $modify(BotPauseLayer, PauseLayer) {
    void customSetup() {
        PauseLayer::customSetup();
        auto win = CCDirector::get()->getWinSize();
        auto menu = CCMenu::create();
        menu->setPosition({ win.width - 45.f, 45.f });
        auto spr = ButtonSprite::create("Bot");
        spr->setScale(.7f);
        auto btn = CCMenuItemExt::createSpriteExtra(spr, [](CCMenuItemSpriteExtra*) {
            BotPopup::create()->show();
        });
        menu->addChild(btn);
        this->addChild(menu, 20);
    }
};
