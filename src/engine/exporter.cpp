#include "exporter.h"
#include <QDir>
#include <QElapsedTimer>
#include <QFile>
#include <QFileInfo>
#include <QProcess>
#include <QCoreApplication>
#include <QDir>
#include <QFileInfo>
#include <QTemporaryDir>
#include <algorithm>
#include <future>
#include <cmath>
#include "compositor.h"
#include "media/encoder.h"
#include "render/stitcher.h"

extern "C" {
#include <libavutil/rational.h>
}

namespace va::engine {

double aspectRatio(const QString& aspect)
{
    if (aspect == "9:16") return 9.0 / 16.0;
    if (aspect == "1:1") return 1.0;
    if (aspect == "4:5") return 4.0 / 5.0;
    if (aspect == "4:3") return 4.0 / 3.0;
    if (aspect == "3:4") return 3.0 / 4.0;
    if (aspect == "2.35:1") return 2.35;
    return 16.0 / 9.0;
}

std::pair<int, int> outputSize(const ExportSettings& s)
{
    double ar = aspectRatio(s.aspect);
    int base = std::max(16, s.longEdge);
    int w, h;
    if (ar >= 1) {
        w = base;
        h = int(std::lround(base / ar));
    } else {
        h = base;
        w = int(std::lround(base * ar));
    }
    w = std::max(16, w / 2 * 2);
    h = std::max(16, h / 2 * 2);
    return { w, h };
}

static void addStretched(std::vector<float>& dst, size_t dstFrames, double filmStart, const media::AudioBuffer& src, const Clip* clip, double speed, double gain, int rate, int ch, double rampIn, double rampOut, double outLen)
{
    // Quelle mit Tempo |speed| bzw. Tempo-Rampe des Clips (Rückwärts: umgekehrt) an Filmposition einmischen
    size_t n = size_t(std::max(0.0, outLen) * rate);
    size_t start = size_t(std::max(0.0, filmStart) * rate);
    size_t srcFrames = src.frames();
    bool rev = speed < 0 && (!clip || clip->speedRamp.empty());
    double sp = std::max(0.01, std::abs(speed));
    bool ramp = clip && !clip->speedRamp.empty();
    // Rampe: Quellposition je 1 ms Ausgabezeit vorberechnen (dazwischen linear)
    std::vector<double> map;
    if (ramp) {
        size_t m = size_t(outLen * 1000) + 2;
        map.resize(m);
        for (size_t k = 0; k < m; ++k) map[k] = clip->srcAtOut(k / 1000.0) * rate;
    }
    for (size_t i = 0; i < n; ++i) {
        size_t o = start + i;
        if (o >= dstFrames) break;
        double pos;
        if (ramp) {
            double ms = double(i) * 1000.0 / rate;
            size_t k = std::min(map.size() - 2, size_t(ms));
            pos = map[k] + (map[k + 1] - map[k]) * (ms - double(k));
        } else {
            pos = i * sp;
        }
        if (rev) pos = double(srcFrames) - 1 - pos;
        if (pos < 0 || pos + 1 >= double(srcFrames)) continue;
        size_t p0 = size_t(pos);
        double f = pos - double(p0);
        double t = double(i) / rate;
        double g = gain;
        if (rampIn > 0 && t < rampIn) g *= t / rampIn;
        if (rampOut > 0 && t > outLen - rampOut) g *= std::max(0.0, (outLen - t) / rampOut);
        for (int c = 0; c < ch; ++c) {
            float a = src.samples[p0 * size_t(ch) + size_t(c)];
            float b = src.samples[(p0 + 1) * size_t(ch) + size_t(c)];
            dst[o * size_t(ch) + size_t(c)] += float((a + (b - a) * f) * g);
        }
    }
}

media::AudioBuffer mixFilmAudio(const Project& p, int rate, double* durationOut, const Cancelled& cancelled)
{
    media::AudioBuffer out;
    out.sampleRate = rate;
    out.channels = 2;
    double dur = p.filmDuration();
    if (durationOut) *durationOut = dur;
    size_t frames = size_t(std::ceil(dur * rate)) + rate / 10;
    out.samples.assign(frames * 2, 0.0f);
    for (size_t i = 0; i < p.clips.size(); ++i) {
        if (cancelled && cancelled()) break;
        const Clip& c = p.clips[i];
        const MediaItem* m = p.mediaById(c.mediaId);
        if (!m || m->audioIndex < 0 || c.gain <= 0) continue;
        media::AudioBuffer src;
        if (!media::decodeAudio(m->path.toStdString(), m->audioIndex, rate, 2, src, c.start, c.length())) continue;
        double filmStart = p.clipFilmStart(i);
        double outLen = c.outLength();
        // Ton an Schnitten kurz ein-/ausblenden (8 ms gegen Knackser); bei Übergängen über deren Dauer
        double rampIn = 0.008, rampOut = 0.008;
        if (i > 0 && p.clips[i - 1].transition.type != "keiner") rampIn = std::min(p.clips[i - 1].transition.duration, std::min(p.clips[i - 1].outLength(), outLen) / 2);
        if (i + 1 < p.clips.size() && c.transition.type != "keiner") rampOut = std::min(c.transition.duration, std::min(outLen, p.clips[i + 1].outLength()) / 2);
        addStretched(out.samples, frames, filmStart, src, &c, c.speed, c.gain, rate, 2, rampIn, rampOut, outLen);
    }
    if (p.music && !p.music->path.isEmpty() && p.music->gain > 0) {
        media::AudioBuffer mus;
        if (media::decodeAudio(p.music->path.toStdString(), -1, rate, 2, mus, p.music->offset, dur + 0.5)) {
            addStretched(out.samples, frames, 0, mus, nullptr, 1.0, p.music->gain, rate, 2, 0.0, p.music->fadeOut, dur);
        }
    }
    for (auto& s : out.samples) s = std::clamp(s, -1.0f, 1.0f);
    return out;
}

bool Exporter::run(const ExportJob& job, const ExportProgress& progress, const Cancelled& cancelled)
{
    error_.clear();
    const Project& p = job.project;
    if (p.clips.empty()) {
        error_ = "Keine Clips im Film";
        return false;
    }
    render::OffscreenGl gl;
    std::string err;
    if (!gl.create(&err)) {
        error_ = QString::fromStdString(err);
        return false;
    }
    Compositor comp;
    if (!comp.init(&err)) {
        error_ = QString::fromStdString(err);
        return false;
    }
    auto [w, h] = outputSize(p.exportSettings);
    const QString& fmt = p.exportSettings.format;
    color::Output out = color::Output::SDR;
    media::Transfer tr = media::Transfer::SDR709;
    bool tenBit = false, h264 = false;
    if (fmt == "hlg") { out = color::Output::HLG; tr = media::Transfer::HLG; tenBit = true; }
    else if (fmt == "pq" || fmt == "dovi81") { out = color::Output::PQ; tr = media::Transfer::PQ; tenBit = true; }
    else if (fmt == "h264") { h264 = true; }
    comp.setProject(&p, job.cacheDir, job.proxy, 1280, job.hwaccel);
    comp.setOutput(w, h, out);
    comp.setStabilize(p.exportSettings.stabilize);
    double fps = p.exportSettings.fps;
    if (fps <= 0) {
        const MediaItem* m = p.mediaById(p.clips[0].mediaId);
        fps = m && m->fps > 0 ? m->fps : 30;
    }
    double dur = p.filmDuration();
    int64_t total = int64_t(std::llround(dur * fps));
    if (total <= 0) {
        error_ = "Film ist leer";
        return false;
    }
    QString outPath = job.outPath;
    QString encodePath = fmt == "dovi81" ? outPath + ".hdr10.mp4" : outPath;
    media::EncodeSettings es;
    es.path = encodePath.toStdString();
    es.width = w;
    es.height = h;
    AVRational fr = av_d2q(fps, 100000);
    es.fpsNum = fr.num;
    es.fpsDen = fr.den;
    es.h264 = h264;
    es.tenBit = tenBit;
    es.quality = p.exportSettings.quality;
    es.bitrateMbps = p.exportSettings.bitrateMbps;
    es.transfer = tr;
    es.maxCll = 1000;
    es.maxFall = 400;
    es.audio = true;
    es.comment = "Video-App";
    media::Encoder enc;
    if (!enc.open(es)) {
        error_ = QString::fromStdString(enc.error());
        return false;
    }
    info_ = QString("Encoder: %1, %2×%3, %4 fps").arg(QString::fromStdString(enc.videoCodecUsed())).arg(w).arg(h).arg(fps, 0, 'f', 2);
    if (progress) progress(0, "Ton mischen …");
    media::AudioBuffer audio = mixFilmAudio(p, es.audioRate, nullptr, cancelled);
    // Pipeline: Bild N wird gerendert und ausgelesen, während Bild N−1 im Hintergrund umgerechnet und encodiert wird
    size_t audioPos = 0;
    std::vector<uint16_t> rgb, rgbEnc;
    std::future<bool> encoding;
    bool encodeFailed = false;
    auto pushFrame = [&](std::vector<uint16_t>& buf, int64_t i) {
        if (!enc.pushVideoRgb16(buf.data(), size_t(w) * 6, false)) return false;
        size_t want = size_t(std::llround(double(i + 1) * es.audioRate / fps));
        want = std::min(want, audio.frames());
        if (want > audioPos) {
            enc.pushAudio(audio.samples.data() + audioPos * 2, want - audioPos);
            audioPos = want;
        }
        return true;
    };
    // Zeitmessung je Stufe (für die Meldung am Ende): Rendern, Auslesen, Warten auf den Encoder
    double tRender = 0, tRead = 0, tWait = 0;
    QElapsedTimer clock;
    clock.start();
    for (int64_t i = 0; i < total; ++i) {
        if (cancelled && cancelled()) {
            if (encoding.valid()) encoding.wait();
            error_ = "abgebrochen";
            enc.finish();
            QFile::remove(encodePath);
            return false;
        }
        double t = double(i) / fps;
        qint64 t0 = clock.nsecsElapsed();
        if (!comp.renderFilm(t, &err)) {
            if (encoding.valid()) encoding.wait();
            error_ = QString::fromStdString(err);
            enc.finish();
            return false;
        }
        qint64 t1 = clock.nsecsElapsed();
        comp.readPixels16(rgb);
        qint64 t2 = clock.nsecsElapsed();
        if (encoding.valid() && !encoding.get()) encodeFailed = true;
        qint64 t3 = clock.nsecsElapsed();
        tRender += double(t1 - t0) * 1e-9;
        tRead += double(t2 - t1) * 1e-9;
        tWait += double(t3 - t2) * 1e-9;
        if (encodeFailed) {
            error_ = QString::fromStdString(enc.error());
            return false;
        }
        std::swap(rgb, rgbEnc);
        encoding = std::async(std::launch::async, pushFrame, std::ref(rgbEnc), i);
        if (progress && (i % 5 == 0 || i + 1 == total)) progress(double(i + 1) / total * (fmt == "dovi81" ? 0.9 : 1.0), QString("Bild %1 von %2").arg(i + 1).arg(total));
    }
    if (encoding.valid() && !encoding.get()) {
        error_ = QString::fromStdString(enc.error());
        return false;
    }
    if (total > 0) {
        double n = double(total);
        info_ += QString("\n%1 Bilder, %2 ms je Bild (Rendern %3 ms, Auslesen %4 ms, Warten auf Encoder %5 ms)")
                    .arg(total).arg(clock.elapsed() / n, 0, 'f', 0).arg(tRender / n * 1000, 0, 'f', 0).arg(tRead / n * 1000, 0, 'f', 0).arg(tWait / n * 1000, 0, 'f', 0);
    }
    if (!enc.finish()) {
        error_ = QString::fromStdString(enc.error());
        return false;
    }
    if (fmt == "dovi81") {
        if (!applyDolbyVision(job, encodePath, progress)) return false;
    }
    if (progress) progress(1.0, "fertig");
    return true;
}

bool Exporter::applyDolbyVision(const ExportJob& job, const QString& hdr10File, const ExportProgress& progress)
{
    if (job.doviTool.isEmpty() || !QFile::exists(job.doviTool)) {
        error_ = "dovi_tool fehlt – Dolby Vision konnte nicht erzeugt werden (HDR10-Datei liegt unter " + hdr10File + ")";
        return false;
    }
    QTemporaryDir tmp;
    QString hevc = tmp.path() + "/bl.hevc";
    QString rpu = tmp.path() + "/rpu.bin";
    QString inj = tmp.path() + "/bl_rpu.hevc";
    QString cfg = tmp.path() + "/dovi.json";
    // 1. HEVC-Elementarstrom (Annex B) ausgeben
    if (progress) progress(0.91, "Dolby Vision: Videostrom auslesen");
    // ffmpeg.exe liegt neben der App (aus dem FFmpeg-Paket), sonst im PATH
    QString ffmpegExe = QDir(QCoreApplication::applicationDirPath()).filePath("ffmpeg.exe");
    if (!QFile::exists(ffmpegExe)) ffmpegExe = QDir(QFileInfo(job.doviTool).absolutePath()).filePath("ffmpeg.exe");
    if (!QFile::exists(ffmpegExe)) ffmpegExe = "ffmpeg";
    QProcess ff;
    ff.start(ffmpegExe, { "-y", "-v", "error", "-i", hdr10File, "-c:v", "copy", "-bsf:v", "hevc_mp4toannexb", "-f", "hevc", hevc });
    ff.waitForFinished(-1);
    if (ff.exitCode() != 0 || !QFile::exists(hevc)) {
        error_ = "Dolby Vision: HEVC-Strom konnte nicht ausgelesen werden (ffmpeg fehlt?)";
        return false;
    }
    QFile cf(cfg);
    cf.open(QIODevice::WriteOnly);
    cf.write("{\n  \"cm_version\": \"V40\",\n  \"profile\": \"8.1\",\n  \"length\": 1,\n  \"level6\": { \"max_display_mastering_luminance\": 1000, \"min_display_mastering_luminance\": 1, \"max_content_light_level\": 1000, \"max_frame_average_light_level\": 400 }\n}\n");
    cf.close();
    if (progress) progress(0.93, "Dolby Vision: Metadaten erzeugen");
    QProcess gen;
    gen.start(job.doviTool, { "generate", "-j", cfg, "-o", rpu });
    gen.waitForFinished(-1);
    QProcess inject;
    inject.start(job.doviTool, { "inject-rpu", "-i", hevc, "--rpu-in", rpu, "-o", inj });
    inject.waitForFinished(-1);
    if (inject.exitCode() != 0 || !QFile::exists(inj)) {
        error_ = "Dolby Vision: RPU konnte nicht eingefügt werden: " + QString::fromLocal8Bit(inject.readAllStandardError());
        return false;
    }
    if (progress) progress(0.97, "Dolby Vision: Datei zusammensetzen");
    QProcess mux;
    mux.start(ffmpegExe, { "-y", "-v", "error", "-i", inj, "-i", hdr10File, "-map", "0:v:0", "-map", "1:a?", "-c", "copy", "-tag:v", "dvh1", "-strict", "unofficial", "-movflags", "+faststart", job.outPath });
    mux.waitForFinished(-1);
    if (mux.exitCode() != 0 || !QFile::exists(job.outPath)) {
        error_ = "Dolby Vision: Muxen fehlgeschlagen";
        return false;
    }
    QFile::remove(hdr10File);
    return true;
}

} // namespace va::engine
