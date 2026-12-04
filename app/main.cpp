#include "MainWindow.h"

#include <QApplication>

int main(int argc, char *argv[])
{
    QApplication app(argc, argv);
    QCoreApplication::setOrganizationName(QStringLiteral("SerialSessionProject"));
    QCoreApplication::setApplicationName(QStringLiteral("SerialSession"));

    MainWindow window;
    window.show();
    return app.exec();
}
