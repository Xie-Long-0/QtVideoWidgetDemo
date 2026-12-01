#pragma once
#include <QOpenGLWidget>
#include <QOpenGLFunctions>
#include <QOpenGLShaderProgram>
#include <QTimer>
#include "FrameQueue.h"

struct SwsContext;

class GLVideoWidget : public QOpenGLWidget, protected QOpenGLFunctions
{
public:
    GLVideoWidget(FrameQueue *q, QWidget *parent = nullptr);
    ~GLVideoWidget();

protected:
    void initializeGL() override;
    void paintGL() override;
    void resizeGL(int w, int h) override;

private:
    FrameQueue *m_queue;
    AVFrame *m_frame = nullptr;

    // 非 YUV420P 输入的转换上下文，只在格式不匹配时创建
    SwsContext *m_sws = nullptr;
    AVFrame *m_converted = nullptr;

    QOpenGLShaderProgram program;
    GLuint texY = 0, texU = 0, texV = 0;
    bool m_programReady = false;

    // 纹理尺寸缓存：尺寸不变时走 glTexSubImage2D，避免每帧重新分配显存
    int m_texWidth = 0;
    int m_texHeight = 0;

    // YUV -> RGB 的范围参数，full range 与 limited range 各一套
    float m_yOffset = 0.0f;
    float m_yScale = 1.0f;
    float m_cOffset = 0.5f;
    float m_cScale = 1.0f;

    void uploadFrame(const AVFrame *f);
    const AVFrame *ensureYuv420p(const AVFrame *f);
    void updateColorRange(const AVFrame *f);
};
