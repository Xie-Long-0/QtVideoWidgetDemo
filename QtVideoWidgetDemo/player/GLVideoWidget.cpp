#include "GLVideoWidget.h"
#include <QDebug>
#include <QSurfaceFormat>

#include "AudioBuffer.h"

extern "C" {
#include "libswscale/swscale.h"
}

// 视频帧允许比主时钟早到的容差：小于它就认为"该显示了"
constexpr qint64 kWaitThresholdUs = 5000;
// 落后主时钟超过这个值就丢帧，避免延迟越积越大
constexpr qint64 kDropThresholdUs = 100000;

// GL_R8 定义在 GL 3.0 头文件里，Qt 的 qopengl.h 在 Windows 上只带到 GL 1.1
#ifndef GL_R8
#define GL_R8 0x8229
#endif

static const char *vsrc = R"(#version 330 core
layout(location = 0) in vec2 posIn;
layout(location = 1) in vec2 texIn;
out vec2 texCoord;
// letterbox：窗口比例与视频比例不一致时按轴缩放，而不是拉伸。
// 顶点固定为全屏 quad，只有这个 uniform 每帧变化
uniform vec2 scale;
void main() {
    gl_Position = vec4(posIn * scale, 0.0, 1.0);
    texCoord = texIn;
})";

static const char *fsrc = R"(#version 330 core
in vec2 texCoord;
out vec4 fragColor;
uniform sampler2D texY;
uniform sampler2D texU;
uniform sampler2D texV;
// YUV 取值范围参数：limited(16-235/16-240) 与 full(0-255) 各一套，
// 由 updateColorRange() 按帧的 color_range 选择
uniform float yOffset;
uniform float yScale;
uniform float cOffset;
uniform float cScale;

void main() {
    float y = (texture(texY, texCoord).r - yOffset) * yScale;
    float u = (texture(texU, texCoord).r - cOffset) * cScale;
    float v = (texture(texV, texCoord).r - cOffset) * cScale;

    vec3 rgb;
    rgb.r = y + 1.402 * v;
    rgb.g = y - 0.344 * u - 0.714 * v;
    rgb.b = y + 1.772 * u;

    fragColor = vec4(clamp(rgb, 0.0, 1.0), 1.0);
})";

GLVideoWidget::GLVideoWidget(FrameQueue *q, AudioBuffer *audio, QWidget *parent)
    : QOpenGLWidget(parent), m_queue(q), m_audio(audio)
{
    // 渲染路径依赖 3.3 core（GLSL 330 + VAO）。除了 QApplication 之前的
    // setDefaultFormat，这里再显式设置一次：控件被单独复用（测试程序、别的窗口）
    // 时也不会悄悄退回兼容 profile
    QSurfaceFormat format;
    format.setVersion(3, 3);
    format.setProfile(QSurfaceFormat::CoreProfile);
    format.setDepthBufferSize(0);
    format.setStencilBufferSize(0);
    setFormat(format);

    QTimer *timer = new QTimer(this);
    // 只在有新帧时才重绘，否则 60Hz 的 update() 是纯耗电的空转
    connect(timer, &QTimer::timeout, this, [this]() {
        if (m_queue->hasFrame())
            update();
    });
    timer->start(16);
}

GLVideoWidget::~GLVideoWidget()
{
    if (m_frame) av_frame_free(&m_frame);
    if (m_converted) av_frame_free(&m_converted);
    if (m_sws) sws_freeContext(m_sws);

    // 纹理与 VAO/VBO 的释放都需要当前 context 有效
    if (context())
    {
        makeCurrent();
        if (texY) glDeleteTextures(1, &texY);
        if (texU) glDeleteTextures(1, &texU);
        if (texV) glDeleteTextures(1, &texV);
        if (m_vbo.isCreated()) m_vbo.destroy();
        if (m_vao.isCreated()) m_vao.destroy();
        doneCurrent();
    }
}

