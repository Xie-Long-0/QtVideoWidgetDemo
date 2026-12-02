#include "QtVideoWidgetDemo.h"
#include <QDebug>
#include <QHBoxLayout>
#include <QStackedWidget>
#include <QUrl>
#include <QMediaDevices>
#include <QAudioDevice>
#include <QAudioFormat>
#include <QAudioSink>
#include <QFileDialog>

#include "player/AudioBuffer.h"
#include "player/GLVideoWidget.h"
#include "player/QtMediaPlayerWidget.h"

QtVideoWidgetDemo::QtVideoWidgetDemo(QWidget *parent)
    : QWidget(parent)
{
    ui.setupUi(this);

    // 音频缓冲常驻：它同时是视频对齐用的主时钟，不能随播放重建，
    // 否则渲染端持有的指针会悬垂
    m_audioBuffer = new AudioBuffer(this);
    m_audioBuffer->open(QIODevice::ReadOnly);

    // 两种渲染控件放进同一个 stack：切换只改当前页，不重建对象，
    // 也避免 GL 控件在没选它的时候就初始化 context
    m_videoWidget = new GLVideoWidget(m_queue.get(), m_audioBuffer, ui.stacked_player);
    m_qtPlayer = new QtMediaPlayerWidget(ui.stacked_player);
    ui.stacked_player->addWidget(m_videoWidget);
    ui.stacked_player->addWidget(m_qtPlayer);
    ui.stacked_player->setCurrentWidget(m_videoWidget);

    connect(ui.btn_play, &QPushButton::clicked, this, &QtVideoWidgetDemo::onBtnPlayClicked);
    connect(ui.combo_render, &QComboBox::currentIndexChanged,
            this, &QtVideoWidgetDemo::onRenderBackendChanged);
    connect(ui.btn_stop, &QPushButton::clicked, this, [=]() {
        stopPlayback();
        setInfo(QString::fromUtf8("未播放"));
        ui.stacked_main->setCurrentWidget(ui.page_empty);
        ui.btn_stop->setEnabled(false);
        ui.btn_play->setEnabled(true);
    });
    connect(ui.btn_open, &QPushButton::clicked, this, [=]() {
        QString filepath = QFileDialog::getOpenFileName(this, tr("打开视频文件"), "");
        if (!filepath.isEmpty())
        {
            ui.comboBox_url->setCurrentText(filepath);
        }
    });

    setInfo(QString::fromUtf8("未播放"));
    ui.stacked_main->setCurrentWidget(ui.page_empty);
    ui.btn_stop->setEnabled(false);
}

QtVideoWidgetDemo::~QtVideoWidgetDemo()
{
    stopPlayback();

    // 先销毁持有队列指针的渲染端，再让成员按逆序释放 decoder 与队列
    delete m_videoWidget;
    m_videoWidget = nullptr;
}

void QtVideoWidgetDemo::onBtnPlayClicked()
{
    const QString url = ui.comboBox_url->currentText().trimmed();
    if (url.isEmpty())
    {
        showError(QString::fromUtf8("请输入播放地址"));
        return;
    }

    stopPlayback();
    m_queue->clear();
    // 清掉上一轮残留帧与同步状态（含"退化到最新帧"标志）
    m_videoWidget->resetPlaybackState();
    m_audioBuffer->clear();
    m_audioBuffer->resetClock();
    // 每次重新播放给音频设备一次机会（可能是刚插上的）
    m_audioUnavailable = false;

    // 连接期间禁用按钮，避免重复点击把正在建立的连接又拆掉
    ui.btn_play->setEnabled(false);
    setInfo(QString::fromUtf8("正在连接 %1 …").arg(url));
    ui.stacked_main->setCurrentWidget(ui.page_empty);

    if (currentBackend() == RenderBackend::QtMedia)
        startQtMediaPlayback(url);
    else
        startOpenGlPlayback(url);
}

QtVideoWidgetDemo::RenderBackend QtVideoWidgetDemo::currentBackend() const
{
    // combo_render 第二项是 Qt 内置播放器
    return ui.combo_render->currentIndex() == 1 ? RenderBackend::QtMedia : RenderBackend::OpenGl;
}

void QtVideoWidgetDemo::startOpenGlPlayback(const QString &url)
{
    ui.stacked_player->setCurrentWidget(m_videoWidget);

    m_decoder = std::make_unique<RtspDecoder>(url, m_queue.get(), m_audioBuffer);

    connect(m_decoder.get(), &RtspDecoder::opened, this, [this, url]() {
        // 只有真正连上才进历史，避免把打错的地址留在下拉框里
        if (ui.comboBox_url->findText(url) < 0)
            ui.comboBox_url->insertItem(0, url);

        ui.stacked_main->setCurrentWidget(ui.page_player);
        ui.btn_stop->setEnabled(true);
    });

    connect(m_decoder.get(), &RtspDecoder::errorOccurred, this, [this](const QString &message) {
        showError(message);
        ui.btn_play->setEnabled(true);
        ui.btn_stop->setEnabled(false);
    });

    connect(m_decoder.get(), &RtspDecoder::finished, this, [this]() {
        // 走到这里说明流是自然结束的；主动停止时 stopPlayback 已断开信号
        ui.btn_play->setEnabled(true);
        ui.btn_stop->setEnabled(false);
        if (ui.stacked_main->currentWidget() == ui.page_player)
        {
            ui.stacked_main->setCurrentWidget(ui.page_empty);
            setInfo(QString::fromUtf8("流已结束"));
        }
    });

    connect(m_decoder.get(), &RtspDecoder::audioDataReady, this, [this](const QByteArray &pcm) {
        // 设备不可用时不要再往缓冲里塞：没有消费者，只会持续溢出并刷警告
        if (m_audioUnavailable)
            return;
        ensureAudioOutput();
        if (m_audioBuffer)
            m_audioBuffer->append(pcm);
    });

    m_decoder->start();
}

