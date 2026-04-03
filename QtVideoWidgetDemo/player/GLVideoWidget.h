#pragma once
#include <QOpenGLWidget>
#include <QOpenGLFunctions>
#include <QOpenGLShaderProgram>
#include <QTimer>
#include "FrameQueue.h"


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

    QOpenGLShaderProgram program;
    GLuint texY, texU, texV;

    void uploadFrame(AVFrame *f);
};