void GLVideoWidget::initializeGL()
{
    initializeOpenGLFunctions();

    // 渲染路径按 3.3 core 编写（GLSL 330 + VAO + GL_R8），拿不到就明确失败：
    // core profile 下 GLSL 120 的 attribute/varying 直接编译不过，
    // 静默降级只会得到一块黑屏，问题被藏起来
    const QSurfaceFormat format = context()->format();
    const bool core33 = format.majorVersion() > 3 ||
                        (format.majorVersion() == 3 && format.minorVersion() >= 3);
    if (!core33 || format.profile() != QSurfaceFormat::CoreProfile)
    {
        qCritical() << "OpenGL 3.3 core profile required, got"
                    << format.majorVersion() << "." << format.minorVersion()
                    << "profile" << format.profile();
        m_programReady = false;
        return;
    }

    const bool compiled =
        program.addShaderFromSourceCode(QOpenGLShader::Vertex, vsrc) &&
        program.addShaderFromSourceCode(QOpenGLShader::Fragment, fsrc) &&
        program.link();
    if (!compiled)
    {
        qCritical() << "Shader build/link error:" << program.log();
        m_programReady = false;
        return;
    }

    // core profile 没有默认 VAO，顶点属性必须显式记录到 VAO 上。
    // 顶点位置固定为 [-1,1] 的全屏 quad，宽高比交给 vertex shader 的 scale uniform
    static const GLfloat vertices[] = {
        -1.0f, -1.0f, 0.0f, 1.0f,
         1.0f, -1.0f, 1.0f, 1.0f,
        -1.0f,  1.0f, 0.0f, 0.0f,
         1.0f,  1.0f, 1.0f, 0.0f
    };

    if (!m_vao.create())
    {
        qCritical() << "Failed to create VAO";
        m_programReady = false;
        return;
    }
    m_vao.bind();

    if (!m_vbo.create())
    {
        qCritical() << "Failed to create vertex buffer";
        m_vao.release();
        m_programReady = false;
        return;
    }
    m_vbo.bind();
    m_vbo.allocate(vertices, sizeof(vertices));

    glEnableVertexAttribArray(0);
    glVertexAttribPointer(0, 2, GL_FLOAT, GL_FALSE, 4 * sizeof(GLfloat), nullptr);
    glEnableVertexAttribArray(1);
    glVertexAttribPointer(1, 2, GL_FLOAT, GL_FALSE, 4 * sizeof(GLfloat),
                          reinterpret_cast<const void *>(2 * sizeof(GLfloat)));

    m_vbo.release();
    m_vao.release();

    m_programReady = true;

    qDebug() << "GL context" << format.majorVersion() << "." << format.minorVersion()
             << "profile" << format.profile()
             << "renderer" << reinterpret_cast<const char *>(glGetString(GL_RENDERER))
             << "(GLSL 330 core, GL_R8/GL_RED)";

    glGenTextures(1, &texY);
    glGenTextures(1, &texU);
    glGenTextures(1, &texV);
}

void GLVideoWidget::resetPlaybackState()
{
    if (m_frame)
        av_frame_free(&m_frame);
    m_frame = nullptr;
    m_useLatestOnly = false;
    m_desyncCount = 0;
    m_waitCount = 0;
    // 尺寸归零：新一帧上传前不画上一轮的残留画面
    m_texWidth = 0;
    m_texHeight = 0;
}

void GLVideoWidget::paintGL()
{
    glClear(GL_COLOR_BUFFER_BIT);

    // link 失败时没有可用的 program，继续画只会得到黑屏且掩盖问题
    if (!m_programReady)
        return;

    // 有音频主时钟就按 PTS 对齐，否则退化为"只显示最新帧"
    const qint64 clockUs = m_audio ? m_audio->clockUs() : -1;
    if (clockUs >= 0)
        takeFrameByClock(clockUs);
    else
        takeLatestFrame();

    // 一帧都没收到过，纹理还没分配，此时画只会是黑屏
    if (m_texWidth == 0)
        return;

    program.bind();

    program.setUniformValue("yOffset", m_yOffset);
    program.setUniformValue("yScale", m_yScale);
    program.setUniformValue("cOffset", m_cOffset);
    program.setUniformValue("cScale", m_cScale);

    glActiveTexture(GL_TEXTURE0);
    glBindTexture(GL_TEXTURE_2D, texY);
    program.setUniformValue("texY", 0);

    glActiveTexture(GL_TEXTURE1);
    glBindTexture(GL_TEXTURE_2D, texU);
    program.setUniformValue("texU", 1);

    glActiveTexture(GL_TEXTURE2);
    glBindTexture(GL_TEXTURE_2D, texV);
    program.setUniformValue("texV", 2);

    // 按视频宽高比做 letterbox：窗口比例与视频比例不一致时留黑边，而不是拉伸画面。
    // 顶点固定，缩放交给 vertex shader，省掉每帧重传顶点数据
    float sx = 1.0f;
    float sy = 1.0f;
    if (m_texWidth > 0 && m_texHeight > 0 && height() > 0)
    {
        const float videoAspect = float(m_texWidth) / float(m_texHeight);
        const float widgetAspect = float(width()) / float(height());
        if (videoAspect > widgetAspect)
            sy = widgetAspect / videoAspect; // 视频更宽，上下留边
        else
            sx = videoAspect / widgetAspect; // 视频更高，左右留边
    }
    program.setUniformValue("scale", sx, sy);

    m_vao.bind();
    glDrawArrays(GL_TRIANGLE_STRIP, 0, 4);
    m_vao.release();

    program.release();
}

