#pragma once

#include <QtWidgets/QWidget>
#include <memory>
#include "ui_QtVideoWidgetDemo.h"
#include "player/RtspDecoder.h"

class GLVideoWidget;

class QtVideoWidgetDemo : public QWidget
{
    Q_OBJECT

public:
    QtVideoWidgetDemo(QWidget *parent = nullptr);
    ~QtVideoWidgetDemo();

private:
    Ui::QtVideoWidgetDemoClass ui;
    // 成员按声明逆序销毁：decoder -> queue，
    // 保证使用队列的一方先于队列本身消失
    std::unique_ptr<FrameQueue> m_queue{std::make_unique<FrameQueue>()};
    std::unique_ptr<RtspDecoder> m_decoder;
    GLVideoWidget *m_videoWidget = nullptr;
};
