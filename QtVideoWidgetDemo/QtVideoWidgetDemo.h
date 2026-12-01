#pragma once

#include <QtWidgets/QWidget>
#include <memory>
#include "ui_QtVideoWidgetDemo.h"
#include "player/RtspDecoder.h"

class GLVideoWidget;
class AudioBuffer;
class QAudioOutput;

class QtVideoWidgetDemo : public QWidget
{
    Q_OBJECT

public:
    QtVideoWidgetDemo(QWidget *parent = nullptr);
    ~QtVideoWidgetDemo();

public slots:
    void onBtnPlayClicked();

private:
    // 停掉并回收当前解码线程；会先断开信号，避免停止过程中的回调改写界面状态
    void stopPlayback();
    // 在空白页上显示一行状态/错误文字
    void setInfo(const QString &text, bool isError = false);
    void showError(const QString &message);

    // 音频输出懒创建：流里没有音频时不去占用音频设备
    void ensureAudioOutput();
    void stopAudio();

    Ui::QtVideoWidgetDemoClass ui;
    // 成员按声明逆序销毁：decoder -> queue，
    // 保证使用队列的一方先于队列本身消失
    std::unique_ptr<FrameQueue> m_queue{std::make_unique<FrameQueue>()};
    std::unique_ptr<RtspDecoder> m_decoder;
    GLVideoWidget *m_videoWidget = nullptr;

    AudioBuffer *m_audioBuffer = nullptr;
    QAudioOutput *m_audioOutput = nullptr;
};
