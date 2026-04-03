#include "RtspDecoder.h"
#include <QDebug>

extern "C" {
#include "libavformat/avformat.h"
#include "libavcodec/avcodec.h"
}

void RtspDecoder::run()
{
    AVFormatContext *fmt = nullptr;

    AVDictionary *opts = nullptr;
    av_dict_set(&opts, "rtsp_transport", "tcp", 0);
    av_dict_set(&opts, "fflags", "nobuffer", 0);
    av_dict_set(&opts, "flags", "low_delay", 0);
    av_dict_set(&opts, "probesize", "409600", 0);
    av_dict_set(&opts, "analyzeduration", "0", 0);
    av_dict_set(&opts, "max_delay", "0", 0);

    if (avformat_open_input(&fmt, m_url.toStdString().c_str(), nullptr, &opts) != 0)
    {
        qCritical() << "Failed to open input for" << m_url;
        return;
    }
    qDebug() << "Opened input for" << m_url;

    if (avformat_find_stream_info(fmt, nullptr) < 0)
    {
        avformat_close_input(&fmt);
        qCritical() << "Failed to find stream info for" << m_url;
        return;
    }
    qDebug() << "Found stream info for" << m_url;

    int videoIndex = -1;
    for (unsigned i = 0; i < fmt->nb_streams; i++)
    {
        if (fmt->streams[i]->codecpar->codec_type == AVMEDIA_TYPE_VIDEO)
        {
            videoIndex = i;
            break;
        }
    }

    AVCodecParameters *par = fmt->streams[videoIndex]->codecpar;
    const AVCodec *codec = avcodec_find_decoder(par->codec_id);

    AVCodecContext *ctx = avcodec_alloc_context3(codec);
    int ret = avcodec_parameters_to_context(ctx, par);
    if (ret < 0)
    {
        avcodec_free_context(&ctx);
        avformat_close_input(&fmt);
        qCritical() << "Failed to copy codec parameters for" << m_url << ", error code:" << ret;
        return;
    }
    ret = avcodec_open2(ctx, codec, nullptr);
    if (ret != 0)
    {
        avcodec_free_context(&ctx);
        avformat_close_input(&fmt);
        qCritical() << "Failed to open codec for" << m_url << ", error code:" << ret;
        return;
    }
    qDebug() << "Opened codec for" << m_url << ", codec:" << codec->name;

    AVPacket pkt;
    AVFrame *frame = av_frame_alloc();

    while (m_running.load())
    {
        if (av_read_frame(fmt, &pkt) < 0)
        {
            QThread::msleep(10); // 等待一段时间再尝试读取，避免CPU占用过高
            continue;
        }

        if (pkt.stream_index == videoIndex)
        {
            if (avcodec_send_packet(ctx, &pkt) == 0)
            {
                while (avcodec_receive_frame(ctx, frame) == 0)
                {
                    AVFrame *clone = av_frame_clone(frame);
                    m_queue->push(clone);
                }
            }
        }
        av_packet_unref(&pkt);
    }

    qDebug() << "Decoder thread exiting";
    av_frame_free(&frame);
    avcodec_free_context(&ctx);
    avformat_close_input(&fmt);
}
