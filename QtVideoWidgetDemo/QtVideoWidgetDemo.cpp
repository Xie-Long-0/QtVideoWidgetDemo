#include "QtVideoWidgetDemo.h"
#include <QDebug>
#include <QHBoxLayout>

#include "player/GLVideoWidget.h"

QtVideoWidgetDemo::QtVideoWidgetDemo(QWidget *parent)
    : QWidget(parent)
{
    ui.setupUi(this);

    m_decoder = std::make_unique<RtspDecoder>("rtsp://192.168.127.10:562/session0.mpg",
                                              m_queue.get());
    m_decoder->start();

    m_videoWidget = new GLVideoWidget(m_queue.get(), this);
    QHBoxLayout *layout = new QHBoxLayout(this);
    layout->addWidget(m_videoWidget);
}

QtVideoWidgetDemo::~QtVideoWidgetDemo()
{
    if (m_decoder)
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
    }

    // 先销毁持有队列指针的渲染端，再让成员按逆序释放 decoder 与队列
    delete m_videoWidget;
    m_videoWidget = nullptr;
}
