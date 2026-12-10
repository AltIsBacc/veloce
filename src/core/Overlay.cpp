#include "Overlay.hpp"
#include "Recorder.hpp"
#include <algorithm>

using namespace geode::prelude;

namespace rec {

namespace {
    bool s_enabled = false;
    Overlay* s_instance = nullptr;

    constexpr float kMargin = 8.f;
    constexpr float kDragThreshold = 6.f;
    constexpr float kPanelW = 240.f;
    constexpr float kTitleH = 26.f;
    constexpr float kPad = 8.f;
    constexpr float kStartH = 30.f;
    constexpr float kRowH = 24.f;
    constexpr float kGap = 4.f;
    constexpr float kBtnW = 28.f;
    constexpr float kValueW = 56.f;

    constexpr ccColor4B kTitleColor{20, 20, 24, 235};
    constexpr ccColor4B kPanelColor{0, 0, 0, 170};
    constexpr ccColor4B kButtonColor{70, 70, 80, 230};
    constexpr ccColor4B kStartColor{30, 150, 70, 235};
    constexpr ccColor4B kStopColor{200, 30, 30, 235};
    constexpr ccColor4B kValueColor{30, 30, 36, 230};
    constexpr ccColor4B kLockedColor{40, 40, 44, 140};

    int64_t stepPreset(std::vector<int64_t> const& presets, int64_t cur, int dir) {
        if (dir > 0) {
            for (auto v : presets) if (v > cur) return v;
            return presets.back();
        }
        for (auto it = presets.rbegin(); it != presets.rend(); ++it) if (*it < cur) return *it;
        return presets.front();
    }

