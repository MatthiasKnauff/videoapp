#include "importer.h"
#include <QFileInfo>
#include "engine/source.h"
#include "media/decoder.h"
#include "settingsdialog.h"

namespace va::app {

Importer::Importer(QObject* parent)
    : QThread(parent)
{
    qRegisterMetaType<va::MediaItem>("va::MediaItem");
    qRegisterMetaType<va::app::Thumbnails>("va::app::Thumbnails");
}

Importer::~Importer()
{
    cancel();
    wait();
}

void Importer::enqueue(const QStringList& paths)
{
    {
        QMutexLocker l(&mutex_);
        queue_ += paths;
    }
    cancel_ = false;
    if (!isRunning()) start();
}

void Importer::enqueueThumbnails(const MediaItem& item)
{
    {
        QMutexLocker l(&mutex_);
        thumbQueue_.push_back(item);
    }
    cancel_ = false;
    if (!isRunning()) start();
}

void Importer::cancel()
{
    cancel_ = true;
    QMutexLocker l(&mutex_);
    queue_.clear();
    thumbQueue_.clear();
}

void Importer::run()
{
    for (;;) {
        QString path;
        MediaItem thumbItem;
        bool haveThumb = false;
        {
            QMutexLocker l(&mutex_);
            if (!queue_.isEmpty()) path = queue_.takeFirst();
            else if (!thumbQueue_.isEmpty()) {
                thumbItem = thumbQueue_.takeFirst();
                haveThumb = true;
            } else break;
        }
        if (cancel_) break;
        if (haveThumb) {
            QString proxy = thumbItem.proxyPath.isEmpty() ? engine::proxyPathFor(thumbItem, cacheDir_, SettingsDialog::proxyLensSize()) : thumbItem.proxyPath;
            emit thumbnailsReady(makeThumbnails(thumbItem, QFileInfo(proxy).exists() ? proxy : QString()));
            continue;
        }
        QString err;
        MediaItem item = engine::inspectFile(path, &err);
        if (!item.error.isEmpty() || item.duration <= 0) {
            emit failed(path, item.error.isEmpty() ? err : item.error);
            continue;
        }
        emit inspected(item);
        QString id = item.id;
        QString proxy = engine::makeProxy(item, cacheDir_, SettingsDialog::proxyLensSize(), [&](double f, const QString& t) { emit progress(id, f, t); }, &err, [&] { return cancel_.load(); });
        if (cancel_) break;
        if (proxy.isEmpty()) {
            emit failed(path, "Vorschau-Datei: " + err);
            emit thumbnailsReady(makeThumbnails(item, QString()));
            continue;
        }
        item.proxyPath = proxy;
        emit proxyReady(id, proxy);
        emit thumbnailsReady(makeThumbnails(item, proxy));
    }
    emit queueEmpty();
}

Thumbnails Importer::makeThumbnails(const MediaItem& item, const QString& proxyPath)
{
    Thumbnails th;
    th.mediaId = item.id;
    int n = std::clamp(int(item.duration / 2.0), 8, 120);
    th.interval = item.duration / n;
    QString path = proxyPath.isEmpty() ? item.path : proxyPath;
    int stream = proxyPath.isEmpty() ? item.trackIndex[0] : 0;
    media::VideoDecoder dec;
    if (!dec.open(path.toStdString(), stream, false)) return th;
    media::Frame f;
    bool dualProxy = !proxyPath.isEmpty() && item.kind == MediaKind::DualFisheye;
    for (int i = 0; i < n && !cancel_; ++i) {
        double t = (i + 0.5) * th.interval;
        if (!dec.seek(t) || !dec.next(f)) break;
        std::vector<uint8_t> rgb;
        int w = 0, h = 0;
        bool ok;
        if (dualProxy) ok = media::frameToRgb(f, 160, 160, rgb, w, h, 0, 0, f.width / 2, f.height); // linkes Objektivbild
        else if (item.kind == MediaKind::DualFisheye && item.sideBySide) ok = media::frameToRgb(f, 160, 160, rgb, w, h, 0, 0, f.width / 2, f.height);
        else ok = media::frameToRgb(f, 240, 160, rgb, w, h);
        if (!ok) break;
        QImage img(rgb.data(), w, h, w * 3, QImage::Format_RGB888);
        th.images.push_back(img.copy());
    }
    return th;
}

} // namespace va::app
