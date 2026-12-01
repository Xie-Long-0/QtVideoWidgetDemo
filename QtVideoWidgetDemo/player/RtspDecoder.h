#pragma once
#include <QThread>
#include <atomic>
#include "FrameQueue.h"

class AudioBuffer;

class RtspDecoder : public QThread
{
    Q_OBJECT
public:
    // audio 可空；非空时解码出的音频时间会写入它，作为视频对齐的主时钟
    RtspDecoder(const QString &url, FrameQueue *q, AudioBuffer *audio)
        : m_url(url), m_queue(q), m_audio(audio)
    {}

    void stop()
    {
        m_running = false;
    }

signals:
    // 流信息与解码器就绪，可以显示画面了（工作线程发出，自动排队到接收者线程）
    void opened();
    // 打开失败/无视频流/解码器不可用等，message 已本地化，可直接显示
    void errorOccurred(const QString &message);
    // 线程正常退出（EOF 或被 stop）；失败路径只发 errorOccurred
    void finished();
    // 解码后的 PCM：48kHz / 16bit / 立体声交错。没有音频流时不会发出
    void audioDataReady(const QByteArray &pcm);

protected:
    void run() override;

private:
    // FFmpeg 阻塞式 I/O 的中断回调：返回非 0 时 avformat_open_input /
    // av_read_frame / avformat_find_stream_info 会立即返回。
    static int interruptCallback(void *opaque);

    QString m_url;
    FrameQueue *m_queue;
    AudioBuffer *m_audio;
    // 使用原子操作控制线程退出
    std::atomic<bool> m_running{ true };
};
