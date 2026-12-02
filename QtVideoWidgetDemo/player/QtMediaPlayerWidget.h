#pragma once
#include <QWidget>
#include <QUrl>

class QMediaPlayer;
class QVideoWidget;
class QAudioOutput;

// Qt 内置播放控件：QMediaPlayer 解码 + QVideoWidget 显示。
// 信号语义与 RtspDecoder 对齐（opened / errorOccurred / finished），
// 主窗口可以用同一套状态切换逻辑处理两条播放路径
class QtMediaPlayerWidget : public QWidget
{
    Q_OBJECT
public:
    explicit QtMediaPlayerWidget(QWidget *parent = nullptr);
    ~QtMediaPlayerWidget() override;

    // 异步加载并播放；成功与否通过信号返回
    void play(const QUrl &url);
    // 停止并释放当前媒体，避免下次播放复用旧流
    void stop();

signals:
    // 真正进入播放状态时发一次（对应 RtspDecoder::opened）
    void opened();
    // 解码/网络/格式错误，message 可直接显示
    void errorOccurred(const QString &message);
    // 播放到结尾（对应 RtspDecoder::finished）
    void finished();

private:
    QMediaPlayer *m_player = nullptr;
    QVideoWidget *m_video = nullptr;
    QAudioOutput *m_audio = nullptr;
    bool m_openedEmitted = false;
};
