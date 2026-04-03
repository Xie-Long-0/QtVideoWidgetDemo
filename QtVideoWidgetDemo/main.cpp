#include "QtVideoWidgetDemo.h"
#include <QtWidgets/QApplication>

int main(int argc, char *argv[])
{
    QApplication app(argc, argv);
    QtVideoWidgetDemo window;
    window.show();
    return app.exec();
}
