#pragma once

#include <QtWidgets/QWidget>
#include "ui_QtVideoWidgetDemo.h"
#include "player/RtspDecoder.h"

class QtVideoWidgetDemo : public QWidget
{
    Q_OBJECT

public:
    QtVideoWidgetDemo(QWidget *parent = nullptr);
    ~QtVideoWidgetDemo();

private:
    Ui::QtVideoWidgetDemoClass ui;
    FrameQueue *m_queue = new FrameQueue;
    RtspDecoder *m_decoder = nullptr;
};