    CCPoint clampToScreen(CCPoint p, CCSize size) {
        auto win = CCDirector::get()->getWinSize();
        return {
            std::clamp(p.x, 0.f, std::max(0.f, win.width - size.width)),
            std::clamp(p.y, 0.f, std::max(0.f, win.height - size.height)),
        };
    }
}

Overlay* Overlay::instance() {
    if (!s_instance) {
        auto o = new Overlay();
        if (!o->init()) {
            delete o;
            return nullptr;
        }
        o->autorelease();
        o->retain();
        s_instance = o;
    }
    return s_instance;
}

bool Overlay::init() {
    if (!CCNode::init()) return false;

    m_bubble = CCNode::create();
    m_bubbleBg = CCLayerColor::create({0, 0, 0, 150}, m_bubbleSize.width, m_bubbleSize.height);
    m_bubbleLabel = CCLabelBMFont::create("REC", "bigFont.fnt");
    m_bubbleLabel->setScale(0.4f);
    m_bubbleLabel->setPosition({m_bubbleSize.width / 2, m_bubbleSize.height / 2});
    m_bubble->addChild(m_bubbleBg);
    m_bubble->addChild(m_bubbleLabel);
    m_bubble->setContentSize(m_bubbleSize);
    this->addChild(m_bubble);

    buildPanel();

    auto mod = Mod::get();
    if (mod->hasSavedValue("bubble-x") && mod->hasSavedValue("bubble-y")) {
        m_bubblePos = {mod->getSavedValue<float>("bubble-x"), mod->getSavedValue<float>("bubble-y")};
        m_placed = true;
    }
    if (mod->hasSavedValue("panel-x") && mod->hasSavedValue("panel-y")) {
        m_panelPos = {mod->getSavedValue<float>("panel-x"), mod->getSavedValue<float>("panel-y")};
    } else {
        auto win = CCDirector::get()->getWinSize();
        m_panelPos = {(win.width - m_panelSize.width) / 2, (win.height - m_panelSize.height) / 2};
    }
    return true;
}

void Overlay::setText(Widget& w, std::string const& text) {
    if (w.shownText == text) return;
    w.shownText = text;
    w.label->setString(text.c_str());
}

void Overlay::setColor(Widget& w, ccColor4B color) {
    w.bg->setColor({color.r, color.g, color.b});
    w.bg->setOpacity(color.a);
}

std::function<void(Overlay::Widget&)> Overlay::control(std::string text) {
    return [text = std::move(text)](Widget& w) {
        w.locked = Recorder::get().isRecording();
        setText(w, text);
        setColor(w, w.locked ? kLockedColor : kButtonColor);
    };
}

void Overlay::addWidget(CCRect rect, float scale, std::function<void()> onTap, std::function<void(Widget&)> update) {
    Widget w;
    w.rect = rect;
    w.onTap = std::move(onTap);
    w.update = std::move(update);
    w.bg = CCLayerColor::create({255, 255, 255, 255}, rect.size.width, rect.size.height);
    w.bg->setPosition(rect.origin);
    w.label = CCLabelBMFont::create("", "bigFont.fnt");
    w.label->setScale(scale);
    w.label->setPosition(rect.origin + CCPoint{rect.size.width / 2, rect.size.height / 2});
    m_panel->addChild(w.bg);
    m_panel->addChild(w.label);
    m_widgets.push_back(std::move(w));
}

void Overlay::addLabel(char const* text) {
    auto label = CCLabelBMFont::create(text, "bigFont.fnt");
    label->setScale(0.4f);
    label->setAnchorPoint({0.f, 0.5f});
    label->setPosition({kPad, m_y + kRowH / 2});
    m_panel->addChild(label);
}

void Overlay::addStepper(char const* title, char const* key, std::vector<int64_t> presets) {
    m_y -= kRowH;
    addLabel(title);

    auto step = [key, presets = std::move(presets)](int dir) {
        auto mod = Mod::get();
        mod->setSettingValue<int64_t>(key, stepPreset(presets, mod->getSettingValue<int64_t>(key), dir));
    };
    float x = kPanelW - kPad - 2 * kBtnW - kValueW - 2 * kGap;
    addWidget(CCRect(x, m_y, kBtnW, kRowH), 0.5f, [step] { step(-1); }, control("-"));
    addWidget(CCRect(x + kBtnW + kGap, m_y, kValueW, kRowH), 0.4f, nullptr, [key](Widget& w) {
        setText(w, fmt::format("{}", Mod::get()->getSettingValue<int64_t>(key)));
        setColor(w, kValueColor);
    });
    addWidget(CCRect(x + kBtnW + kValueW + 2 * kGap, m_y, kBtnW, kRowH), 0.5f, [step] { step(1); }, control("+"));
    m_y -= kGap;
}

void Overlay::addChoice(char const* title, char const* key, std::vector<std::string> options) {
    m_y -= kRowH;
    addLabel(title);

    float w = 2 * kBtnW + kValueW + 2 * kGap;
    addWidget(CCRect(kPanelW - kPad - w, m_y, w, kRowH), 0.4f, [key, options = std::move(options)] {
        auto mod = Mod::get();
        auto it = std::ranges::find(options, mod->getSettingValue<std::string>(key));
        size_t next = it == options.end() ? 0 : (size_t)(it - options.begin() + 1) % options.size();
        mod->setSettingValue<std::string>(key, options[next]);
    }, [key](Widget& w) {
        w.locked = Recorder::get().isRecording();
        setText(w, Mod::get()->getSettingValue<std::string>(key));
        setColor(w, w.locked ? kLockedColor : kButtonColor);
    });
    m_y -= kGap;
}

void Overlay::startOrStop() {
    auto& r = Recorder::get();
    if (r.isRecording()) {
        r.stop();
        return;
    }
    r.start();
    if (r.isRecording()) m_open = false;
}

void Overlay::buildPanel() {
    m_panel = CCNode::create();
    this->addChild(m_panel);

    m_y = -kTitleH;
    m_titleRect = CCRect(0, m_y, kPanelW, kTitleH);
    addWidget(m_titleRect, 0.4f, nullptr, [](Widget& w) {
        setText(w, "VELOCE");
        setColor(w, kTitleColor);
    });
    addWidget(CCRect(kPanelW - kTitleH, m_y, kTitleH, kTitleH), 0.4f, [this] { m_open = false; }, [](Widget& w) {
        setText(w, "X");
        setColor(w, kTitleColor);
    });

    m_y -= kPad;
    addStepper("FPS", "fps", {15, 24, 30, 45, 60, 90, 120, 144, 165, 240});
    addStepper("Bitrate Mb/s", "bitrate-mbps", {1, 2, 4, 6, 8, 10, 12, 16, 20, 25, 30, 40, 50, 60, 80, 100, 150, 200});
    addChoice("Codec", "codec", {"h264", "hevc"});
#ifdef GEODE_IS_WINDOWS
    addChoice("Encoder", "encoder", {"auto", "nvenc", "amf", "qsv", "software"});
#endif

    m_y -= kPad + kStartH;
    addWidget(CCRect(kPad, m_y, kPanelW - 2 * kPad, kStartH), 0.5f, [this] { startOrStop(); }, [](Widget& w) {
        auto& r = Recorder::get();
        if (!r.isRecording()) {
            setText(w, "START");
            setColor(w, kStartColor);
            return;
        }
        int second = (int)(r.elapsedUs() / 1'000'000);
        setText(w, fmt::format("STOP {:02}:{:02}", second / 60, second % 60));
        setColor(w, kStopColor);
    });
    m_y -= kPad;

    m_panelSize = {kPanelW, -m_y};
    for (auto child : m_panel->getChildrenExt()) {
        child->setPositionY(child->getPositionY() + m_panelSize.height);
    }
    for (auto& w : m_widgets) w.rect.origin.y += m_panelSize.height;
    m_titleRect.origin.y += m_panelSize.height;

    m_panel->addChild(CCLayerColor::create(kPanelColor, m_panelSize.width, m_panelSize.height), -1);
}

void Overlay::setEnabled(bool enabled) {
    s_enabled = enabled;
    if (!enabled && s_instance) s_instance->detach();
}

void Overlay::renderFrame() {
    if (!s_enabled) return;
    if (auto o = instance()) o->render();
}

void Overlay::attach() {
    if (m_attached) return;
    CCDirector::get()->getTouchDispatcher()->addTargetedDelegate(this, -9999, true);
    m_attached = true;
}

void Overlay::detach() {
    if (!m_attached) return;
    CCDirector::get()->getTouchDispatcher()->removeDelegate(this);
    m_attached = false;
    m_drag = Drag::None;
    m_pressed = -1;
}

void Overlay::layout() {
    if (!m_placed) {
        auto win = CCDirector::get()->getWinSize();
        m_bubblePos = {win.width - m_bubbleSize.width - kMargin, kMargin};
        m_placed = true;
    }
    m_bubblePos = clampToScreen(m_bubblePos, m_bubbleSize);
    m_panelPos = clampToScreen(m_panelPos, m_panelSize);
    m_bubble->setPosition(m_bubblePos);
    m_bubble->setVisible(!m_open);
    m_panel->setPosition(m_panelPos);
    m_panel->setVisible(m_open);
}

void Overlay::render() {
    attach();
    layout();

    auto& r = Recorder::get();
    bool recording = r.isRecording();
    int second = recording ? (int)(r.elapsedUs() / 1'000'000) : 0;
    if (recording != m_shownRecording || second != m_shownSecond) {
        m_shownRecording = recording;
        m_shownSecond = second;
        m_bubbleLabel->setString(recording ? fmt::format("{:02}:{:02}", second / 60, second % 60).c_str() : "REC");
        m_bubbleBg->setColor(recording ? ccColor3B{200, 30, 30} : ccColor3B{0, 0, 0});
        m_bubbleBg->setOpacity(recording ? 220 : 150);
    }
    if (m_open) {
        for (auto& w : m_widgets) {
            if (w.update) w.update(w);
        }
    }
    this->visit();
}

bool Overlay::ccTouchBegan(CCTouch* touch, CCEvent*) {
    if (!s_enabled) return false;
    auto p = touch->getLocation();
    m_touchStart = p;
    m_dragged = false;
    m_pressed = -1;
    m_drag = Drag::None;

    if (m_open) {
        auto local = p - m_panelPos;
        if (!CCRect(0, 0, m_panelSize.width, m_panelSize.height).containsPoint(local)) return false;
        for (size_t i = 0; i < m_widgets.size(); i++) {
            if (m_widgets[i].onTap && m_widgets[i].rect.containsPoint(local)) {
                m_pressed = (int)i;
                return true;
            }
        }
        if (m_titleRect.containsPoint(local)) {
            m_drag = Drag::Panel;
            m_grab = local;
        }
        return true;
    }

    if (!CCRect(m_bubblePos.x, m_bubblePos.y, m_bubbleSize.width, m_bubbleSize.height).containsPoint(p)) return false;
    m_drag = Drag::Bubble;
    m_grab = p - m_bubblePos;
    return true;
}

void Overlay::ccTouchMoved(CCTouch* touch, CCEvent*) {
    if (m_drag == Drag::None) return;
    auto p = touch->getLocation();
    if (!m_dragged && ccpDistance(p, m_touchStart) < kDragThreshold) return;
    m_dragged = true;
    if (m_drag == Drag::Bubble) m_bubblePos = clampToScreen(p - m_grab, m_bubbleSize);
    else m_panelPos = clampToScreen(p - m_grab, m_panelSize);
}

void Overlay::ccTouchEnded(CCTouch* touch, CCEvent*) {
    auto drag = std::exchange(m_drag, Drag::None);
    auto pressed = std::exchange(m_pressed, -1);

    if (pressed >= 0) {
        auto& w = m_widgets[pressed];
        if (!w.locked && w.rect.containsPoint(touch->getLocation() - m_panelPos)) w.onTap();
        return;
    }
    if (drag == Drag::None) return;

    auto mod = Mod::get();
    if (m_dragged) {
        auto& pos = drag == Drag::Bubble ? m_bubblePos : m_panelPos;
        auto prefix = drag == Drag::Bubble ? "bubble" : "panel";
        mod->setSavedValue<float>(fmt::format("{}-x", prefix), pos.x);
        mod->setSavedValue<float>(fmt::format("{}-y", prefix), pos.y);
    } else if (drag == Drag::Bubble) {
        m_open = true;
    }
}

void Overlay::ccTouchCancelled(CCTouch*, CCEvent*) {
    m_drag = Drag::None;
    m_pressed = -1;
}

}
