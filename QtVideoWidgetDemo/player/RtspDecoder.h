#pragma once
#include <QThread>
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
    QString m_url;
    FrameQueue *m_queue;
    // 使用原子操作控制线程退出
    std::atomic<bool> m_running{ true };
};
