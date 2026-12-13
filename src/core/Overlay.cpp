#include "Overlay.hpp"
#include "Recorder.hpp"
#include "Store.hpp"
#include <algorithm>
#include <array>
#include <cmath>
#include <filesystem>

using namespace geode::prelude;

namespace rec {

namespace {
    using Scale9 = cocos2d::extension::CCScale9Sprite;

    bool s_enabled = false;
    Overlay* s_instance = nullptr;

    constexpr unsigned int kTouchBegan = 0;
    constexpr unsigned int kTouchMoved = 1;
    constexpr unsigned int kTouchEnded = 2;

    constexpr float kMargin = 8.f;
    constexpr float kDragThreshold = 6.f;
    constexpr float kTitleH = 28.f;
    constexpr float kInset = 6.f;
    constexpr float kPad = 8.f;
    constexpr float kStartH = 30.f;
    constexpr float kRowH = 24.f;
    constexpr float kGap = 4.f;
    constexpr float kContentW = 260.f;
    constexpr float kSideW = 76.f;
    constexpr float kPanelW = kSideW + kContentW;
    constexpr float kTabW = kSideW - kInset - kGap - 8.f;
    constexpr float kTabH = 26.f;
    constexpr float kBtnW = 28.f;
    constexpr float kValueW = 56.f;
    constexpr float kInfoRowH = 14.f;
    constexpr float kInfoValueW = 165.f;
    constexpr float kInfoScale = 0.5f;
    constexpr float kInfoRefresh = 0.5f;

    constexpr float kPressScale = 0.94f;
    constexpr float kIdleDelay = 1.f;
    constexpr float kMinFade = 0.5f;
    constexpr float kEaseSpeed = 16.f;
    constexpr float kFollowResponse = 0.15f;
    constexpr float kFollowDamping = 0.86f;
    constexpr float kOpenResponse = 0.45f;
    constexpr float kOpenDamping = 0.78f;
    constexpr float kCloseResponse = 0.3f;
    constexpr float kCloseDamping = 1.f;
    constexpr float kPressResponse = 0.12f;
    constexpr float kReleaseResponse = 0.35f;
    constexpr float kReleaseDamping = 0.7f;
    constexpr float kOpenFromScale = 0.3f;
    constexpr float kBubbleReturn = 0.2f;
    constexpr float kDimAlpha = 110.f;

    constexpr ccColor4B kBorderColor{90, 90, 105, 255};
    constexpr ccColor4B kTitleColor{18, 18, 22, 245};
    constexpr ccColor4B kContentColor{0, 0, 0, 120};
    constexpr ccColor4B kClearColor{0, 0, 0, 0};
    constexpr ccColor4B kButtonColor{70, 70, 80, 230};
    constexpr ccColor4B kStartColor{30, 150, 70, 235};
    constexpr ccColor4B kStopColor{200, 30, 30, 235};
    constexpr ccColor4B kValueColor{30, 30, 36, 230};
    constexpr ccColor4B kTabActiveColor{55, 105, 200, 240};
    constexpr std::array<char const*, 3> kTabNames{"Record", "Auto", "Info"};
    constexpr int kInfoTab = 2;
    constexpr ccColor4B kLockedColor{40, 40, 44, 140};
    constexpr ccColor4B kIdleBubble{0, 0, 0, 150};
    constexpr ccColor4B kRecBubble{200, 30, 30, 220};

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

    Scale9* makeBox(CCSize size, ccColor4B color) {
        auto box = Scale9::create("square02b_001.png");
        box->setAnchorPoint({0.f, 0.f});
        box->setContentSize(size);
        box->setColor({color.r, color.g, color.b});
        box->setOpacity(color.a);
        return box;
    }

    bool busy() {
        auto& r = Recorder::get();
        return r.isRecording() && !r.isSilent();
    }

