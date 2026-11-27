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
    // 队列销毁时释放残留帧，否则退出前未消费的帧会全部泄漏
    ~FrameQueue()
    {
        clear();
    }

    // 切换码流前丢弃旧帧，避免新流播出前先闪一下上一条流的内容
    void clear()
    {
        std::lock_guard<std::mutex> lock(mtx);
        while (!queue.empty())
        {
            AVFrame *f = queue.front();
            queue.pop();
            av_frame_free(&f);
        }
    }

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
