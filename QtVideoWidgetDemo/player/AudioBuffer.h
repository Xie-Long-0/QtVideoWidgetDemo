#pragma once

#include <QIODevice>
#include <QMutex>
#include <QByteArray>
#include <QDebug>
#include <cstring>

// QAudioOutput 的拉取源：解码线程写入，音频输出线程读取。
// 继承 QIODevice 是因为 QAudioOutput 只支持 pull 模式。
class AudioBuffer : public QIODevice
{
public:
    explicit AudioBuffer(QObject *parent = nullptr)
        : QIODevice(parent)
    {}

    void append(const QByteArray &pcm)
    {
        {
            QMutexLocker lock(&m_mutex);

            // 限制积压：解码快于播放时，缓冲无限增长会变成"越听越延迟"。
            // 200ms（48kHz/16bit/立体声）足够吸收抖动，又不会让延迟堆起来
            constexpr int kMaxBytes = 48000 * 2 * 2 / 5;
            const int overflow = m_buffer.size() + pcm.size() - kMaxBytes;
            if (overflow > 0)
            {
                qWarning() << "AudioBuffer overflow, dropping" << overflow << "bytes";
                m_buffer.remove(0, overflow);
            }
            m_buffer.append(pcm);
        }

        // QAudioOutput 的 pull 模式靠 readyRead 触发读取，不通知就不会播
        emit readyRead();
    }

    void clear()
    {
        QMutexLocker lock(&m_mutex);
        m_buffer.clear();
    }

    qint64 bytesAvailable() const override
    {
        QMutexLocker lock(&m_mutex);
        return m_buffer.size() + QIODevice::bytesAvailable();
    }

protected:
    qint64 readData(char *out, qint64 maxlen) override
    {
        QMutexLocker lock(&m_mutex);

        const qint64 n = qMin<qint64>(maxlen, m_buffer.size());
        if (n <= 0)
            return 0;

        std::memcpy(out, m_buffer.constData(), static_cast<size_t>(n));
        m_buffer.remove(0, static_cast<int>(n));
        return n;
    }

    qint64 writeData(const char *, qint64) override { return 0; }

private:
    mutable QMutex m_mutex;
    QByteArray m_buffer;
};
