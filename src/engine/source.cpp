#include "source.h"
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QStandardPaths>
#include <QCryptographicHash>
#include <algorithm>
#include <cmath>
#include "core/dji.h"
#include "core/insta.h"
#include "media/decoder.h"
#include "media/encoder.h"

extern "C" {
#include <libswscale/swscale.h>
#include <libavutil/pixfmt.h>
}

namespace va::engine {

int Source::lensWidth() const { return item.sideBySide ? item.width / 2 : item.width; }
int Source::lensHeight() const { return item.height; }

static QString readSrtColorHint(const QString& videoPath)
{
    QFileInfo fi(videoPath);
    for (const QString& ext : { "SRT", "srt" }) {
        QFile f(fi.absolutePath() + "/" + fi.completeBaseName() + "." + ext);
        if (!f.open(QIODevice::ReadOnly)) continue;
        QString head = QString::fromLatin1(f.read(4096));
        int i = head.indexOf("color_md");
        if (i >= 0) {
            QString rest = head.mid(i + 8, 40);
            QString val;
            for (QChar c : rest) {
                if (c.isLetterOrNumber() || c == '_' || c == '-') val += c;
                else if (!val.isEmpty()) break;
            }
            return val;
        }
    }
    return QString();
}

MediaItem inspectFile(const QString& path, QString* error)
{
    MediaItem m;
    m.id = newId();
    m.path = path;
    m.name = QFileInfo(path).fileName();
    media::ProbeResult pr = media::probe(path.toStdString());
    if (!pr.ok()) {
        m.error = QString::fromStdString(pr.error);
        if (error) *error = m.error;
        return m;
    }
    if (pr.video.empty()) {
        m.error = "Keine Videospur";
        if (error) *error = m.error;
        return m;
    }
    m.source = QString::fromStdString(pr.sourceHint);
    m.duration = pr.duration;
    const media::VideoStream& v0 = pr.video[0];
    m.fps = v0.fps > 0 ? v0.fps : 30;
    m.bitDepth = v0.bitDepth;
    m.colorTrc = QString::fromStdString(v0.colorTrc);
    m.audioIndex = pr.audio.empty() ? -1 : pr.audio[0].index;
    for (const auto& d : pr.data)
        if (d.codecTag == "djmd" || d.handler.find("DJI") != std::string::npos) m.dataIndex = d.index;
    if (m.dataIndex < 0 && !pr.data.empty() && m.source == "DJI") m.dataIndex = pr.data[0].index;
    QString hint = readSrtColorHint(path);
    if (pr.kind == media::FileKind::DualFisheye) {
        m.kind = MediaKind::DualFisheye;
        m.sideBySide = pr.sideBySide;
        const auto& a = pr.video[size_t(pr.lensTrack[0])];
        m.width = a.width;
        m.height = a.height;
        m.trackIndex[0] = a.index;
        m.trackIndex[1] = pr.video[size_t(pr.lensTrack[1])].index;
        m.fps = a.fps > 0 ? a.fps : m.fps;
        m.bitDepth = a.bitDepth;
        m.colorTrc = QString::fromStdString(a.colorTrc);
        // Kalibrierung lesen, um Modell/Hinweis zu kennen
        QString lower = path.toLower();
        if (lower.endsWith(".osv")) {
            auto pk = media::DataReader::readAll(path.toStdString(), m.dataIndex, 1);
            if (!pk.empty()) {
                auto clip = dji::Clip::parse(pk[0].second.data(), pk[0].second.size());
                if (clip) {
                    m.model = QString::fromStdString(clip->modelName());
                    if (auto rig = clip->rig(m.sideBySide ? m.width / 2.0 : m.width)) {
                        m.rigNote = QString::fromStdString(rig->note);
                        // Spuren in Objektiv-Reihenfolge (trackIndex[i] = Spur von Kalibrier-Objektiv i)
                        if (!m.sideBySide && rig->lenses.size() >= 2)
                            for (int i = 0; i < 2; ++i) m.trackIndex[i] = pr.video[size_t(rig->lenses[size_t(i)].track)].index;
                    } else m.rigNote = "DJI: keine Kalibrierdaten in der Datei";
                    m.hasAttitude = clip->imuRateHz.has_value() || !pk[0].second.empty();
                }
            } else {
                m.rigNote = "DJI: Metadatenspur fehlt";
            }
            m.adjust.flat = m.model.contains("Avata");
        } else if (lower.endsWith(".insv")) {
            try {
                insta::File f = insta::File::read(path.toStdString());
                m.model = QString::fromStdString(f.meta.camera);
                if (auto rig = f.rig(m.sideBySide ? m.width / 2.0 : m.width)) {
                    m.rigNote = QString::fromStdString(rig->note);
                    if (!m.sideBySide && rig->lenses.size() >= 2)
                        for (int i = 0; i < 2; ++i) m.trackIndex[i] = pr.video[size_t(rig->lenses[size_t(i)].track)].index;
                } else m.rigNote = "Insta360: keine Kalibrierdaten in der Datei";
                m.hasAttitude = f.imu.size() > 10 && !f.exposure.empty();
                m.adjust.flat = true;
                m.adjust.stickConeDeg = 25; // Selfie-Stick an der Kameraunterseite ausblenden
            } catch (const std::exception& e) {
                m.rigNote = QString("Insta360: ") + e.what();
            }
        } else {
            m.rigNote = "Unbekannte Kamera – ideales Fischauge";
        }
        if (m.model.isEmpty()) m.model = m.source.isEmpty() ? "Unbekannt" : m.source;
    } else {
        m.kind = pr.kind == media::FileKind::Equirect ? MediaKind::Equirect : MediaKind::Flat;
        m.width = v0.width;
        m.height = v0.height;
        m.trackIndex[0] = v0.index;
        m.trackIndex[1] = v0.index;
        m.model = m.source.isEmpty() ? "Video" : m.source;
    }
    m.colorInput = color::guessInput(m.colorTrc.toStdString(), m.source.toStdString(), m.model.toStdString(), hint.toStdString());
    m.colorAuto = true;
    return m;
}

std::shared_ptr<Source> loadSource(const MediaItem& item, QString* error)
{
    auto s = std::make_shared<Source>();
    s->item = item;
    s->probe = media::probe(item.path.toStdString());
    if (!s->probe.ok()) {
        if (error) *error = QString::fromStdString(s->probe.error);
        return nullptr;
    }
    if (item.kind != MediaKind::DualFisheye) return s;
    double lensW = s->lensWidth();
    QString lower = item.path.toLower();
    if (lower.endsWith(".osv")) {
        auto packets = media::DataReader::readAll(item.path.toStdString(), item.dataIndex);
        if (!packets.empty()) {
            auto clip = dji::Clip::parse(packets[0].second.data(), packets[0].second.size());
            if (clip) {
                s->rig = clip->rig(lensW);
                std::vector<dji::Frame> frames;
                frames.reserve(packets.size());
                for (const auto& [pts, data] : packets) {
                    if (auto fr = dji::Frame::parse(data.data(), data.size())) {
                        s->clock.add(pts, double(fr->tsUs));
                        frames.push_back(std::move(*fr));
                    }
                }
                s->attitude = AttitudeTrack::fromDji(frames, clip->imuRateHz.value_or(0));
                s->imuLoaded = !s->attitude.empty();
                if (clip->sensorReadoutNs) s->readoutSec = double(*clip->sensorReadoutNs) * 1e-9;
            }
        }
    } else if (lower.endsWith(".insv")) {
        try {
            insta::File f = insta::File::read(item.path.toStdString());
            s->rig = f.rig(lensW);
            if (!f.imu.empty() && !f.exposure.empty()) {
                s->attitude = AttitudeTrack::fromInsta(f.imu);
                // Bild k ↔ Belichtung base+k; base = Belichtung, die first_frame_timestamp am nächsten liegt
                double fft = f.meta.firstFrameTimestampUs ? double(*f.meta.firstFrameTimestampUs) : double(f.exposure.front().first);
                size_t base = 0;
                double best = 1e18;
                for (size_t i = 0; i < f.exposure.size(); ++i) {
                    double d = std::abs(double(f.exposure[i].first) - fft);
                    if (d < best) {
                        best = d;
                        base = i;
                    }
                }
                double delta = f.meta.gyroTimestampMs.value_or(0) * 1000.0;
                double fps = item.fps > 0 ? item.fps : 30;
                if (f.meta.rollingShutterMs) s->readoutSec = *f.meta.rollingShutterMs * 1e-3;
                for (size_t k = 0; base + k < f.exposure.size(); ++k) {
                    const auto& e = f.exposure[base + k];
                    s->clock.add(double(k) / fps, double(e.first) + delta - e.second * 0.5e6);
                }
                s->imuLoaded = true;
            }
        } catch (const std::exception& e) {
            s->error = e.what();
        }
    }
    if (!s->rig) s->rig = Rig::ideal(lensW, 200);
    return s;
}

QString defaultCacheDir()
{
    QString d = QStandardPaths::writableLocation(QStandardPaths::CacheLocation);
    if (d.isEmpty()) d = QDir::tempPath() + "/video-app";
    QDir().mkpath(d + "/vorschau");
    return d;
}

QString proxyPathFor(const MediaItem& item, const QString& cacheDir, int lensSize)
{
    QFileInfo fi(item.path);
    QString key = QString::fromLatin1(QCryptographicHash::hash((item.path + "|" + QString::number(fi.size()) + "|" + fi.lastModified().toString(Qt::ISODate) + "|" + QString::number(lensSize)).toUtf8(), QCryptographicHash::Sha1).toHex().left(16));
    return cacheDir + "/vorschau/" + fi.completeBaseName() + "-" + key + ".mp4";
}

QString makeProxy(const MediaItem& item, const QString& cacheDir, int lensSize, const Progress& progress, QString* error, const std::function<bool()>& cancelled)
{
    QString out = proxyPathFor(item, cacheDir, lensSize);
    if (QFile::exists(out)) return out;
    QDir().mkpath(QFileInfo(out).absolutePath());
    QString tmp = out + ".teil";
    bool dual = item.kind == MediaKind::DualFisheye;
    int n = dual && !item.sideBySide ? 2 : 1;
    std::vector<std::unique_ptr<media::VideoDecoder>> dec;
    for (int i = 0; i < n; ++i) {
        auto d = std::make_unique<media::VideoDecoder>();
        if (!d->open(item.path.toStdString(), item.trackIndex[i], true)) {
            if (error) *error = QString::fromStdString(d->error());
            return QString();
        }
        dec.push_back(std::move(d));
    }
    int outW, outH;
    if (dual) {
        outW = lensSize * 2;
        outH = lensSize;
    } else {
        double f = double(lensSize * 2) / std::max(item.width, 1);
        outW = int(std::lround(item.width * std::min(1.0, f) / 2)) * 2;
        outH = int(std::lround(item.height * std::min(1.0, f) / 2)) * 2;
    }
    media::EncodeSettings es;
    es.path = tmp.toStdString();
    es.width = outW;
    es.height = outH;
    AVRational fr = av_d2q(item.fps > 0 ? item.fps : 30, 100000);
    es.fpsNum = fr.num;
    es.fpsDen = fr.den;
    es.h264 = true;
    es.tenBit = false;
    es.quality = 20;
    es.audio = false;
    es.transfer = media::Transfer::SDR709;
    media::Encoder enc;
    if (!enc.open(es)) {
        if (error) *error = QString::fromStdString(enc.error());
        return QString();
    }
    std::vector<uint8_t> y(size_t(outW) * outH), u(size_t(outW / 2) * (outH / 2)), v(u.size());
    SwsContext* sws[2] = { nullptr, nullptr };
    media::Frame f[2];
    int64_t total = int64_t(item.duration * item.fps);
    int64_t count = 0;
    bool ok = true;
    for (;;) {
        if (cancelled && cancelled()) {
            ok = false;
            break;
        }
        bool got = true;
        for (int i = 0; i < n; ++i) got = dec[size_t(i)]->next(f[i]) && got;
        if (!got) break;
        for (int i = 0; i < n; ++i) {
            const media::Frame& fr0 = f[i];
            AVPixelFormat sf = fr0.bitDepth > 8 ? AV_PIX_FMT_YUV420P10LE : AV_PIX_FMT_YUV420P;
            int tw = (dual && !item.sideBySide) ? lensSize : outW;
            int th = outH;
            sws[i] = sws_getCachedContext(sws[i], fr0.width, fr0.height, sf, tw, th, AV_PIX_FMT_YUV420P, SWS_AREA, nullptr, nullptr, nullptr);
            const uint8_t* sd[3] = { fr0.y.data(), fr0.u.data(), fr0.v.data() };
            int sl[3] = { int(fr0.strideY()), int(fr0.strideC()), int(fr0.strideC()) };
            int xoff = (dual && !item.sideBySide) ? i * lensSize : 0;
            uint8_t* dd[3] = { y.data() + xoff, u.data() + xoff / 2, v.data() + xoff / 2 };
            int dl[3] = { outW, outW / 2, outW / 2 };
            sws_scale(sws[i], sd, sl, 0, fr0.height, dd, dl);
        }
        if (!enc.pushVideoYuv420(y.data(), outW, u.data(), v.data(), outW / 2)) {
            ok = false;
            if (error) *error = QString::fromStdString(enc.error());
            break;
        }
        ++count;
        if (progress && (count % 10 == 0)) progress(total > 0 ? std::min(0.99, double(count) / total) : 0, QString("Vorschau %1").arg(item.name));
    }
    for (auto& s : sws)
        if (s) sws_freeContext(s);
    bool fin = enc.finish();
    if (!ok || !fin) {
        QFile::remove(tmp);
        if (error && error->isEmpty()) *error = ok ? QString::fromStdString(enc.error()) : "abgebrochen";
        return QString();
    }
    QFile::rename(tmp, out);
    if (progress) progress(1.0, QString("Vorschau %1 fertig").arg(item.name));
    return out;
}

} // namespace va::engine
