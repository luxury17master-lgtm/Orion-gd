#include <Geode/Geode.hpp>
#include <Geode/modify/CCScheduler.hpp>
#include <Geode/modify/LevelInfoLayer.hpp>
#include <Geode/modify/LevelBrowserLayer.hpp>
#include <Geode/modify/PlayLayer.hpp>
#include <Geode/modify/EndLevelLayer.hpp>
#include <Geode/modify/FLAlertLayer.hpp>
#include <Geode/modify/MenuLayer.hpp>

#include <algorithm>
#include <chrono>
#include <string>

using namespace geode::prelude;

// ───────────────────────── Estado y ajustes ─────────────────────────

namespace orion {
    enum Opt { Enter, Play, Msg, ExitLevel, PageChange, ExitList, COUNT };

    inline const char* KEYS[COUNT] = {
        "enter", "play", "msg", "exit-level", "page", "exit-list"
    };
    inline const char* NAMES[COUNT] = {
        "Entrada al nivel", "Play al nivel", "Aceptar mensajes",
        "Salida del nivel", "Cambio de pagina", "Salida a la lista"
    };

    constexpr float MIN_SPEED = 1.f;
    constexpr float MAX_SPEED = 5.f;
    constexpr float STEP = 0.5f;

    inline bool enabled() {
        return Mod::get()->getSavedValue<bool>("enabled", false);
    }
    inline float factor(int i) {
        return Mod::get()->getSavedValue<float>(KEYS[i], 1.f);
    }
    inline void setFactor(int i, float v) {
        Mod::get()->setSavedValue<float>(KEYS[i], v);
    }

    // Aceleracion temporal: sube el timeScale del scheduler y lo restaura
    // cuando pasa el tiempo real indicado (o antes, con endBoost()).
    struct BoostState {
        bool active = false;
        float prev = 1.f;
        std::chrono::steady_clock::time_point until;
    };
    inline BoostState g;

    inline void endBoost() {
        if (!g.active) return;
        g.active = false;
        CCDirector::get()->getScheduler()->setTimeScale(g.prev);
    }

    inline void boost(int opt, float realSeconds, bool force = false) {
        if (!enabled()) return;
        float f = factor(opt);
        if (f <= 1.01f) return;
        if (g.active && !force) return;
        auto sched = CCDirector::get()->getScheduler();
        if (!g.active) g.prev = sched->getTimeScale();
        g.active = true;
        g.until = std::chrono::steady_clock::now() +
            std::chrono::milliseconds(static_cast<int>(realSeconds * 1000.f));
        sched->setTimeScale(f);
    }

    inline void collectText(CCNode* node, std::string& out) {
        if (!node) return;
        if (auto l = typeinfo_cast<CCLabelBMFont*>(node)) {
            out += l->getString();
            out += ' ';
        }
        for (auto child : CCArrayExt<CCNode*>(node->getChildren())) {
            collectText(child, out);
        }
    }
}

// ───────────────────────── Hooks ─────────────────────────

class $modify(OrionScheduler, CCScheduler) {
    void update(float dt) {
        if (orion::g.active &&
            std::chrono::steady_clock::now() >= orion::g.until) {
            orion::endBoost();
        }
        CCScheduler::update(dt);
    }
};

class $modify(OrionInfo, LevelInfoLayer) {
    bool init(GJGameLevel* level, bool challenge) {
        if (!LevelInfoLayer::init(level, challenge)) return false;
        orion::boost(orion::Enter, 1.0f);
        return true;
    }
    void onPlay(CCObject* sender) {
        orion::boost(orion::Play, 8.0f, true);
        LevelInfoLayer::onPlay(sender);
    }
    void onBack(CCObject* sender) {
        orion::boost(orion::ExitList, 1.0f, true);
        LevelInfoLayer::onBack(sender);
    }
};

class $modify(OrionPlay, PlayLayer) {
    void setupHasCompleted() {
        PlayLayer::setupHasCompleted();
        orion::endBoost();
    }
    void onQuit() {
        orion::boost(orion::ExitLevel, 2.0f, true);
        PlayLayer::onQuit();
    }
};

// Salida desde la pantalla "Level Complete" (boton de menu)
class $modify(OrionEnd, EndLevelLayer) {
    void onMenu(CCObject* sender) {
        orion::boost(orion::ExitLevel, 2.0f, true);
        EndLevelLayer::onMenu(sender);
    }
};

class $modify(OrionBrowser, LevelBrowserLayer) {
    void onNextPage(CCObject* sender) {
        orion::boost(orion::PageChange, 1.2f, true);
        LevelBrowserLayer::onNextPage(sender);
    }
    void onPrevPage(CCObject* sender) {
        orion::boost(orion::PageChange, 1.2f, true);
        LevelBrowserLayer::onPrevPage(sender);
    }
};

