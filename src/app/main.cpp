#include <QApplication>
#include <QLabel>
int main(int argc, char** argv)
{
    QApplication app(argc, argv);
    QLabel l("Video-App – im Aufbau");
    l.show();
    return app.exec();
}
