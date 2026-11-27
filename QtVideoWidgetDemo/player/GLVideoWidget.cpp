#include "GLVideoWidget.h"
#include <QDebug>

extern "C" {
#include "libswscale/swscale.h"
}

static const char *vsrc = R"(
attribute vec4 vertexIn;
attribute vec2 textureIn;
varying vec2 texCoord;
void main() {
    gl_Position = vertexIn;
    texCoord = textureIn;
})";

static const char *fsrc = R"(
varying vec2 texCoord;
uniform sampler2D texY;
uniform sampler2D texU;
uniform sampler2D texV;

void main() {
    float y = texture2D(texY, texCoord).r;
    float u = texture2D(texU, texCoord).r - 0.5;
    float v = texture2D(texV, texCoord).r - 0.5;

    vec3 rgb;
    rgb.r = y + 1.402 * v;
    rgb.g = y - 0.344 * u - 0.714 * v;
    rgb.b = y + 1.772 * u;

    gl_FragColor = vec4(rgb, 1.0);
})";

GLVideoWidget::GLVideoWidget(FrameQueue *q, QWidget *parent)
    : QOpenGLWidget(parent), m_queue(q)
{
    QTimer *timer = new QTimer(this);
    connect(timer, &QTimer::timeout, this, [this]() { update(); });
    timer->start(16);
}

GLVideoWidget::~GLVideoWidget()
{
    if (m_frame) av_frame_free(&m_frame);
    if (m_converted) av_frame_free(&m_converted);
    if (m_sws) sws_freeContext(m_sws);

    // 纹理释放需要当前 context 有效
    if (context())
    {
        makeCurrent();
        if (texY) glDeleteTextures(1, &texY);
        if (texU) glDeleteTextures(1, &texU);
        if (texV) glDeleteTextures(1, &texV);
        doneCurrent();
    }
}

void GLVideoWidget::initializeGL()
{
    initializeOpenGLFunctions();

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
    m_programReady = true;

    glGenTextures(1, &texY);
    glGenTextures(1, &texU);
    glGenTextures(1, &texV);
}

void GLVideoWidget::paintGL()
{
    glClear(GL_COLOR_BUFFER_BIT);

    // link 失败时没有可用的 program，继续画只会得到黑屏且掩盖问题
    if (!m_programReady)
        return;

    AVFrame *f = m_queue->pop();
    if (f)
    {
        if (m_frame) av_frame_free(&m_frame);
        m_frame = f;

        const AVFrame *src = ensureYuv420p(m_frame);
        if (src)
            uploadFrame(src);
    }

    program.bind();

    glActiveTexture(GL_TEXTURE0);
    glBindTexture(GL_TEXTURE_2D, texY);
    program.setUniformValue("texY", 0);

    glActiveTexture(GL_TEXTURE1);
    glBindTexture(GL_TEXTURE_2D, texU);
    program.setUniformValue("texU", 1);

    glActiveTexture(GL_TEXTURE2);
    glBindTexture(GL_TEXTURE_2D, texV);
    program.setUniformValue("texV", 2);

    // 简单全屏quad
    GLfloat vertices[] = {
        -1, -1,  0, 1,
         1, -1,  1, 1,
        -1,  1,  0, 0,
         1,  1,  1, 0
    };

    glEnableVertexAttribArray(0);
    glEnableVertexAttribArray(1);

    glVertexAttribPointer(0, 2, GL_FLOAT, 0, 4 * sizeof(float), vertices);
    glVertexAttribPointer(1, 2, GL_FLOAT, 0, 4 * sizeof(float), vertices + 2);

    glDrawArrays(GL_TRIANGLE_STRIP, 0, 4);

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
    int w = f->width;
    int h = f->height;

    glPixelStorei(GL_UNPACK_ALIGNMENT, 1);

    // Y
    glBindTexture(GL_TEXTURE_2D, texY);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
    glPixelStorei(GL_UNPACK_ROW_LENGTH, f->linesize[0]);
    glTexImage2D(GL_TEXTURE_2D, 0, GL_LUMINANCE,
        w, h, 0,
        GL_LUMINANCE, GL_UNSIGNED_BYTE,
        f->data[0]);

    // U
    glBindTexture(GL_TEXTURE_2D, texU);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
    glPixelStorei(GL_UNPACK_ROW_LENGTH, f->linesize[1]);
    glTexImage2D(GL_TEXTURE_2D, 0, GL_LUMINANCE,
        w / 2, h / 2, 0,
        GL_LUMINANCE, GL_UNSIGNED_BYTE,
        f->data[1]);

    // V
    glBindTexture(GL_TEXTURE_2D, texV);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
    glPixelStorei(GL_UNPACK_ROW_LENGTH, f->linesize[2]);
    glTexImage2D(GL_TEXTURE_2D, 0, GL_LUMINANCE,
        w / 2, h / 2, 0,
        GL_LUMINANCE, GL_UNSIGNED_BYTE,
        f->data[2]);
}