class $modify(OrionAlert, FLAlertLayer) {
    void show() {
        FLAlertLayer::show();
        if (!orion::enabled() || !m_button2) return;
        float f = orion::factor(orion::Msg);
        if (f <= 1.01f) return;

        auto scene = CCDirector::get()->getRunningScene();
        if (!scene) return;
        if (!scene->getChildByType<LevelInfoLayer>(0) &&
            !scene->getChildByType<PlayLayer>(0)) return;

        std::string text;
        orion::collectText(m_mainLayer, text);
        std::transform(text.begin(), text.end(), text.begin(),
            [](unsigned char c) { return std::tolower(c); });
        // Mensajes de "no song" y "high object count"
        if (text.find("song") == std::string::npos &&
            text.find("object") == std::string::npos) return;

        this->scheduleOnce(schedule_selector(OrionAlert::autoAccept), 1.f / f);
    }
    void autoAccept(float) {
        if (m_button2) m_button2->activate();
    }
};

// ───────────────────────── Overlay (boton + panel) ─────────────────────────

class OrionOverlay : public CCLayer {
protected:
    CCNode* m_button = nullptr;
    CCNode* m_panel = nullptr;
    CCScale9Sprite* m_bg = nullptr;
    CCNode* m_rows = nullptr;
    CCMenuItemToggler* m_toggler = nullptr;
    CCLabelBMFont* m_values[orion::COUNT] = {};
    bool m_open = false;
    bool m_dragging = false;
    CCPoint m_startTouch;
    CCPoint m_grabOffset;

    static constexpr float PANEL_W = 240.f;
    static constexpr float HEADER_H = 40.f;
    static constexpr float ROW_H = 26.f;
    static constexpr float BTN_R = 20.f;

    float rowsHeight() const { return ROW_H * orion::COUNT + 8.f; }

    bool init() override {
        if (!CCLayer::init()) return false;
        this->setID("orion-overlay"_spr);

        auto win = CCDirector::get()->getWinSize();

        // Boton flotante
        m_button = CCNode::create();
        auto circle = CCSprite::createWithSpriteFrameName("GJ_button_01.png");
        circle->setScale(0.9f);
        m_button->addChild(circle);
        auto lbl = CCLabelBMFont::create("O", "bigFont.fnt");
        lbl->setScale(0.6f);
        m_button->addChild(lbl);
        float bx = Mod::get()->getSavedValue<float>("btn-x", 40.f);
        float by = Mod::get()->getSavedValue<float>("btn-y", win.height - 40.f);
        m_button->setPosition(clampToScreen({bx, by}));
        this->addChild(m_button, 10);

        buildPanel(win);
        m_panel->setVisible(false);

        this->setTouchEnabled(true);
        this->setTouchMode(kCCTouchesOneByOne);
        return true;
    }

    CCPoint clampToScreen(CCPoint p) {
        auto win = CCDirector::get()->getWinSize();
        p.x = std::clamp(p.x, BTN_R, win.width - BTN_R);
        p.y = std::clamp(p.y, BTN_R, win.height - BTN_R);
        return p;
    }

    void buildPanel(CCSize win) {
        m_panel = CCNode::create();
        m_panel->setPosition({win.width / 2.f, win.height - 10.f});
        this->addChild(m_panel, 5);

        float fullH = HEADER_H + rowsHeight();
        m_bg = CCScale9Sprite::create("square02_001.png");
        m_bg->setOpacity(200);
        m_bg->setAnchorPoint({0.5f, 1.f});
        m_bg->setContentSize({PANEL_W, HEADER_H});
        m_panel->addChild(m_bg);
        (void)fullH;

        // Logo del mod
        if (auto logo = CCSprite::create("logo.png"_spr)) {
            logo->setScale(30.f / logo->getContentHeight());
            logo->setAnchorPoint({0.f, 0.5f});
            logo->setPosition({-PANEL_W / 2.f + 8.f, -HEADER_H / 2.f});
            m_panel->addChild(logo, 2);
        }

        // Interruptor Orion
        auto menu = CCMenu::create();
        menu->setPosition({0.f, 0.f});
        m_panel->addChild(menu, 3);

        auto title = CCLabelBMFont::create("Orión", "bigFont.fnt");
        title->setScale(0.55f);
        title->setAnchorPoint({1.f, 0.5f});
        title->setPosition({PANEL_W / 2.f - 48.f, -HEADER_H / 2.f});
        m_panel->addChild(title, 3);

        m_toggler = CCMenuItemToggler::createWithStandardSprites(
            this, menu_selector(OrionOverlay::onToggle), 0.7f);
        m_toggler->setPosition({PANEL_W / 2.f - 24.f, -HEADER_H / 2.f});
        m_toggler->toggle(orion::enabled());
        menu->addChild(m_toggler);

        // Filas de opciones
        m_rows = CCNode::create();
        m_panel->addChild(m_rows, 2);
        auto rowMenu = CCMenu::create();
        rowMenu->setPosition({0.f, 0.f});
        m_rows->addChild(rowMenu, 3);

        for (int i = 0; i < orion::COUNT; i++) {
            float y = -HEADER_H - ROW_H * (i + 0.5f) - 2.f;

            auto name = CCLabelBMFont::create(orion::NAMES[i], "chatFont.fnt");
            name->setScale(0.65f);
            name->setAnchorPoint({0.f, 0.5f});
            name->setPosition({-PANEL_W / 2.f + 10.f, y});
            m_rows->addChild(name);

            auto minus = CCMenuItemSpriteExtra::create(
                ButtonSprite::create("-", 24, true, "goldFont.fnt", "GJ_button_04.png", 22.f, 0.6f),
                this, menu_selector(OrionOverlay::onMinus));
            minus->setTag(i);
            minus->setPosition({PANEL_W / 2.f - 70.f, y});
            rowMenu->addChild(minus);

            m_values[i] = CCLabelBMFont::create("1.0x", "bigFont.fnt");
            m_values[i]->setScale(0.38f);
            m_values[i]->setPosition({PANEL_W / 2.f - 42.f, y});
            m_rows->addChild(m_values[i]);

            auto plus = CCMenuItemSpriteExtra::create(
                ButtonSprite::create("+", 24, true, "goldFont.fnt", "GJ_button_04.png", 22.f, 0.6f),
                this, menu_selector(OrionOverlay::onPlus));
            plus->setTag(i);
            plus->setPosition({PANEL_W / 2.f - 14.f, y});
            rowMenu->addChild(plus);

            refreshValue(i);
        }

        applyEnabled(orion::enabled(), false);
    }

