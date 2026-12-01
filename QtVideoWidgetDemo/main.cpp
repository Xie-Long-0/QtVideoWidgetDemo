#include "QtVideoWidgetDemo.h"
#include <QtWidgets/QApplication>

extern "C" {
#include "libavutil/log.h"
}

int main(int argc, char *argv[])
{
    // FFmpeg 默认 INFO 级别会往 stderr 刷大量解封装/探测信息，
    // 只保留 warning 及以上，免得把我们自己的日志和真正的警告淹掉
    av_log_set_level(AV_LOG_WARNING);

    QApplication app(argc, argv);
    QtVideoWidgetDemo window;
    window.show();
    return app.exec();
}