void QtVideoWidgetDemo::startQtMediaPlayback(const QString &url)
{
    ui.stacked_player->setCurrentWidget(m_qtPlayer);

    connect(m_qtPlayer, &QtMediaPlayerWidget::opened, this, [this, url]() {
        if (ui.comboBox_url->findText(url) < 0)
            ui.comboBox_url->insertItem(0, url);

        ui.stacked_main->setCurrentWidget(ui.page_player);
        ui.btn_stop->setEnabled(true);
    });

    connect(m_qtPlayer, &QtMediaPlayerWidget::errorOccurred, this, [this](const QString &message) {
        showError(message);
        ui.btn_play->setEnabled(true);
        ui.btn_stop->setEnabled(false);
    });

    connect(m_qtPlayer, &QtMediaPlayerWidget::finished, this, [this]() {
        ui.btn_play->setEnabled(true);
        ui.btn_stop->setEnabled(false);
        if (ui.stacked_main->currentWidget() == ui.page_player)
        {
            ui.stacked_main->setCurrentWidget(ui.page_empty);
            setInfo(QString::fromUtf8("播放结束"));
        }
    });

    // 带 scheme（rtsp / http / file）按 URL 处理，纯路径按本地文件处理，
    // 避免 QUrl::fromUserInput 的启发式判断把相对路径当成 http 地址
    const QUrl source = url.contains(QString::fromUtf8("://"))
        ? QUrl(url)
        : QUrl::fromLocalFile(url);
    m_qtPlayer->play(source);
}

void QtVideoWidgetDemo::onRenderBackendChanged()
{
    // 切换渲染方式时先停掉当前播放，避免两套解码器同时占用资源
    stopPlayback();
    m_queue->clear();
    // 清掉上一轮残留帧与同步状态（含"退化到最新帧"标志）
    m_videoWidget->resetPlaybackState();
    m_audioBuffer->clear();
    m_audioBuffer->resetClock();

    const bool useQtMedia = currentBackend() == RenderBackend::QtMedia;
    ui.stacked_player->setCurrentWidget(useQtMedia ? static_cast<QWidget *>(m_qtPlayer)
                                              : static_cast<QWidget *>(m_videoWidget));

    ui.stacked_main->setCurrentWidget(ui.page_empty);
    ui.btn_play->setEnabled(true);
    ui.btn_stop->setEnabled(false);
    setInfo(useQtMedia
        ? QString::fromUtf8("渲染方式：Qt 内置（QMediaPlayer + QVideoWidget）")
        : QString::fromUtf8("渲染方式：OpenGL（FFmpeg 解码 + GL 渲染）"));
}

void QtVideoWidgetDemo::stopPlayback()
{
    stopAudio();

    // Qt 内置播放器是常驻对象：停的时候断开它发回本窗口的信号，
    // 避免下一轮播放重复连接同一个 lambda
    if (m_qtPlayer)
    {
        m_qtPlayer->disconnect(this);
        m_qtPlayer->stop();
    }

    if (!m_decoder)
        return;

    m_decoder->disconnect(this);
    m_decoder->stop();

    // 正常情况下中断回调会让解码线程立刻返回；这里加超时兜底，
    // 避免阻塞在 av_read_frame 时把窗口关闭流程卡死
    if (!m_decoder->wait(5000))
    {
        qWarning() << "Decoder thread did not exit in 5s, terminating";
        m_decoder->terminate();
        m_decoder->wait();
    }

    m_decoder.reset();
}

void QtVideoWidgetDemo::ensureAudioOutput()
{
    if (m_audioSink || m_audioUnavailable)
        return;

    // Qt6 的 QAudioFormat 只描述采样率/声道/样本格式，不再有 codec/字节序字段，
    // 16bit 定点 PCM 统一用 SampleFormat::Int16 表达（主机字节序）
    QAudioFormat format;
    format.setSampleRate(48000);
    format.setChannelCount(2);
    format.setSampleFormat(QAudioFormat::Int16);

    const QAudioDevice device = QMediaDevices::defaultAudioOutput();
    if (device.isNull() || !device.isFormatSupported(format))
    {
        qWarning() << "48kHz/16bit/stereo not supported by default output device, audio disabled";
        m_audioUnavailable = true;
        return;
    }

    m_audioSink = new QAudioSink(device, format, this);
    // 默认 buffer 偏大（约 0.5s），实时流压到 200ms 以降低听感延迟
    m_audioSink->setBufferSize(AudioBuffer::kBytesPerSecond / 5);
    m_audioSink->start(m_audioBuffer);
}

void QtVideoWidgetDemo::stopAudio()
{
    if (m_audioSink)
    {
        m_audioSink->stop();
        m_audioSink->deleteLater();
        m_audioSink = nullptr;
    }

    // 缓冲本身常驻（它同时是主时钟），只把内容与时钟状态复位
    if (m_audioBuffer)
    {
        m_audioBuffer->clear();
        m_audioBuffer->resetClock();
    }
}

void QtVideoWidgetDemo::setInfo(const QString &text, bool isError)
{
    ui.label_info->setText(text);
    ui.label_info->setStyleSheet(isError ? QString::fromUtf8("color:#d9534f;") : QString());
}

void QtVideoWidgetDemo::showError(const QString &message)
{
    ui.stacked_main->setCurrentWidget(ui.page_empty);
    setInfo(message, true);
}
