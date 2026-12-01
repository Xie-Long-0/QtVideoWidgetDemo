#include "QtVideoWidgetDemo.h"
#include <QtWidgets/QApplication>
#include <QSurfaceFormat>

extern "C" {
#include "libavutil/log.h"
}

int main(int argc, char *argv[])
{
    // FFmpeg 默认 INFO 级别会往 stderr 刷大量解封装/探测信息，
    // 只保留 warning 及以上，免得把我们自己的日志和真正的警告淹掉
    av_log_set_level(AV_LOG_WARNING);

    // 渲染路径按 OpenGL 3.3 core 编写（GLSL 330 + VAO + GL_R8）。
    // 必须在 QApplication 之前设成默认 format，QOpenGLWidget 创建 context 时
    // 才会按这个版本与剖面请求；放到 initializeGL 里就来不及了
    QSurfaceFormat format;
    format.setVersion(3, 3);
    format.setProfile(QSurfaceFormat::CoreProfile);
    format.setDepthBufferSize(0);
    format.setStencilBufferSize(0);
    QSurfaceFormat::setDefaultFormat(format);

    QApplication app(argc, argv);
    QtVideoWidgetDemo window;
    window.show();
    return app.exec();
}
