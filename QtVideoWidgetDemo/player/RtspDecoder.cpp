#include "RtspDecoder.h"
#include <QDebug>
#include <cerrno>

extern "C" {
#include "libavformat/avformat.h"
#include "libavcodec/avcodec.h"
#include "libavutil/error.h"
}

namespace {

// 把 FFmpeg 返回码转成可读文本，避免日志里只有裸数字
QString ffErr(int err)
{
    char buf[AV_ERROR_MAX_STRING_SIZE] = {};
    av_strerror(err, buf, sizeof(buf));
    return QString::fromUtf8(buf);
}

} // namespace

int RtspDecoder::interruptCallback(void *opaque)
{
    auto *self = static_cast<RtspDecoder *>(opaque);
    return self->m_running.load(std::memory_order_relaxed) ? 0 : 1;
}

void RtspDecoder::run()
{
    // 必须在 open 之前自己 alloc context，才能挂上中断回调
    AVFormatContext *fmt = avformat_alloc_context();
    if (!fmt)
    {
        qCritical() << "avformat_alloc_context failed for" << m_url;
        emit errorOccurred(QString::fromUtf8("无法创建解封装上下文（内存不足）"));
        return;
    }
    fmt->interrupt_callback.callback = &RtspDecoder::interruptCallback;
    fmt->interrupt_callback.opaque = this;

    AVDictionary *opts = nullptr;
    av_dict_set(&opts, "rtsp_transport", "tcp", 0);
    av_dict_set(&opts, "fflags", "nobuffer", 0);
    av_dict_set(&opts, "flags", "low_delay", 0);
    av_dict_set(&opts, "probesize", "409600", 0);
    av_dict_set(&opts, "analyzeduration", "0", 0);
    av_dict_set(&opts, "max_delay", "0", 0);
    // rtsp 的 timeout 单位是微秒；不设时断网会一直阻塞到系统默认超时
    av_dict_set(&opts, "timeout", "5000000", 0);

    int ret = avformat_open_input(&fmt, m_url.toUtf8().constData(), nullptr, &opts);
    // 无论成败，opts 里未消费的选项都要释放；open 失败时 fmt 已被内部置空
    av_dict_free(&opts);
    if (ret < 0)
    {
        qCritical() << "Failed to open input for" << m_url << ":" << ffErr(ret);
        emit errorOccurred(QString::fromUtf8("打开地址失败：%1").arg(ffErr(ret)));
        avformat_close_input(&fmt);
        return;
    }
    qDebug() << "Opened input for" << m_url;

    ret = avformat_find_stream_info(fmt, nullptr);
    if (ret < 0)
    {
        qCritical() << "Failed to find stream info for" << m_url << ":" << ffErr(ret);
        emit errorOccurred(QString::fromUtf8("读取流信息失败：%1").arg(ffErr(ret)));
        avformat_close_input(&fmt);
        return;
    }
    qDebug() << "Found stream info for" << m_url;

    // 找不到视频流时返回负值，后续 streams[videoIndex] 会越界
    const int videoIndex = av_find_best_stream(fmt, AVMEDIA_TYPE_VIDEO, -1, -1, nullptr, 0);
    if (videoIndex < 0)
    {
        qCritical() << "No video stream in" << m_url << ":" << ffErr(videoIndex);
        emit errorOccurred(QString::fromUtf8("该地址不包含视频流：%1").arg(ffErr(videoIndex)));
        avformat_close_input(&fmt);
        return;
    }

    AVCodecParameters *par = fmt->streams[videoIndex]->codecpar;
    const AVCodec *codec = avcodec_find_decoder(par->codec_id);
    if (!codec)
    {
        qCritical() << "No decoder for codec id" << par->codec_id << "in" << m_url;
        emit errorOccurred(QString::fromUtf8("找不到可用的解码器（codec id %1）").arg(par->codec_id));
        avformat_close_input(&fmt);
        return;
    }

    AVCodecContext *ctx = avcodec_alloc_context3(codec);
    if (!ctx)
    {
        qCritical() << "avcodec_alloc_context3 failed for" << m_url;
        emit errorOccurred(QString::fromUtf8("无法创建解码上下文（内存不足）"));
        avformat_close_input(&fmt);
        return;
    }

    ret = avcodec_parameters_to_context(ctx, par);
    if (ret < 0)
    {
        qCritical() << "Failed to copy codec parameters for" << m_url << ":" << ffErr(ret);
        emit errorOccurred(QString::fromUtf8("复制解码参数失败：%1").arg(ffErr(ret)));
        avcodec_free_context(&ctx);
        avformat_close_input(&fmt);
        return;
    }

    ret = avcodec_open2(ctx, codec, nullptr);
    if (ret < 0)
    {
        qCritical() << "Failed to open codec for" << m_url << ":" << ffErr(ret);
        emit errorOccurred(QString::fromUtf8("打开解码器失败：%1").arg(ffErr(ret)));
        avcodec_free_context(&ctx);
        avformat_close_input(&fmt);
        return;
    }
    qDebug() << "Opened codec for" << m_url << ", codec:" << codec->name;

    // AVPacket 必须先零初始化（av_packet_alloc 满足这一点），
    // 直接用未初始化的栈变量会让 av_read_frame 内部的 unref 读到垃圾指针
    AVPacket *pkt = av_packet_alloc();
    AVFrame *frame = av_frame_alloc();
    if (!pkt || !frame)
    {
        qCritical() << "Failed to allocate packet/frame for" << m_url;
        emit errorOccurred(QString::fromUtf8("无法分配解码缓冲（内存不足）"));
        av_packet_free(&pkt);
        av_frame_free(&frame);
        avcodec_free_context(&ctx);
        avformat_close_input(&fmt);
        return;
    }

    emit opened();

    // 取走解码器内部已就绪的帧。receive 返回 EAGAIN/EOF 表示暂时取空了
    auto drainFrames = [&]() {
        while (avcodec_receive_frame(ctx, frame) == 0)
        {
            AVFrame *clone = av_frame_clone(frame);
            if (!clone)
            {
                qWarning() << "av_frame_clone failed, dropping frame";
                continue;
            }
            m_queue->push(clone);
        }
    };

    while (m_running.load())
    {
        ret = av_read_frame(fmt, pkt);
        if (ret < 0)
        {
            // 流正常结束就退出线程，否则会一直空转重试
            if (ret == AVERROR_EOF)
            {
                qDebug() << "Stream EOF, flushing decoder for" << m_url;
                // 送一个空包进入 flush 模式，把解码器缓冲里剩余的帧冲出来，
                // 否则流的最后几帧（B 帧场景尤其明显）会留在解码器里丢掉
                avcodec_send_packet(ctx, nullptr);
                drainFrames();
                break;
            }
            QThread::msleep(10); // 等待一段时间再尝试读取，避免CPU占用过高
            continue;
        }

        if (pkt->stream_index == videoIndex)
        {
            ret = avcodec_send_packet(ctx, pkt);
            // EAGAIN 表示解码器输入队列已满，必须先把已解码的帧取走再重发，
            // 否则这个包会被直接 unref 丢掉
            if (ret == AVERROR(EAGAIN))
            {
                drainFrames();
                ret = avcodec_send_packet(ctx, pkt);
            }

            if (ret < 0)
                qWarning() << "avcodec_send_packet failed for" << m_url << ":" << ffErr(ret);
            else
                drainFrames();
        }
        av_packet_unref(pkt);
    }

    qDebug() << "Decoder thread exiting";
    av_packet_free(&pkt);
    av_frame_free(&frame);
    avcodec_free_context(&ctx);
    avformat_close_input(&fmt);

    emit finished();
}
