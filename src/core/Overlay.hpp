#pragma once
#include <Geode/Geode.hpp>
#include "Config.hpp"
#include <algorithm>
#include <cmath>
#include <functional>
#include <string>
#include <vector>

namespace rec {
    class Overlay : public cocos2d::CCNode {
    public:
        static void setEnabled(bool enabled);
        static void renderFrame();

        static bool handleTouches(cocos2d::CCSet* touches, unsigned int type);

    private:
        enum class Drag { None, Bubble, Panel };

        struct Spring {
            float x = 0.f, v = 0.f;
            void step(float target, float dt, float response, float damping) {
                float k = std::pow(6.2831853f / response, 2.f);
                float c = 12.566371f * damping / response;
                int n = std::max(1, (int)std::ceil(dt * 240.f));
                float h = dt / n;
                for (int i = 0; i < n; i++) {
                    v += (k * (target - x) - c * v) * h;
                    x += v * h;
                }
                if (std::abs(target - x) < 0.001f && std::abs(v) < 0.01f) x = target, v = 0.f;
            }
        };

        struct Widget {
            cocos2d::CCNode* root = nullptr;
            cocos2d::extension::CCScale9Sprite* bg = nullptr;
            cocos2d::CCLabelBMFont* label = nullptr;
            cocos2d::CCRect rect;
            std::function<void()> onTap;
            std::function<void(Widget&)> update;
            std::string shownText;
            Spring scale{1.f};
            int tab = -1;
            bool locked = false;
        };

        struct InfoRow {
            cocos2d::CCLabelBMFont* label = nullptr;
            std::function<std::string()> value;
            std::string shown;
        };

        static Overlay* instance();
        static void setText(Widget& w, std::string const& text);
        static void setColor(Widget& w, cocos2d::ccColor4B color);
        static std::function<void(Widget&)> control(std::string text);

        bool init() override;
        void render();
        void layout(float dt);
        void animate(float dt);
        bool dispatch(cocos2d::CCSet* touches, unsigned int type);
        bool touchBegan(cocos2d::CCTouch* touch);
        void touchMoved(cocos2d::CCTouch* touch);
        void touchEnded(cocos2d::CCTouch* touch);
        void cancelTouch();
        void buildBubble();
        void buildPanel();
        void addWidget(cocos2d::CCRect rect, float scale, std::function<void()> onTap, std::function<void(Widget&)> update);
        void addLabel(char const* text);
        void addInfoRow(char const* title, std::function<std::string()> value);
        void addInfoPage();
        void refreshInfo(float dt);
        void addStepper(char const* title, char const* key, std::vector<int64_t> presets);
        void addStepperRow(char const* title, std::function<int64_t()> get, std::function<void(int64_t)> set, std::vector<int64_t> presets, std::function<std::string(int64_t)> format);
        void addAutoStepper(char const* title, int AutoRecord::*field, std::vector<int64_t> presets, std::function<std::string(int64_t)> format);
        void addChoice(char const* title, char const* key, std::vector<std::string> options);
        void addToggle(char const* title, char const* key);
        void addToggleRow(char const* title, std::function<bool()> get, std::function<void(bool)> set);
        void addAutoToggle(char const* title, bool AutoRecord::*field);
        void startOrStop();

        cocos2d::CCLayerColor* m_dim = nullptr;
        cocos2d::CCSize m_winSize;

        cocos2d::CCNode* m_bubble = nullptr;
        cocos2d::extension::CCScale9Sprite* m_bubbleBorder = nullptr;
        cocos2d::extension::CCScale9Sprite* m_bubbleBg = nullptr;
        cocos2d::CCLabelBMFont* m_bubbleLabel = nullptr;
        cocos2d::CCSize m_bubbleSize = {72.f, 30.f};
        cocos2d::CCPoint m_bubblePos;
        cocos2d::CCPoint m_bubbleTarget;
        Spring m_bubbleScale{1.f};
        cocos2d::CCPoint m_bubbleVel;
        float m_bubbleFade = 0.5f;
        float m_bubbleAlpha = 150.f;
        float m_idle = 0.f;
        bool m_bubbleHeld = false;

        cocos2d::CCNode* m_panel = nullptr;
        cocos2d::CCNode* m_page = nullptr;
        std::vector<cocos2d::CCNode*> m_pages;
        int m_buildTab = -1;
        int m_tab = 0;
        cocos2d::CCSize m_panelSize;
        cocos2d::CCPoint m_panelPos;
        cocos2d::CCRect m_titleRect;
        std::vector<Widget> m_widgets;
        std::vector<InfoRow> m_info;
        float m_infoAge = 1.f;
        float m_frameTime = 0.f;
        float m_y = 0.f;
        Spring m_openSpring;
        int m_pressed = -1;

        Drag m_drag = Drag::None;
        cocos2d::CCPoint m_grab;
        cocos2d::CCPoint m_touchStart;
        bool m_open = false;
        bool m_placed = false;
        bool m_dragged = false;
        int m_touchId = -1;
        int m_shownSecond = -1;
        bool m_shownRecording = false;
    };
}
