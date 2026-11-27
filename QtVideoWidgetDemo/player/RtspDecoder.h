#pragma once
#include <QThread>
#include <atomic>
#include "FrameQueue.h"

class RtspDecoder : public QThread
{
    Q_OBJECT
public:
    RtspDecoder(const QString &url, FrameQueue *q)
        : m_url(url), m_queue(q)
    {}

    void stop()
    {
        m_running = false;
    }

protected:
    void run() override;

private:
    // FFmpeg 阻塞式 I/O 的中断回调：返回非 0 时 avformat_open_input /
    // av_read_frame / avformat_find_stream_info 会立即返回。
    static int interruptCallback(void *opaque);

    QString m_url;
    FrameQueue *m_queue;
    // 使用原子操作控制线程退出
    std::atomic<bool> m_running{ true };
};