void GLVideoWidget::resizeGL(int w, int h)
{
    // 重置投影
    glViewport(0, 0, w, h);
}

// 上传路径只认 YUV420P 三平面；其他格式（nv12 / 10bit 等）
// 直接把 data[1] 当 U 平面会读错，部分格式甚至没有独立平面
const AVFrame *GLVideoWidget::ensureYuv420p(const AVFrame *f)
{
    // YUVJ420P 已废弃，但内存布局与 YUV420P 完全一致，差别只在 color range
    //（J 表示 full range）。着色器本按 full range 计算，直传最省事也最准确；
    // 交给 swscale 会多打一条 "deprecated pixel format" 并多做一次 full->limited 压缩
    if (f->format == AV_PIX_FMT_YUV420P || f->format == AV_PIX_FMT_YUVJ420P)
        return f;

    m_sws = sws_getCachedContext(m_sws,
        f->width, f->height, static_cast<AVPixelFormat>(f->format),
        f->width, f->height, AV_PIX_FMT_YUV420P,
        SWS_BILINEAR, nullptr, nullptr, nullptr);
    if (!m_sws)
    {
        qWarning() << "sws_getCachedContext failed, source format:" << f->format;
        return nullptr;
    }

    if (!m_converted)
    {
        m_converted = av_frame_alloc();
        if (!m_converted)
        {
            qWarning() << "av_frame_alloc for converted frame failed";
            return nullptr;
        }
    }

    if (m_converted->width != f->width || m_converted->height != f->height)
    {
        av_frame_unref(m_converted);
        m_converted->format = AV_PIX_FMT_YUV420P;
        m_converted->width = f->width;
        m_converted->height = f->height;
        if (av_frame_get_buffer(m_converted, 0) < 0)
        {
            qWarning() << "av_frame_get_buffer failed for" << f->width << "x" << f->height;
            return nullptr;
        }
    }

    const int scaled = sws_scale(m_sws,
        f->data, f->linesize, 0, f->height,
        m_converted->data, m_converted->linesize);
    if (scaled <= 0)
    {
        qWarning() << "sws_scale failed, source format:" << f->format;
        return nullptr;
    }

    return m_converted;
}

void GLVideoWidget::uploadFrame(const AVFrame *f)
{
    const int w = f->width;
    const int h = f->height;
    const int cw = w / 2;
    const int ch = h / 2;
    const bool resize = (w != m_texWidth || h != m_texHeight);

    glPixelStorei(GL_UNPACK_ALIGNMENT, 1);

    // core profile 已移除 GL_LUMINANCE，三个平面固定用单通道 GL_R8 + GL_RED
    const GLenum internalFormat = GL_R8;
    const GLenum pixelFormat = GL_RED;

    auto uploadPlane = [&](GLuint tex, int planeW, int planeH, int lineSize, const void *pixels) {
        glBindTexture(GL_TEXTURE_2D, tex);

        // GL_UNPACK_ROW_LENGTH 的单位是像素；三个平面都是单通道 1 字节/像素，
        // 所以可以直接用 linesize。用完必须复位，否则会影响后续所有纹理上传
        glPixelStorei(GL_UNPACK_ROW_LENGTH, lineSize);

        if (resize)
        {
            glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
            glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
            // 视频宽高不保证是 2 的幂，必须 clamp，否则会采样到边缘外的重复内容
            glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
            glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
            glTexImage2D(GL_TEXTURE_2D, 0, internalFormat,
                planeW, planeH, 0,
                pixelFormat, GL_UNSIGNED_BYTE,
                pixels);
        }
        else
        {
            // 尺寸没变，只覆盖内容，省掉每帧的显存分配
            glTexSubImage2D(GL_TEXTURE_2D, 0, 0, 0,
                planeW, planeH,
                pixelFormat, GL_UNSIGNED_BYTE,
                pixels);
        }
    };

    // Y
    uploadPlane(texY, w, h, f->linesize[0], f->data[0]);
    // U
    uploadPlane(texU, cw, ch, f->linesize[1], f->data[1]);
    // V
    uploadPlane(texV, cw, ch, f->linesize[2], f->data[2]);

    glPixelStorei(GL_UNPACK_ROW_LENGTH, 0);

    if (resize)
    {
        m_texWidth = w;
        m_texHeight = h;
    }
}

