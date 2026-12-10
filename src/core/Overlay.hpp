#pragma once
#include <Geode/Geode.hpp>
#include <functional>
#include <string>
#include <vector>

namespace rec {
    class Overlay : public cocos2d::CCNode, public cocos2d::CCTouchDelegate {
    public:
        static void setEnabled(bool enabled);
        static void renderFrame();

        bool ccTouchBegan(cocos2d::CCTouch* touch, cocos2d::CCEvent* event) override;
        void ccTouchMoved(cocos2d::CCTouch* touch, cocos2d::CCEvent* event) override;
        void ccTouchEnded(cocos2d::CCTouch* touch, cocos2d::CCEvent* event) override;
        void ccTouchCancelled(cocos2d::CCTouch* touch, cocos2d::CCEvent* event) override;

    private:
        enum class Drag { None, Bubble, Panel };

        struct Widget {
            cocos2d::CCNode* root = nullptr;
            cocos2d::extension::CCScale9Sprite* bg = nullptr;
            cocos2d::CCLabelBMFont* label = nullptr;
            cocos2d::CCRect rect;
            std::function<void()> onTap;
            std::function<void(Widget&)> update;
            std::string shownText;
            float scale = 1.f;
            bool locked = false;
        };

        static Overlay* instance();
        static void setText(Widget& w, std::string const& text);
        static void setColor(Widget& w, cocos2d::ccColor4B color);
        static std::function<void(Widget&)> control(std::string text);

        bool init() override;
        void render();
        void layout(float dt);
        void animate(float dt);
        void attach();
        void detach();
        void buildBubble();
        void buildPanel();
        void addWidget(cocos2d::CCRect rect, float scale, std::function<void()> onTap, std::function<void(Widget&)> update);
        void addLabel(char const* text);
        void addStepper(char const* title, char const* key, std::vector<int64_t> presets);
        void addChoice(char const* title, char const* key, std::vector<std::string> options);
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
        float m_bubbleScale = 1.f;
        float m_bubbleFade = 0.5f;
        float m_bubbleAlpha = 150.f;
        float m_idle = 0.f;
        bool m_bubbleHeld = false;

        cocos2d::CCNode* m_panel = nullptr;
        cocos2d::CCSize m_panelSize;
        cocos2d::CCPoint m_panelPos;
        cocos2d::CCRect m_titleRect;
        std::vector<Widget> m_widgets;
        float m_y = 0.f;
        float m_openAnim = 0.f;
        int m_pressed = -1;

        Drag m_drag = Drag::None;
        cocos2d::CCPoint m_grab;
        cocos2d::CCPoint m_touchStart;
        bool m_open = false;
        bool m_placed = false;
        bool m_dragged = false;
        bool m_attached = false;
        int m_shownSecond = -1;
        bool m_shownRecording = false;
    };
}
