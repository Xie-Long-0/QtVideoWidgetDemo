#include "QtVideoWidgetDemo.h"
#include <QDebug>
#include <QHBoxLayout>

#include "player/GLVideoWidget.h"

QtVideoWidgetDemo::QtVideoWidgetDemo(QWidget *parent)
    : QWidget(parent)
{
    ui.setupUi(this);

    m_decoder = new RtspDecoder("rtsp://192.168.127.20:562/session0.mpg", m_queue);
    m_decoder->start();

    GLVideoWidget *videoWidget = new GLVideoWidget(m_queue, this);
    QHBoxLayout *layout = new QHBoxLayout(this);
    layout->addWidget(videoWidget);
}

QtVideoWidgetDemo::~QtVideoWidgetDemo()
{
    m_decoder->stop();
    // 正常情况下中断回调会让解码线程立刻返回；这里加超时兜底，
    // 避免阻塞在 av_read_frame 时把窗口关闭流程卡死
    if (!m_decoder->wait(5000))
    {
        qWarning() << "Decoder thread did not exit in 5s, terminating";
        m_decoder->terminate();
        m_decoder->wait();
    }
    delete m_decoder;
    delete m_queue;
}
