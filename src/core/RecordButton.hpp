#pragma once
#include <Geode/Geode.hpp>

namespace rec {
    class RecordButton : public cocos2d::CCNode, public cocos2d::CCTouchDelegate {
    public:
        static void setEnabled(bool enabled);
        static void renderFrame();
        static void shutdown();

        bool ccTouchBegan(cocos2d::CCTouch* touch, cocos2d::CCEvent* event) override;

    private:
        static RecordButton* instance();
        bool init() override;
        void render();
        void layout();
        void attach();
        void detach();

        cocos2d::CCLayerColor* m_bg = nullptr;
        cocos2d::CCLabelBMFont* m_label = nullptr;
        cocos2d::CCSize m_size = {64.f, 24.f};
        bool m_attached = false;
        int m_shownSecond = -1;
        bool m_shownRecording = false;
    };
}
