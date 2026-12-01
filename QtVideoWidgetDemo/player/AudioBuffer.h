#pragma once

#include <QIODevice>
#include <QMutex>
#include <QByteArray>
#include <QDebug>
#include <cstring>

// QAudioSink 的拉取源：解码线程写入，音频输出线程读取。
// 同时承担主时钟：写入时记录"已解码到的音频时间"，读取时减去尚未播出的字节，
// 得到当前正在播放的位置，供视频端对齐 PTS
class AudioBuffer : public QIODevice
{
    Q_OBJECT
public:
    explicit AudioBuffer(QObject *parent = nullptr)
        : QIODevice(parent)
    {}

    // 48kHz / 16bit / 立体声 = 192000 字节/秒
    static constexpr int kBytesPerSecond = 48000 * 2 * 2;

    void append(const QByteArray &pcm)
    {
        {
            QMutexLocker lock(&m_mutex);

            // 限制积压：解码快于播放时，缓冲无限增长会变成"越听越延迟"。
            // 200ms 足够吸收抖动，又不会让延迟堆起来。
            // Qt6 起 QByteArray::size() 返回 qsizetype（64 位），溢出量按同类型算，
            // 避免落到 int 上截断
            constexpr qsizetype kMaxBytes = kBytesPerSecond / 5;
            const qsizetype overflow = m_buffer.size() + pcm.size() - kMaxBytes;
            if (overflow > 0)
            {
                qWarning() << "AudioBuffer overflow, dropping" << overflow << "bytes";
                m_buffer.remove(0, overflow);
            }
            m_buffer.append(pcm);
        }

        // QAudioSink 的 pull 模式靠 readyRead 触发读取，不通知就不会播
        emit readyRead();
    }

    void clear()
    {
        QMutexLocker lock(&m_mutex);
        m_buffer.clear();
    }

    // ---- 主时钟 ----

    // 解码线程调用：把"这一帧音频结束时刻"记为已解码位置（微秒，流时间轴）
    void setDecodedEndUs(qint64 endUs)
    {
        QMutexLocker lock(&m_mutex);
        m_decodedEndUs = endUs;
    }

    void resetClock()
    {
        QMutexLocker lock(&m_mutex);
        m_decodedEndUs = -1;
    }

    // 当前播放位置（微秒）；没有音频流时返回 -1
    qint64 clockUs() const
    {
        QMutexLocker lock(&m_mutex);
        if (m_decodedEndUs < 0)
            return -1;

        const qint64 bufferedUs = qint64(m_buffer.size()) * 1000000LL / kBytesPerSecond;
        return m_decodedEndUs - bufferedUs;
    }

    qint64 bytesAvailable() const override
    {
        QMutexLocker lock(&m_mutex);
        return static_cast<qint64>(m_buffer.size()) + QIODevice::bytesAvailable();
    }

protected:
    qint64 readData(char *out, qint64 maxlen) override
    {
        QMutexLocker lock(&m_mutex);

        const qint64 n = qMin<qint64>(maxlen, static_cast<qint64>(m_buffer.size()));
        if (n <= 0)
            return 0;

        std::memcpy(out, m_buffer.constData(), static_cast<size_t>(n));
        m_buffer.remove(0, static_cast<qsizetype>(n));
        return n;
    }

    qint64 writeData(const char *, qint64) override { return 0; }

private:
    mutable QMutex m_mutex;
    QByteArray m_buffer;
    qint64 m_decodedEndUs = -1;
};
