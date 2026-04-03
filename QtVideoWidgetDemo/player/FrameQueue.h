#pragma once
#include <queue>
#include <mutex>
#include <QDebug>

extern "C" {
#include <libavutil/frame.h>
}

class FrameQueue
{
public:
    void push(AVFrame *f)
    {
        std::lock_guard<std::mutex> lock(mtx);

        if (queue.size() > 8)  // 限制延迟
        {
            qWarning("FrameQueue overflow, dropping frame");
            AVFrame *old = queue.front();
            av_frame_free(&old);
            queue.pop();
        }
        queue.push(f);
    }

    AVFrame *pop()
    {
        std::lock_guard<std::mutex> lock(mtx);
        if (queue.empty()) return nullptr;

        AVFrame *f = queue.front();
        queue.pop();
        return f;
    }

private:
    std::queue<AVFrame *> queue;
    std::mutex mtx;
};