    float ease(float dt, float speed) {
        return 1.f - std::exp(-dt * speed);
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

    m_winSize = CCDirector::get()->getWinSize();
    m_dim = CCLayerColor::create({0, 0, 0, 0}, m_winSize.width, m_winSize.height);
    this->addChild(m_dim, -1);

    buildBubble();
    buildPanel();

    auto& store = Store::get();
    if (store.has("bubble-x") && store.has("bubble-y")) {
        m_bubbleTarget = CCPoint((float)store.getFloat("bubble-x", 0), (float)store.getFloat("bubble-y", 0));
        m_bubblePos = m_bubbleTarget;
        m_placed = true;
    }
    if (store.has("panel-x") && store.has("panel-y")) {
        m_panelPos = CCPoint((float)store.getFloat("panel-x", 0), (float)store.getFloat("panel-y", 0));
    } else {
        m_panelPos = CCPoint((m_winSize.width - m_panelSize.width) / 2, (m_winSize.height - m_panelSize.height) / 2);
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
        w.locked = busy();
        setText(w, text);
        setColor(w, w.locked ? kLockedColor : kButtonColor);
    };
}

void Overlay::buildBubble() {
    m_bubble = CCNode::create();
    m_bubble->setContentSize(m_bubbleSize);
    m_bubble->setAnchorPoint({0.5f, 0.5f});

    m_bubbleBorder = makeBox(m_bubbleSize, kBorderColor);
    m_bubbleBg = makeBox(CCSize(m_bubbleSize.width - 3, m_bubbleSize.height - 3), kIdleBubble);
    m_bubbleBg->setPosition({1.5f, 1.5f});
    m_bubbleLabel = CCLabelBMFont::create("REC", "bigFont.fnt");
    m_bubbleLabel->setScale(0.45f);
    m_bubbleLabel->setPosition({m_bubbleSize.width / 2, m_bubbleSize.height / 2});

    m_bubble->addChild(m_bubbleBorder);
    m_bubble->addChild(m_bubbleBg, 1);
    m_bubble->addChild(m_bubbleLabel, 2);
    this->addChild(m_bubble);
}

void Overlay::addWidget(CCRect rect, float scale, std::function<void()> onTap, std::function<void(Widget&)> update) {
    Widget w;
    w.rect = rect;
    w.onTap = std::move(onTap);
    w.update = std::move(update);

    w.tab = m_buildTab;
    w.root = CCNode::create();
    w.root->setContentSize(rect.size);
    w.root->setAnchorPoint({0.5f, 0.5f});
    w.root->setPosition(rect.origin + CCPoint(rect.size.width / 2, rect.size.height / 2));

    w.bg = makeBox(rect.size, {255, 255, 255, 255});
    w.label = CCLabelBMFont::create("", "bigFont.fnt");
    w.label->setScale(scale);
    w.label->setPosition({rect.size.width / 2, rect.size.height / 2});
    w.root->addChild(w.bg);
    w.root->addChild(w.label, 1);

    (m_page ? m_page : m_panel)->addChild(w.root, 1);
    m_widgets.push_back(std::move(w));
}

void Overlay::addLabel(char const* text) {
    auto label = CCLabelBMFont::create(text, "bigFont.fnt");
    label->setScale(0.4f);
    label->setAnchorPoint({0.f, 0.5f});
    label->setPosition({kSideW + kInset + kPad, m_y + kRowH / 2});
    (m_page ? m_page : m_panel)->addChild(label, 1);
}

void Overlay::addInfoRow(char const* title, std::function<std::string()> value) {
    m_y -= kInfoRowH;

    auto name = CCLabelBMFont::create(title, "chatFont.fnt");
    name->setScale(kInfoScale);
    name->setAnchorPoint({0.f, 0.5f});
    name->setPosition({kSideW + kInset + kPad, m_y + kInfoRowH / 2});
    name->setColor({170, 170, 185});
    m_page->addChild(name, 1);

    auto text = CCLabelBMFont::create("", "chatFont.fnt");
    text->setAnchorPoint({1.f, 0.5f});
    text->setPosition({kPanelW - kInset - kPad, m_y + kInfoRowH / 2});
    m_page->addChild(text, 1);

    m_info.push_back({text, std::move(value), {}});
}

void Overlay::addInfoPage() {
    addInfoRow("Status", [] {
        auto& r = Recorder::get();
        if (!r.isRecording()) return std::string("Idle");
        int second = (int)(r.elapsedUs() / 1'000'000);
        return fmt::format("{} {:02}:{:02}", r.isSilent() ? "Auto record" : "Recording", second / 60, second % 60);
    });
    addInfoRow("Encoder", [] {
        auto encoder = Recorder::get().stats().encoder;
        return encoder.empty() ? std::string("-") : encoder;
    });
    addInfoRow("Settings", [] {
        auto cfg = loadConfig();
        return fmt::format("{} fps, {} Mb/s, {}{}", cfg.fps, cfg.bitrateMbps, cfg.codec, cfg.audio ? ", audio" : "");
    });
    addInfoRow("Capture FPS", [] {
        int fps = Recorder::get().stats().captureFps;
        return fps > 0 ? fmt::format("{}", fps) : std::string("-");
    });
    addInfoRow("Dropped", [] { return fmt::format("{}", Recorder::get().stats().dropped); });
    addInfoRow("Game FPS", [this] {
        return m_frameTime > 0.f ? fmt::format("{:.0f}", 1.f / m_frameTime) : std::string("-");
    });
    addInfoRow("Window", [] {
        auto size = CCDirector::get()->getOpenGLView()->getFrameSize();
        return fmt::format("{}x{}", (int)size.width, (int)size.height);
    });
    addInfoRow("Free space", [] {
        std::error_code ec;
        auto space = std::filesystem::space(loadConfig().outDir, ec);
        return ec ? std::string("-") : fmt::format("{:.1f} GB", space.available / 1073741824.0);
    });
    addInfoRow("Folder", [] {
        auto dir = loadConfig().outDir.u8string();
        return std::string(dir.begin(), dir.end());
    });
    addInfoRow("Version", [] {
#ifdef GEODE_IS_WINDOWS
        char const* platform = "Windows";
#elif defined(GEODE_IS_ANDROID)
        char const* platform = "Android";
#else
        char const* platform = "unsupported";
#endif
        return fmt::format("{}, {}@{}, {}", Mod::get()->getVersion().toVString(), VELOCE_BRANCH, VELOCE_COMMIT, platform);
    });
}

void Overlay::refreshInfo(float dt) {
    m_frameTime = m_frameTime > 0.f ? m_frameTime + (dt - m_frameTime) * 0.05f : dt;
    m_infoAge += dt;
    if (!m_open || m_tab != kInfoTab || m_infoAge < kInfoRefresh) return;
    m_infoAge = 0.f;

    for (auto& row : m_info) {
        auto value = row.value();
        if (value == row.shown) continue;
        row.shown = std::move(value);
        row.label->setString(row.shown.c_str());
        row.label->limitLabelWidth(kInfoValueW, kInfoScale, 0.1f);
    }
}

void Overlay::addStepperRow(char const* title, std::function<int64_t()> get, std::function<void(int64_t)> set, std::vector<int64_t> presets, std::function<std::string(int64_t)> format) {
    m_y -= kRowH;
    addLabel(title);

    auto step = [get, set, presets = std::move(presets)](int dir) { set(stepPreset(presets, get(), dir)); };
    float x = kPanelW - kInset - kPad - 2 * kBtnW - kValueW - 2 * kGap;
    addWidget(CCRect(x, m_y, kBtnW, kRowH), 0.5f, [step] { step(-1); }, control("-"));
    addWidget(CCRect(x + kBtnW + kGap, m_y, kValueW, kRowH), 0.4f, nullptr, [get, format](Widget& w) {
        setText(w, format(get()));
        setColor(w, kValueColor);
    });
    addWidget(CCRect(x + kBtnW + kValueW + 2 * kGap, m_y, kBtnW, kRowH), 0.5f, [step] { step(1); }, control("+"));
    m_y -= kGap;
}

void Overlay::addStepper(char const* title, char const* key, std::vector<int64_t> presets) {
    addStepperRow(title,
        [key] { return Mod::get()->getSettingValue<int64_t>(key); },
        [key](int64_t v) {
            Mod::get()->setSettingValue<int64_t>(key, v);
            saveSettings();
        },
        std::move(presets),
        [](int64_t v) { return fmt::format("{}", v); });
}

void Overlay::addAutoStepper(char const* title, int AutoRecord::*field, std::vector<int64_t> presets, std::function<std::string(int64_t)> format) {
    addStepperRow(title,
        [field] { return (int64_t)(loadAutoRecord().*field); },
        [field](int64_t v) {
            auto cfg = loadAutoRecord();
            cfg.*field = (int)v;
            storeAutoRecord(cfg);
        },
        std::move(presets),
        std::move(format));
}

void Overlay::addChoice(char const* title, char const* key, std::vector<std::string> options) {
    m_y -= kRowH;
    addLabel(title);

    float w = 2 * kBtnW + kValueW + 2 * kGap;
    addWidget(CCRect(kPanelW - kInset - kPad - w, m_y, w, kRowH), 0.4f, [key, options = std::move(options)] {
        auto mod = Mod::get();
        auto it = std::ranges::find(options, mod->getSettingValue<std::string>(key));
        size_t next = it == options.end() ? 0 : (size_t)(it - options.begin() + 1) % options.size();
        mod->setSettingValue<std::string>(key, options[next]);
        saveSettings();
    }, [key](Widget& w) {
        w.locked = busy();
        setText(w, Mod::get()->getSettingValue<std::string>(key));
        setColor(w, w.locked ? kLockedColor : kButtonColor);
    });
    m_y -= kGap;
}

void Overlay::addToggleRow(char const* title, std::function<bool()> get, std::function<void(bool)> set) {
    m_y -= kRowH;
    addLabel(title);

    float width = 2 * kBtnW + kValueW + 2 * kGap;
    addWidget(CCRect(kPanelW - kInset - kPad - width, m_y, width, kRowH), 0.4f, [get, set] { set(!get()); }, [get](Widget& w) {
        w.locked = busy();
        setText(w, get() ? "ON" : "OFF");
        setColor(w, w.locked ? kLockedColor : kButtonColor);
    });
    m_y -= kGap;
}

void Overlay::addToggle(char const* title, char const* key) {
    addToggleRow(title,
        [key] { return Mod::get()->getSettingValue<bool>(key); },
        [key](bool v) {
            Mod::get()->setSettingValue<bool>(key, v);
            saveSettings();
        });
}

void Overlay::addAutoToggle(char const* title, bool AutoRecord::*field) {
    addToggleRow(title,
        [field] { return loadAutoRecord().*field; },
        [field](bool v) {
            auto cfg = loadAutoRecord();
            cfg.*field = v;
            storeAutoRecord(cfg);
        });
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
    m_titleRect = CCRect(0, m_y, kPanelW - kTitleH, kTitleH);
    addWidget(m_titleRect, 0.45f, nullptr, [](Widget& w) {
        setText(w, "VELOCE");
        setColor(w, kClearColor);
    });
    addWidget(CCRect(kPanelW - kTitleH + 2, m_y + 4, kTitleH - 8, kTitleH - 8), 0.4f, [this] { m_open = false; }, [](Widget& w) {
        setText(w, "X");
        setColor(w, kButtonColor);
    });

    float top = m_y - kPad;
    float bottom = top;
    auto addPage = [&](std::function<void()> fill) {
        m_page = CCNode::create();
        m_panel->addChild(m_page, 1);
        m_pages.push_back(m_page);
        m_buildTab = (int)m_pages.size() - 1;
        m_y = top;
        fill();
        bottom = std::min(bottom, m_y);
    };

    addPage([this] {
        addStepper("FPS", "fps", {15, 24, 30, 45, 60, 90, 120, 144, 165, 240});
        addStepper("Bitrate Mb/s", "bitrate-mbps", {1, 2, 4, 6, 8, 10, 12, 16, 20, 25, 30, 40, 50, 60, 80, 100, 150, 200});
        addChoice("Codec", "codec", {"h264", "hevc"});
#ifdef GEODE_IS_WINDOWS
        addChoice("Encoder", "encoder", {"auto", "nvenc", "amf", "qsv", "software"});
#endif
        addToggle("Audio", "record-audio");
    });
    addPage([this] {
        addAutoToggle("Auto start", &AutoRecord::start);
        addAutoToggle("Save new best", &AutoRecord::saveBest);
        addAutoToggle("Save complete", &AutoRecord::saveComplete);
        addAutoStepper("Save run %", &AutoRecord::minPercent, {0, 10, 25, 50, 75, 90, 100}, [](int64_t v) {
            return v == 0 ? std::string("OFF") : fmt::format("{}%", v);
        });
        addAutoStepper("Keep last", &AutoRecord::keepLast, {0, 1, 2, 3, 5, 10, 20, 50}, [](int64_t v) {
            return v == 0 ? std::string("ALL") : fmt::format("{}", v);
        });
    });
    addPage([this] { addInfoPage(); });
    m_page = nullptr;
    m_buildTab = -1;

    for (size_t i = 0; i < kTabNames.size(); i++) {
        float y = top - (i + 1) * kTabH - i * kGap;
        addWidget(CCRect(kInset + 4.f, y, kTabW, kTabH), 0.36f, [this, i] { m_tab = (int)i; }, [this, i](Widget& w) {
            setText(w, kTabNames[i]);
            setColor(w, m_tab == (int)i ? kTabActiveColor : kValueColor);
        });
    }

    m_y = bottom - kPad - kStartH;
    addWidget(CCRect(kSideW + kInset + kPad, m_y, kContentW - 2 * (kInset + kPad), kStartH), 0.5f, [this] { startOrStop(); }, [](Widget& w) {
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
    m_y -= kPad + kInset;

    m_panelSize = CCSize(kPanelW, -m_y);
    for (auto child : m_panel->getChildrenExt()) {
        child->setPositionY(child->getPositionY() + m_panelSize.height);
    }
    for (auto& w : m_widgets) w.rect.origin.y += m_panelSize.height;
    m_titleRect.origin.y += m_panelSize.height;

    float bodyH = m_panelSize.height - kTitleH - kInset;
    auto side = makeBox(CCSize(kSideW - kInset - kGap, bodyH), kContentColor);
    side->setPosition({kInset, kInset});
    auto content = makeBox(CCSize(kPanelW - kSideW - kInset, bodyH), kContentColor);
    content->setPosition({kSideW, kInset});
    auto main = makeBox(CCSize(m_panelSize.width - 3, m_panelSize.height - 3), kTitleColor);
    main->setPosition({1.5f, 1.5f});
    auto border = makeBox(m_panelSize, kBorderColor);

    m_panel->addChild(side, -1);
    m_panel->addChild(content, -1);
    m_panel->addChild(main, -2);
    m_panel->addChild(border, -3);
    m_panel->setContentSize(m_panelSize);
    m_panel->setAnchorPoint({0.5f, 0.5f});
}

void Overlay::setEnabled(bool enabled) {
    s_enabled = enabled;
    if (!enabled && s_instance) s_instance->cancelTouch();
}

void Overlay::renderFrame() {
    if (!s_enabled) return;
    if (auto o = instance()) o->render();
}

bool Overlay::handleTouches(CCSet* touches, unsigned int type) {
    if (!s_enabled || !s_instance || !touches) return false;
    return s_instance->dispatch(touches, type);
}

bool Overlay::dispatch(CCSet* touches, unsigned int type) {
    std::vector<CCTouch*> list;
    for (auto it = touches->begin(); it != touches->end(); ++it) list.push_back(static_cast<CCTouch*>(*it));
    if (list.empty()) return false;

    for (auto touch : list) {
        bool consumed = false;
        if (type == kTouchBegan) {
            if (m_touchId < 0 && touchBegan(touch)) {
                m_touchId = touch->getID();
                consumed = true;
            }
        } else if (touch->getID() == m_touchId) {
            consumed = true;
            if (type == kTouchMoved) {
                touchMoved(touch);
            } else {
                if (type == kTouchEnded) touchEnded(touch);
                else cancelTouch();
                m_touchId = -1;
            }
        }
        if (consumed) touches->removeObject(touch);
    }
    return touches->count() == 0;
}

void Overlay::cancelTouch() {
    m_drag = Drag::None;
    m_pressed = -1;
    m_bubbleHeld = false;
    m_touchId = -1;
}

void Overlay::layout(float dt) {
    auto win = CCDirector::get()->getWinSize();
    if (win.width != m_winSize.width || win.height != m_winSize.height) {
        m_winSize = win;
        m_dim->setContentSize(win);
    }
    if (!m_placed) {
        m_bubbleTarget = CCPoint(win.width - m_bubbleSize.width - kMargin, kMargin);
        m_bubblePos = m_bubbleTarget;
        m_placed = true;
    }
    m_bubbleTarget = clampToScreen(m_bubbleTarget, m_bubbleSize);
    m_panelPos = clampToScreen(m_panelPos, m_panelSize);

    Spring sx{m_bubblePos.x, m_bubbleVel.x}, sy{m_bubblePos.y, m_bubbleVel.y};
    sx.step(m_bubbleTarget.x, dt, kFollowResponse, kFollowDamping);
    sy.step(m_bubbleTarget.y, dt, kFollowResponse, kFollowDamping);
    m_bubblePos = clampToScreen(CCPoint(sx.x, sy.x), m_bubbleSize);
    m_bubbleVel = CCPoint(sx.v, sy.v);

    m_bubble->setPosition(m_bubblePos + CCPoint(m_bubbleSize.width / 2, m_bubbleSize.height / 2));
}

void Overlay::animate(float dt) {
    float k = ease(dt, kEaseSpeed);
    auto& r = Recorder::get();
    bool recording = r.isRecording();

    if (m_open) m_openSpring.step(1.f, dt, kOpenResponse, kOpenDamping);
    else m_openSpring.step(0.f, dt, kCloseResponse, kCloseDamping);
    float open = m_openSpring.x;

    bool showPanel = open > 0.f;
    m_dim->setVisible(showPanel);
    m_dim->setOpacity((GLubyte)(kDimAlpha * std::clamp(open, 0.f, 1.f)));
    m_panel->setVisible(showPanel);
    auto from = m_bubblePos + CCPoint(m_bubbleSize.width / 2, m_bubbleSize.height / 2);
    auto to = m_panelPos + CCPoint(m_panelSize.width / 2, m_panelSize.height / 2);
    m_panel->setPosition(from + (to - from) * open);
    m_panel->setScale(kOpenFromScale + (1.f - kOpenFromScale) * open);

    m_bubble->setVisible(!m_open && open < kBubbleReturn);

    bool active = m_bubbleHeld || recording;
    m_idle = active ? 0.f : m_idle + dt;
    float fadeTarget = m_idle < kIdleDelay ? 1.f : kMinFade;
    m_bubbleFade += (fadeTarget - m_bubbleFade) * k;
    m_bubbleScale.step(m_bubbleHeld ? kPressScale : 1.f, dt, m_bubbleHeld ? kPressResponse : kReleaseResponse, m_bubbleHeld ? 1.f : kReleaseDamping);
    m_bubble->setScale(m_bubbleScale.x);
    m_bubbleBorder->setOpacity((GLubyte)(255.f * m_bubbleFade));
    m_bubbleBg->setOpacity((GLubyte)(m_bubbleAlpha * m_bubbleFade));
    m_bubbleLabel->setOpacity((GLubyte)(255.f * m_bubbleFade));

    int second = recording ? (int)(r.elapsedUs() / 1'000'000) : 0;
    if (recording != m_shownRecording || second != m_shownSecond) {
        m_shownRecording = recording;
        m_shownSecond = second;
        auto color = recording ? kRecBubble : kIdleBubble;
        m_bubbleLabel->setString(recording ? fmt::format("{:02}:{:02}", second / 60, second % 60).c_str() : "REC");
        m_bubbleBg->setColor({color.r, color.g, color.b});
        m_bubbleAlpha = color.a;
    }

    if (!showPanel) return;
    for (size_t i = 0; i < m_pages.size(); i++) m_pages[i]->setVisible((int)i == m_tab);
    for (size_t i = 0; i < m_widgets.size(); i++) {
        auto& w = m_widgets[i];
        if (w.tab >= 0 && w.tab != m_tab) continue;
        if (w.update) w.update(w);
        bool down = (int)i == m_pressed && !w.locked;
        w.scale.step(down ? kPressScale : 1.f, dt, down ? kPressResponse : kReleaseResponse, down ? 1.f : kReleaseDamping);
        w.root->setScale(w.scale.x);
    }
}

void Overlay::render() {
    float dt = std::min(CCDirector::get()->getActualDeltaTime(), 0.1f);
    layout(dt);
    animate(dt);
    refreshInfo(dt);
    this->visit();
}

bool Overlay::touchBegan(CCTouch* touch) {
    auto p = touch->getLocation();
    m_touchStart = p;
    m_dragged = false;
    m_pressed = -1;
    m_drag = Drag::None;

    if (m_open) {
        auto local = p - m_panelPos;
        if (!CCRect(0, 0, m_panelSize.width, m_panelSize.height).containsPoint(local)) return true;
        for (size_t i = 0; i < m_widgets.size(); i++) {
            if (m_widgets[i].tab >= 0 && m_widgets[i].tab != m_tab) continue;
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
    m_bubbleHeld = true;
    return true;
}

void Overlay::touchMoved(CCTouch* touch) {
    if (m_drag == Drag::None) return;
    auto p = touch->getLocation();
    if (!m_dragged && ccpDistance(p, m_touchStart) < kDragThreshold) return;
    m_dragged = true;
    if (m_drag == Drag::Bubble) m_bubbleTarget = clampToScreen(p - m_grab, m_bubbleSize);
    else m_panelPos = clampToScreen(p - m_grab, m_panelSize);
}

void Overlay::touchEnded(CCTouch* touch) {
    auto drag = std::exchange(m_drag, Drag::None);
    auto pressed = std::exchange(m_pressed, -1);
    m_bubbleHeld = false;

    if (pressed >= 0) {
        auto& w = m_widgets[pressed];
        if (!w.locked && w.rect.containsPoint(touch->getLocation() - m_panelPos)) w.onTap();
        return;
    }
    if (drag == Drag::None) return;

    if (m_dragged) {
        auto pos = drag == Drag::Bubble ? m_bubbleTarget : m_panelPos;
        auto prefix = drag == Drag::Bubble ? "bubble" : "panel";
        auto& store = Store::get();
        store.setFloat(fmt::format("{}-x", prefix), pos.x, false);
        store.setFloat(fmt::format("{}-y", prefix), pos.y, false);
        store.flush();
    } else if (drag == Drag::Bubble) {
        m_open = true;
    }
}

}
