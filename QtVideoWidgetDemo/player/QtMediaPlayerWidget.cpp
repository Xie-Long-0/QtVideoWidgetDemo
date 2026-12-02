#include "QtMediaPlayerWidget.h"
#include <QMediaPlayer>
#include <QVideoWidget>
#include <QAudioOutput>
#include <QVBoxLayout>
#include <QDebug>

QtMediaPlayerWidget::QtMediaPlayerWidget(QWidget *parent)
    : QWidget(parent)
{
    m_video = new QVideoWidget(this);
    m_video->setMinimumSize(1, 1); // 允许缩到很小，不撑开外层布局

    QVBoxLayout *layout = new QVBoxLayout(this);
    layout->setContentsMargins(0, 0, 0, 0);
    layout->addWidget(m_video);

    // Qt6 的 QMediaPlayer 不再自带音频输出，必须显式挂一个，否则只有画面没有声音
    m_audio = new QAudioOutput(this);
    m_player = new QMediaPlayer(this);
    m_player->setVideoOutput(m_video);
    m_player->setAudioOutput(m_audio);

    connect(m_player, &QMediaPlayer::playbackStateChanged, this,
            [this](QMediaPlayer::PlaybackState state) {
                // 网络流拿到首帧前不会进 PlayingState，用它作为"可以显示画面了"，
                // 与 RtspDecoder::opened 的时机保持一致
                if (state == QMediaPlayer::PlayingState && !m_openedEmitted)
                {
                    m_openedEmitted = true;
                    emit opened();
                }
            });

    connect(m_player, &QMediaPlayer::errorOccurred, this,
            [this](QMediaPlayer::Error, const QString &message) {
                const QString text = message.isEmpty() ? m_player->errorString() : message;
                qWarning() << "QMediaPlayer error:" << text;
                emit errorOccurred(text);
            });

    connect(m_player, &QMediaPlayer::mediaStatusChanged, this,
            [this](QMediaPlayer::MediaStatus status) {
                if (status == QMediaPlayer::EndOfMedia)
                {
                    m_openedEmitted = false;
                    emit finished();
                }
            });
}

QtMediaPlayerWidget::~QtMediaPlayerWidget()
{
    if (m_player)
        m_player->stop();
}

void QtMediaPlayerWidget::play(const QUrl &url)
{
    m_openedEmitted = false;
    m_player->setSource(url);
    m_player->play();
}

void QtMediaPlayerWidget::stop()
{
    m_openedEmitted = false;
    if (!m_player)
        return;

    m_player->stop();
    // 清掉 source，否则下次 play 可能复用同一个已结束的流
    m_player->setSource(QUrl());
}
