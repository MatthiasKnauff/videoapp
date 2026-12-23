#include <QApplication>
#include <QIcon>
#include <QSurfaceFormat>
#include "mainwindow.h"
#include "media/probe.h"
#include "theme.h"

int main(int argc, char** argv)
{
    QSurfaceFormat fmt;
    fmt.setVersion(3, 3);
    fmt.setProfile(QSurfaceFormat::CoreProfile);
    fmt.setSwapInterval(1);
    QSurfaceFormat::setDefaultFormat(fmt);
    QApplication app(argc, argv);
    va::app::theme::apply(app);
    app.setWindowIcon(QIcon(":/icons/icon_256.png"));
    QCoreApplication::setOrganizationName("Knauff");
    QCoreApplication::setApplicationName("VideoApp");
    va::media::initFFmpeg();
    va::app::MainWindow w;
    w.show();
    QStringList files;
    QString selfTest;
    for (int i = 1; i < argc; ++i) {
        QString a = QString::fromLocal8Bit(argv[i]);
        if (a == "--selbsttest" && i + 1 < argc) selfTest = QString::fromLocal8Bit(argv[++i]);
        else files << a;
    }
    if (!selfTest.isEmpty()) w.selfTest(selfTest);
    if (!files.isEmpty()) w.importFiles(files);
    return app.exec();
}
