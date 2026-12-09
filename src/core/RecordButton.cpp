#include "RecordButton.hpp"
#include "Recorder.hpp"

using namespace geode::prelude;

namespace rec {

namespace {
    bool s_enabled = false;
    RecordButton* s_instance = nullptr;
}

RecordButton* RecordButton::instance() {
    if (!s_instance) {
        auto b = new RecordButton();
        if (!b->init()) {
            delete b;
            return nullptr;
        }
        b->autorelease();
        b->retain();
        s_instance = b;
    }
    return s_instance;
}

bool RecordButton::init() {
    if (!CCNode::init()) return false;

    m_bg = CCLayerColor::create({0, 0, 0, 150}, m_size.width, m_size.height);
    m_label = CCLabelBMFont::create("REC", "bigFont.fnt");
    m_label->setScale(0.4f);
    m_label->setPosition({m_size.width / 2, m_size.height / 2});
    this->addChild(m_bg);
    this->addChild(m_label);
    this->setContentSize(m_size);
    return true;
}

void RecordButton::setEnabled(bool enabled) {
    s_enabled = enabled;
    if (!enabled && s_instance) s_instance->detach();
}

void RecordButton::renderFrame() {
    if (!s_enabled) return;
    if (auto b = instance()) b->render();
}

void RecordButton::attach() {
    if (m_attached) return;
    CCDirector::get()->getTouchDispatcher()->addTargetedDelegate(this, -9999, true);
    m_attached = true;
}

void RecordButton::detach() {
    if (!m_attached) return;
    CCDirector::get()->getTouchDispatcher()->removeDelegate(this);
    m_attached = false;
}

void RecordButton::shutdown() {
    s_enabled = false;
    if (s_instance) s_instance->detach();
}

void RecordButton::layout() {
    auto win = CCDirector::get()->getWinSize();
    constexpr float margin = 8.f;
    this->setPosition({win.width - m_size.width - margin, margin});
}

void RecordButton::render() {
    attach();
    layout();

    auto& r = Recorder::get();
    bool recording = r.isRecording();
    int second = recording ? (int)(r.elapsedUs() / 1'000'000) : 0;
    if (recording != m_shownRecording || second != m_shownSecond) {
        m_shownRecording = recording;
        m_shownSecond = second;
        m_label->setString(recording ? fmt::format("{:02}:{:02}", second / 60, second % 60).c_str() : "REC");
        m_bg->setColor(recording ? ccColor3B{200, 30, 30} : ccColor3B{0, 0, 0});
        m_bg->setOpacity(recording ? 220 : 150);
    }
    this->visit();
}

bool RecordButton::ccTouchBegan(CCTouch* touch, CCEvent*) {
    if (!s_enabled) return false;
    auto p = touch->getLocation();
    auto pos = this->getPosition();
    if (p.x < pos.x || p.x > pos.x + m_size.width || p.y < pos.y || p.y > pos.y + m_size.height) return false;
    Recorder::get().toggle();
    return true;
}

}
