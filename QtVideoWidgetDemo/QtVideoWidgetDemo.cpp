#include "QtVideoWidgetDemo.h"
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
    m_decoder->wait();
    delete m_decoder;
    delete m_queue;
}