    void refreshValue(int i) {
        m_values[i]->setString(fmt::format("{:.1f}x", orion::factor(i)).c_str());
    }

    void applyEnabled(bool on, bool animate) {
        m_rows->stopAllActions();
        m_bg->setContentSize({PANEL_W, HEADER_H + (on ? rowsHeight() : 0.f)});
        if (on) {
            m_rows->setVisible(true);
            if (animate) {
                // Las filas cuelgan hacia abajo desde el borde superior del panel
                // (origen del nodo), asi que al escalar en Y "se despliegan".
                m_rows->setScaleY(0.f);
                m_rows->runAction(CCEaseBackOut::create(CCScaleTo::create(0.3f, 1.f, 1.f)));
            } else {
                m_rows->setScaleY(1.f);
            }
        } else {
            m_rows->setVisible(false);
        }
    }

    void onToggle(CCObject*) {
        // En Geode, isToggled() aun devuelve el estado anterior al pulsar.
        bool on = !m_toggler->isToggled();
        Mod::get()->setSavedValue<bool>("enabled", on);
        if (!on) orion::endBoost();
        applyEnabled(on, true);
    }

    void onMinus(CCObject* s) { step(static_cast<CCNode*>(s)->getTag(), -orion::STEP); }
    void onPlus(CCObject* s) { step(static_cast<CCNode*>(s)->getTag(), orion::STEP); }

    void step(int i, float d) {
        float v = std::clamp(orion::factor(i) + d, orion::MIN_SPEED, orion::MAX_SPEED);
        orion::setFactor(i, v);
        refreshValue(i);
    }

    // ── Toques: arrastrar el boton, tocar = abrir/cerrar ──
    void registerWithTouchDispatcher() override {
        CCDirector::get()->getTouchDispatcher()->addTargetedDelegate(this, -500, true);
    }

    bool hitsButton(CCTouch* t) {
        auto p = this->convertToNodeSpace(t->getLocation());
        return ccpDistance(p, m_button->getPosition()) <= BTN_R + 4.f;
    }

    bool ccTouchBegan(CCTouch* t, CCEvent*) override {
        if (!hitsButton(t)) return false;
        m_dragging = false;
        m_startTouch = t->getLocation();
        m_grabOffset = this->convertToNodeSpace(t->getLocation()) - m_button->getPosition();
        return true;
    }

    void ccTouchMoved(CCTouch* t, CCEvent*) override {
        auto loc = t->getLocation();
        if (!m_dragging && ccpDistance(loc, m_startTouch) > 8.f) m_dragging = true;
        if (m_dragging) {
            m_button->setPosition(clampToScreen(this->convertToNodeSpace(loc) - m_grabOffset));
        }
    }

    void ccTouchEnded(CCTouch*, CCEvent*) override {
        if (m_dragging) {
            auto p = m_button->getPosition();
            Mod::get()->setSavedValue<float>("btn-x", p.x);
            Mod::get()->setSavedValue<float>("btn-y", p.y);
        } else {
            m_open = !m_open;
            m_panel->setVisible(m_open);
        }
        m_dragging = false;
    }

    void ccTouchCancelled(CCTouch*, CCEvent*) override { m_dragging = false; }

public:
    static OrionOverlay* create() {
        auto ret = new OrionOverlay();
        if (ret && ret->init()) {
            ret->autorelease();
            return ret;
        }
        CC_SAFE_DELETE(ret);
        return nullptr;
    }
};

// Crear el overlay una sola vez y mantenerlo entre escenas.
class $modify(OrionMenu, MenuLayer) {
    bool init() {
        if (!MenuLayer::init()) return false;
        static bool created = false;
        if (!created) {
            created = true;
            auto overlay = OrionOverlay::create();
            if (overlay) SceneManager::get()->keepAcrossScenes(overlay);
        }
        return true;
    }
};
