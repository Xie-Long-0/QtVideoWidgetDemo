#pragma once
#include <QOpenGLWidget>
#include <QOpenGLFunctions>
#include <QOpenGLShaderProgram>
#include <QOpenGLBuffer>
#include <QOpenGLVertexArrayObject>
#include <QTimer>
#include "FrameQueue.h"

struct SwsContext;
class AudioBuffer;

class GLVideoWidget : public QOpenGLWidget, protected QOpenGLFunctions
{
public:
    // audio 用于取主时钟；为空时退化为"始终显示最新帧"
    GLVideoWidget(FrameQueue *q, AudioBuffer *audio, QWidget *parent = nullptr);
    ~GLVideoWidget();

    // 每次开始新一次播放时调用：丢掉上一轮残留帧与同步状态，
    // 否则上一轮的"退化到最新帧"标志会带到下一个文件
    void resetPlaybackState();

protected:
    void initializeGL() override;
    void paintGL() override;
    void resizeGL(int w, int h) override;

private:
    FrameQueue *m_queue;
    AudioBuffer *m_audio;
    AVFrame *m_frame = nullptr;

    // 非 YUV420P 输入的转换上下文，只在格式不匹配时创建
    SwsContext *m_sws = nullptr;
    AVFrame *m_converted = nullptr;

    QOpenGLShaderProgram program;
    GLuint texY = 0, texU = 0, texV = 0;
    bool m_programReady = false;

    // core profile 没有默认 VAO，顶点属性必须记录在显式创建的 VAO 上；
    // 顶点数据固定为全屏 quad，宽高比由 shader 的 scale uniform 调整
    QOpenGLVertexArrayObject m_vao;
    QOpenGLBuffer m_vbo{ QOpenGLBuffer::VertexBuffer };

    // 纹理尺寸缓存：尺寸不变时走 glTexSubImage2D，避免每帧重新分配显存
    int m_texWidth = 0;
    int m_texHeight = 0;

    // YUV -> RGB 的范围参数，full range 与 limited range 各一套
    float m_yOffset = 0.0f;
    float m_yScale = 1.0f;
    float m_cOffset = 0.5f;
    float m_cScale = 1.0f;

    // 连续等待同一帧的次数，用于发现"PTS 与音频时钟不在同一时间轴"的异常
    int m_waitCount = 0;

    // 音视频时间轴整体错位（非交错 MP4：一个 track 的包整体排在另一个之后）时，
    // 按音频时钟不是全丢帧就是永久等待，这里退化到"只显示最新帧"
    int m_desyncCount = 0;
    bool m_useLatestOnly = false;

    void uploadFrame(const AVFrame *f);
    const AVFrame *ensureYuv420p(const AVFrame *f);
    void updateColorRange(const AVFrame *f);
    void showFrame(const AVFrame *f);

    // 没有音频时钟时的策略：只显示最新一帧
    void takeLatestFrame();
    // 有音频时钟时的策略：按 PTS 对齐，过期的帧丢弃，未到时间的帧继续等
    void takeFrameByClock(qint64 clockUs);
};
