#include "RtspDecoder.h"
#include <QDebug>
#include <QElapsedTimer>
#include <cerrno>

#include "AudioBuffer.h"

extern "C" {
#include "libavformat/avformat.h"
#include "libavcodec/avcodec.h"
#include "libavutil/error.h"
#include "libswresample/swresample.h"
}

namespace {

// 音频统一输出的格式：48kHz / 16bit / 立体声交错。
// 固定成 Windows 上必然被支持的组合，避免依赖设备能力协商
constexpr int kOutSampleRate = 48000;
constexpr int kOutChannels = 2;

// AV_TIME_BASE_Q 展开成 C 复合字面量 (AVRational){1, N}，MSVC 不接受，
// 这里用 C++ 聚合初始化构造等价的时间基
constexpr AVRational kMicrosecondBase{1, AV_TIME_BASE};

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
    // 以下都是给 RTSP 低延迟调优的选项，只对网络输入生效：
    // fflags=nobuffer 会破坏 MP4 的 edit list——实测同一文件加 nobuffer 后
    // 音频包时间戳整体从 0 漂移到 1.0027s，视频仍从 0 开始，音频时钟与视频 PTS
    // 错开 1 秒，视频帧全被判为落后而丢弃（黑屏）。
    // 本地文件用 demuxer 默认行为，analyzeduration=0 也不会导致流信息不全
    const bool networkInput = m_url.contains(QString::fromUtf8("://"));
    if (networkInput)
    {
        av_dict_set(&opts, "rtsp_transport", "tcp", 0);
        av_dict_set(&opts, "fflags", "nobuffer", 0);
        av_dict_set(&opts, "probesize", "409600", 0);
        av_dict_set(&opts, "analyzeduration", "0", 0);
        av_dict_set(&opts, "max_delay", "0", 0);
        // rtsp 的 timeout 单位是微秒；不设时断网会一直阻塞到系统默认超时
        av_dict_set(&opts, "timeout", "5000000", 0);
    }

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

    // 低延迟：让解码器尽快吐帧，而不是攒满一批再输出。
    // 注意 low_delay 是 codec 的 flag，写在 avformat 的 opts 里不会被识别。
    // 线程模型选 slice：frame threading 会在内部缓冲多帧，本身就会引入延迟
    ctx->flags |= AV_CODEC_FLAG_LOW_DELAY;
    ctx->thread_type = FF_THREAD_SLICE;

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

    // ---- 音频流（可选，打不开就静音继续，不影响视频）----
    const int audioIndex = av_find_best_stream(fmt, AVMEDIA_TYPE_AUDIO, -1, -1, nullptr, 0);
    AVCodecContext *actx = nullptr;
    AVFrame *aframe = nullptr;
    SwrContext *swr = nullptr;
    if (audioIndex >= 0)
    {
        AVCodecParameters *apar = fmt->streams[audioIndex]->codecpar;
        const AVCodec *acodec = avcodec_find_decoder(apar->codec_id);
        if (acodec)
        {
            AVCodecContext *tmp = avcodec_alloc_context3(acodec);
            if (tmp && avcodec_parameters_to_context(tmp, apar) >= 0 &&
                avcodec_open2(tmp, acodec, nullptr) >= 0)
            {
                // 输出声道布局用 av_channel_layout_default 构造：
                // AV_CHANNEL_LAYOUT_STEREO 是指定初始化器，MSVC 的 C++ 模式不接受
                AVChannelLayout outLayout{};
                av_channel_layout_default(&outLayout, kOutChannels);

                ret = swr_alloc_set_opts2(&swr,
                    &outLayout, AV_SAMPLE_FMT_S16, kOutSampleRate,
                    &tmp->ch_layout, tmp->sample_fmt, tmp->sample_rate,
                    0, nullptr);
                if (ret >= 0 && swr && swr_init(swr) >= 0)
                {
                    actx = tmp;
                    aframe = av_frame_alloc();
                    qDebug() << "Audio stream" << audioIndex << ", codec:" << acodec->name
                             << ", rate:" << actx->sample_rate
                             << ", channels:" << actx->ch_layout.nb_channels
                             << "-> resampled to" << kOutSampleRate << "Hz S16 stereo";
                }
                else
                {
                    qWarning() << "Failed to init resampler:" << ffErr(ret);
                    swr_free(&swr);
                    avcodec_free_context(&tmp);
                }
            }
            else
            {
                qWarning() << "Failed to open audio decoder, continuing without audio";
                avcodec_free_context(&tmp);
            }
        }
    }

