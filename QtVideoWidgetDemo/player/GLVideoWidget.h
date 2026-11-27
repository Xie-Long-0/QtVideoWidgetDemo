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

    void uploadFrame(const AVFrame *f);
    const AVFrame *ensureYuv420p(const AVFrame *f);
};
