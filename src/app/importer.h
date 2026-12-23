// Import im Hintergrund: Datei untersuchen, Vorschau-Datei (Proxy) erzeugen, Vorschaubilder für den Filmstreifen.
#pragma once
#include <QImage>
#include <QMutex>
#include <QStringList>
#include <QThread>
#include <QVector>
#include <atomic>
#include "core/project.h"

namespace va::app {

struct Thumbnails {
    QString mediaId;
    double interval = 1;            // Sekunden je Bild
    QVector<QImage> images;
};

class Importer : public QThread {
    Q_OBJECT
public:
    explicit Importer(QObject* parent = nullptr);
    ~Importer() override;
    void setCacheDir(const QString& dir) { cacheDir_ = dir; }
    /// Dateien in die Warteschlange; der Thread läuft, bis sie leer ist.
    void enqueue(const QStringList& paths);
    /// Nur Vorschaubilder für ein schon bekanntes Medium (z. B. nach Projekt öffnen)
    void enqueueThumbnails(const MediaItem& item);
    void cancel();

signals:
    void inspected(const va::MediaItem& item);
    void progress(const QString& mediaId, double fraction, const QString& text);
    void proxyReady(const QString& mediaId, const QString& proxyPath);
    void thumbnailsReady(const va::app::Thumbnails& thumbs);
    void failed(const QString& path, const QString& error);
    void queueEmpty();

protected:
    void run() override;

private:
    Thumbnails makeThumbnails(const MediaItem& item, const QString& proxyPath);
    QString cacheDir_;
    QMutex mutex_;
    QStringList queue_;
    QVector<MediaItem> thumbQueue_;
    std::atomic<bool> cancel_ { false };
};

} // namespace va::app

Q_DECLARE_METATYPE(va::MediaItem)
Q_DECLARE_METATYPE(va::app::Thumbnails)