    emit opened();

    // 取走解码器内部已就绪的帧。receive 返回 EAGAIN/EOF 表示暂时取空了
    // 视频帧的 PTS 统一换算到微秒，供渲染端与音频时钟对齐
    const AVRational videoTimeBase = fmt->streams[videoIndex]->time_base;

    // 点播文件（可 seek）的读取速度远快于实时：不节流时几秒钟就能把整个文件读完，
    // 队列被填满丢帧、紧跟着 EOF，表现出来就是"播几秒就停"。
    // RTSP 流按实时到达（pb 不可 seek），不走这条路径
    const bool paceToRealTime = fmt->pb && (fmt->pb->seekable & AVIO_SEEKABLE_NORMAL);
    qint64 baseDtsUs = AV_NOPTS_VALUE;
    QElapsedTimer playClock;
    playClock.start();

    auto drainFrames = [&]() -> int {
        int count = 0;
        while (avcodec_receive_frame(ctx, frame) == 0)
        {
            AVFrame *clone = av_frame_clone(frame);
            if (!clone)
            {
                qWarning() << "av_frame_clone failed, dropping frame";
                continue;
            }

            clone->pts = (frame->pts == AV_NOPTS_VALUE)
                ? AV_NOPTS_VALUE
                : av_rescale_q(frame->pts, videoTimeBase, kMicrosecondBase);

            m_queue->push(clone);
            ++count;
        }
        return count;
    };

    // 音频解码：经 swresample 统一转成 48kHz / 16bit / 立体声交错再交给界面线程。
    // 格式转换、声道映射、重采样都交给 swr，不需要再按 sample_fmt 分支处理
    auto drainAudio = [&]() {
        if (!actx || !aframe || !swr)
            return;

        while (avcodec_receive_frame(actx, aframe) == 0)
        {
            if (aframe->nb_samples <= 0)
                continue;

            // 输出样本数要算上 swr 内部残留的重采样延迟，否则每帧都会丢尾巴
            const int outN = static_cast<int>(av_rescale_rnd(
                swr_get_delay(swr, actx->sample_rate) + aframe->nb_samples,
                kOutSampleRate, actx->sample_rate, AV_ROUND_UP));
            if (outN <= 0)
                continue;

            QByteArray pcm(outN * kOutChannels * 2, Qt::Uninitialized);
            uint8_t *outPlanes[1] = { reinterpret_cast<uint8_t *>(pcm.data()) };

            // swr_convert 的输入参数是 const uint8_t**，这里必须用 C 风格转换：
            // reinterpret_cast 会报"丢失限定符"，const_cast 又不能跨多级指针
            const int converted = swr_convert(swr, outPlanes, outN,
                (const uint8_t **)aframe->extended_data, aframe->nb_samples);
            if (converted <= 0)
                continue;

            pcm.resize(converted * kOutChannels * 2);

            // 交付给音频输出前，把"这一帧结束的时刻"写进主时钟
            if (m_audio && aframe->pts != AV_NOPTS_VALUE && aframe->sample_rate > 0)
            {
                const qint64 ptsUs = av_rescale_q(aframe->pts, fmt->streams[audioIndex]->time_base,
                                                  kMicrosecondBase);
                const qint64 durUs = qint64(aframe->nb_samples) * 1000000LL / aframe->sample_rate;
                m_audio->setDecodedEndUs(ptsUs + durUs);
            }

            emit audioDataReady(pcm);
        }
    };

    bool eof = false;

