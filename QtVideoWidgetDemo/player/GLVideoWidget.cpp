#include "GLVideoWidget.h"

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
}

void GLVideoWidget::initializeGL()
{
    initializeOpenGLFunctions();

    program.addShaderFromSourceCode(QOpenGLShader::Vertex, vsrc);
    program.addShaderFromSourceCode(QOpenGLShader::Fragment, fsrc);
    if (!program.link())
    {
        qCritical() << "Shader link error:" << program.log();
    }

    glGenTextures(1, &texY);
    glGenTextures(1, &texU);
    glGenTextures(1, &texV);
}

void GLVideoWidget::paintGL()
{
    AVFrame *f = m_queue->pop();
    if (f)
    {
        if (m_frame) av_frame_free(&m_frame);
        m_frame = f;
        uploadFrame(f);
    }

    glClear(GL_COLOR_BUFFER_BIT);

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

void GLVideoWidget::uploadFrame(AVFrame *f)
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