// 按帧的色彩范围给出 YUV -> RGB 的映射参数。
// YUVJ* 语义上就是 full range；其余看 color_range，UNSPECIFIED 依视频标准按 limited 处理
void GLVideoWidget::updateColorRange(const AVFrame *f)
{
    const bool isJFormat = f->format == AV_PIX_FMT_YUVJ420P ||
                           f->format == AV_PIX_FMT_YUVJ422P ||
                           f->format == AV_PIX_FMT_YUVJ444P ||
                           f->format == AV_PIX_FMT_YUVJ440P;
    const bool fullRange = isJFormat || f->color_range == AVCOL_RANGE_JPEG;

    if (fullRange)
    {
        m_yOffset = 0.0f;
        m_yScale = 1.0f;
        m_cOffset = 0.5f;
        m_cScale = 1.0f;
    }
    else
    {
        // limited: Y 16-235, UV 16-240
        m_yOffset = 16.0f / 255.0f;
        m_yScale = 255.0f / 219.0f;
        m_cOffset = 128.0f / 255.0f;
        m_cScale = 255.0f / 224.0f;
    }
}

void GLVideoWidget::showFrame(const AVFrame *f)
{
    const AVFrame *src = ensureYuv420p(f);
    if (!src)
        return;

    updateColorRange(src);
    uploadFrame(src);
}

void GLVideoWidget::takeLatestFrame()
{
    // 解码快于刷新时丢弃中间帧，否则队列会稳定积压到上限，延迟随之固定
    AVFrame *latest = nullptr;
    while (AVFrame *next = m_queue->pop())
    {
        if (latest)
            av_frame_free(&latest);
        latest = next;
    }

    if (!latest)
        return;

    if (m_frame) av_frame_free(&m_frame);
    m_frame = latest;
    showFrame(m_frame);
}

void GLVideoWidget::takeFrameByClock(qint64 clockUs)
{
    if (m_useLatestOnly)
    {
        takeLatestFrame();
        return;
    }

    // 单帧落后超过 1 秒：不是抖动，而是两路时间轴整体错开
    // （非交错 MP4 里音频段整体排在视频段之前时会这样）。直接退化，
    // 不等累计 60 次丢帧，否则开头几秒会一直是黑屏
    const AVFrame *probe = m_queue->peek();
    if (probe && probe->pts != AV_NOPTS_VALUE && clockUs - probe->pts > 1000000)
    {
        m_useLatestOnly = true;
        qWarning() << "Video lags audio clock by" << (clockUs - probe->pts) / 1000
                   << "ms, falling back to latest-frame mode";
    }
    if (m_useLatestOnly)
    {
        takeLatestFrame();
        return;
    }

    // 1) 丢掉已经明显落后于主时钟的帧，避免延迟越积越大
    int dropped = 0;
    while (dropped < 8)
    {
        const AVFrame *head = m_queue->peek();
        if (!head || head->pts == AV_NOPTS_VALUE)
            break;
        if (clockUs - head->pts <= kDropThresholdUs)
            break;

        AVFrame *late = m_queue->pop();
        av_frame_free(&late);
        ++dropped;
    }
    if (dropped > 0)
        qDebug() << "Dropped" << dropped << "video frames behind audio clock";

    // 连续 60 次 tick 都在丢帧，说明不是单帧抖动，而是两路时间轴整体错开
    // （非交错 MP4：一个 track 的包整体排在另一个之后，实测有文件前 1 秒全是
    // 音频包，音频时钟领先视频 1 秒）。继续按音频时钟只会一直丢到 EOF，
    // 这里退化为"只显示最新帧"，播放速度由解码端的实时节流保证
    if (dropped > 0)
    {
        if (++m_desyncCount > 60)
        {
            m_useLatestOnly = true;
            qWarning() << "Audio/video timeline mismatch, falling back to latest-frame mode";
        }
    }
    else if (m_queue->hasFrame())
    {
        // 有帧且不需要丢，才算恢复正常；队列空（解码还没产出）时保持计数，
        // 否则"丢一帧→空 tick→丢一帧"永远累计不到阈值
        m_desyncCount = 0;
    }
    if (m_useLatestOnly)
    {
        takeLatestFrame();
        return;
    }

    // 2) 队首还没到显示时间就保留上一帧，等下一次 tick
    const AVFrame *head = m_queue->peek();
    if (!head)
        return;

    if (head->pts != AV_NOPTS_VALUE && head->pts - clockUs > kWaitThresholdUs)
    {
        // 连续等同一帧太久，说明视频 PTS 与音频时钟不在同一时间轴，
        // 继续严格对齐只会永久黑屏，同样退化为"只显示最新帧"
        if (++m_waitCount > 60)
        {
            m_waitCount = 0;
            m_useLatestOnly = true;
            qWarning() << "Video PTS never catches up with audio clock, falling back to latest-frame mode";
            takeLatestFrame();
        }
        return;
    }
    m_waitCount = 0;

    // 3) 到点了，取出来显示
    AVFrame *f = m_queue->pop();
    if (!f)
        return;

    if (m_frame) av_frame_free(&m_frame);
    m_frame = f;
    showFrame(m_frame);
}