    // 看门狗：连接还在但长时间收不到帧（TCP 半开、服务端卡住）时，
    // av_read_frame 只会反复失败重试，界面会一直停在黑屏，必须主动报错
    constexpr qint64 kNoFrameTimeoutMs = 5000;
    QElapsedTimer sinceLastFrame;
    sinceLastFrame.start();

    while (m_running.load())
    {
        ret = av_read_frame(fmt, pkt);
        if (ret < 0)
        {
            // 流正常结束就退出线程，否则会一直空转重试
            if (ret == AVERROR_EOF)
            {
                qDebug() << "Stream EOF, flushing decoders for" << m_url;
                eof = true;
                break;
            }

            if (sinceLastFrame.elapsed() > kNoFrameTimeoutMs)
            {
                qCritical() << "No frame for" << sinceLastFrame.elapsed() << "ms, giving up on" << m_url
                            << ":" << ffErr(ret);
                emit errorOccurred(QString::fromUtf8("%1 秒内没有收到视频帧，连接可能已中断（%2）")
                                       .arg(kNoFrameTimeoutMs / 1000)
                                       .arg(ffErr(ret)));
                break;
            }

            QThread::msleep(10); // 等待一段时间再尝试读取，避免CPU占用过高
            continue;
        }

        // 点播文件按"当前包所在流"的时间戳节流，音频包与视频包都要节流。
        // 只节流一路会在包交错不均匀时跑飞：实测某个文件前 1 秒全是音频包，
        // 只节流视频会让音频时钟瞬间冲到 1 秒，视频帧全被判为落后而丢弃（黑屏）；
        // 反过来视频包集中、音频包偏后时，音频时钟跟不上视频 PTS，首帧要等很久
        if (paceToRealTime)
        {
            const AVRational pktBase = fmt->streams[pkt->stream_index]->time_base;
            const int64_t ts = pkt->dts != AV_NOPTS_VALUE ? pkt->dts : pkt->pts;
            if (ts != AV_NOPTS_VALUE)
            {
                const qint64 pktUs = av_rescale_q(ts, pktBase, kMicrosecondBase);
                if (baseDtsUs == AV_NOPTS_VALUE)
                {
                    baseDtsUs = pktUs;
                }
                else
                {
                    qint64 aheadUs = (pktUs - baseDtsUs) - playClock.elapsed() * 1000;
                    // 时间轴跳变（超前超过 1 秒）时重置基准，避免按错误基准长时间睡眠
                    if (aheadUs > 1000000)
                    {
                        baseDtsUs = pktUs - playClock.elapsed() * 1000;
                        aheadUs = 0;
                    }

                    // 分段睡，保证 stop() 能在 20ms 级别打断
                    while (aheadUs > 0 && m_running.load())
                    {
                        const qint64 stepUs = qMin(aheadUs, qint64(20000));
                        QThread::usleep(static_cast<unsigned long>(stepUs));
                        aheadUs -= stepUs;
                    }
                    if (!m_running.load())
                    {
                        av_packet_unref(pkt);
                        break;
                    }
                }
            }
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
            else if (drainFrames() > 0)
                sinceLastFrame.restart();
        }
        else if (actx && pkt->stream_index == audioIndex)
        {
            ret = avcodec_send_packet(actx, pkt);
            if (ret == AVERROR(EAGAIN))
            {
                drainAudio();
                ret = avcodec_send_packet(actx, pkt);
            }
            if (ret >= 0)
                drainAudio();
        }
        av_packet_unref(pkt);
    }

    // 正常结束时把两个解码器缓冲里剩下的帧冲出来，
    // 否则流的最后几帧（B 帧场景尤其明显）会随 context 释放丢掉
    if (eof)
    {
        avcodec_send_packet(ctx, nullptr);
        drainFrames();

        if (actx)
        {
            avcodec_send_packet(actx, nullptr);
            drainAudio();
        }
    }

    qDebug() << "Decoder thread exiting";
    av_packet_free(&pkt);
    av_frame_free(&frame);
    if (swr) swr_free(&swr);
    if (aframe) av_frame_free(&aframe);
    if (actx) avcodec_free_context(&actx);
    avcodec_free_context(&ctx);
    avformat_close_input(&fmt);

    emit finished();
}
