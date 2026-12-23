// videoapp-cli: Kommandozeile für Tests und Stapelverarbeitung.
//   info <datei>
//   still <datei> --zeit S --aus bild.png [--rundum] [--yaw G --pitch G --fov G] [--stab aus|horizont-folgt|richtung-fest|nur-horizont] [--sdr|--hlg]
//   export <projekt.vaprojekt> --aus film.mp4 [--vorschau]
//   schnell <datei> --klicks 5,12,20 [--laenge 3] --aus film.mp4 [--format sdr|hlg|pq|h264] [--breite 1920] [--stab …] [--ohne-ton]
#include <QCommandLineParser>
#include <QCoreApplication>
#include <QGuiApplication>
#include <QImage>
#include <QTextStream>
#include <cstdio>
#include "core/project.h"
#include "engine/compositor.h"
#include "engine/exporter.h"
#include "engine/source.h"
#include "media/encoder.h"
#include "render/stitcher.h"

using namespace va;

static QTextStream& out()
{
    static QTextStream s(stdout);
    return s;
}

static int cmdInfo(const QStringList& args)
{
    if (args.size() < 2) {
        out() << "Datei fehlt\n";
        return 2;
    }
    QString err;
    MediaItem m = engine::inspectFile(args[1], &err);
    if (!m.error.isEmpty()) {
        out() << "Fehler: " << m.error << "\n";
        return 1;
    }
    out() << "Datei:      " << m.name << "\n"
          << "Art:        " << (m.kind == MediaKind::DualFisheye ? "zwei Fischaugen" : m.kind == MediaKind::Equirect ? "Rundumbild" : "flach") << (m.sideBySide ? " (nebeneinander)" : "") << "\n"
          << "Kamera:     " << m.model << " (" << m.source << ")\n"
          << "Größe:      " << m.width << "×" << m.height << ", " << m.bitDepth << " Bit, " << m.fps << " fps, " << m.duration << " s\n"
          << "Farbe:      " << m.colorTrc << " → Profil " << int(m.colorInput) << "\n"
          << "Kalibrier.: " << m.rigNote << "\n"
          << "Lagedaten:  " << (m.hasAttitude ? "ja" : "nein") << "\n";
    auto src = engine::loadSource(m, &err);
    if (src && src->rig) {
        out() << "Objektive:  " << src->rig->lenses.size() << ", Achsenwinkel " << src->rig->axisAngleDeg() << "°\n";
        for (size_t i = 0; i < src->rig->lenses.size(); ++i) {
            const auto& l = src->rig->lenses[i];
            out() << "  " << i << ": Spur " << l.track << ", " << QString::fromStdString(l.lens.modelName()) << ", θmax " << l.lens.maxTheta / D2R << "°, Mittelpunkt " << l.lens.cx << "/" << l.lens.cy << "\n";
        }
        out() << "Lage:       " << src->attitude.size() << " Abtastungen, Uhr " << src->clock.points().size() << " Stützstellen\n";
    }
    auto encs = media::probeEncoders();
    out() << "Encoder:    ";
    for (const auto& e : encs)
        if (e.works) out() << QString::fromStdString(e.name) << " ";
    out() << "\n";
    return 0;
}

static int cmdStill(const QStringList& args, QCommandLineParser& p)
{
    if (args.size() < 2) return 2;
    QString err;
    MediaItem m = engine::inspectFile(args[1], &err);
    if (!m.error.isEmpty()) {
        out() << "Fehler: " << m.error << "\n";
        return 1;
    }
    // Naht-Diagnose: --naht aus|einfach|voll (einfach = ohne Nahtsuche und Angleich, nur Zwei-Band)
    if (!p.value("rolling").isEmpty()) m.adjust.rollingDir = p.value("rolling").toInt();
    if (p.isSet("rolling-flip2")) m.adjust.rollingFlip2 = true;
    if (p.value("naht") == "einfach") { m.adjust.seamCut = false; m.adjust.seamGain = false; m.adjust.seamFlow = false; }
    if (p.value("naht") == "aus") { m.adjust.seamCut = false; m.adjust.seamGain = false; m.adjust.seamFlow = false; m.adjust.blendWideDeg = 0; }
    Project proj;
    proj.media.push_back(m);
    proj.stabDefault = stabModeFromName(p.value("stab"));
    render::OffscreenGl gl;
    std::string e;
    if (!gl.create(&e)) {
        out() << "OpenGL: " << QString::fromStdString(e) << "\n";
        return 1;
    }
    engine::Compositor comp;
    if (!comp.init(&e)) {
        out() << QString::fromStdString(e) << "\n";
        return 1;
    }
    bool rundum = p.isSet("rundum");
    int w = p.value("breite").toInt();
    if (w <= 0) w = rundum ? 4096 : 1920;
    int h = rundum ? w / 2 : w * 9 / 16;
    if (!rundum && !p.value("seite").isEmpty()) {
        ExportSettings es;
        es.longEdge = w;
        es.aspect = p.value("seite");
        std::tie(w, h) = engine::outputSize(es);
    }
    comp.setProject(&proj, engine::defaultCacheDir(), false, 1280, true);
    comp.setOutput(w, h, p.isSet("hlg") ? color::Output::HLG : color::Output::SDR);
    ViewState v;
    v.kind = rundum ? ViewKind::Equirect : (p.value("art").isEmpty() ? ViewKind::Flat : viewKindFromName(p.value("art")));
    v.yaw = p.value("yaw").toDouble();
    v.pitch = p.value("pitch").toDouble();
    v.fov = p.value("fov").toDouble() > 0 ? p.value("fov").toDouble() : 90;
    double t = p.value("zeit").toDouble();
    if (!comp.renderMedia(m.id, t, v, p.value("stab") != "aus", &e)) {
        out() << "Fehler: " << QString::fromStdString(e) << "\n";
        return 1;
    }
    std::vector<uint8_t> rgb;
    comp.readPixels8(rgb);
    QImage img(w, h, QImage::Format_RGB888);
    for (int y = 0; y < h; ++y) memcpy(img.scanLine(y), rgb.data() + size_t(y) * w * 3, size_t(w) * 3);
    QString outFile = p.value("aus").isEmpty() ? "bild.png" : p.value("aus");
    img.save(outFile);
    out() << "geschrieben: " << outFile << "\n";
    return 0;
}

static int runExport(Project& proj, const QString& outFile, bool proxy)
{
    engine::ExportJob job;
    job.project = proj;
    job.outPath = outFile;
    job.cacheDir = engine::defaultCacheDir();
    job.proxy = proxy;
    engine::Exporter ex;
    QString last;
    bool ok = ex.run(job, [&](double f, const QString& text) {
        QString line = QString("%1 %  %2").arg(int(f * 100), 3).arg(text);
        if (line != last) {
            std::fprintf(stderr, "\r%s      ", qPrintable(line));
            last = line;
        }
    });
    std::fprintf(stderr, "\n");
    if (!ok) {
        out() << "Fehler: " << ex.error() << "\n";
        return 1;
    }
    out() << ex.info() << "\ngeschrieben: " << outFile << "\n";
    return 0;
}

static int cmdExport(const QStringList& args, QCommandLineParser& p)
{
    if (args.size() < 2) return 2;
    QString err;
    auto proj = Project::load(args[1], &err);
    if (!proj) {
        out() << "Fehler: " << err << "\n";
        return 1;
    }
    QString outFile = p.value("aus").isEmpty() ? "film.mp4" : p.value("aus");
    return runExport(*proj, outFile, p.isSet("vorschau"));
}

static int cmdSchnell(const QStringList& args, QCommandLineParser& p)
{
    if (args.size() < 2) return 2;
    QString err;
    MediaItem m = engine::inspectFile(args[1], &err);
    if (!m.error.isEmpty()) {
        out() << "Fehler: " << m.error << "\n";
        return 1;
    }
    if (!p.value("rolling").isEmpty()) m.adjust.rollingDir = p.value("rolling").toInt();
    Project proj;
    proj.media.push_back(m);
    proj.clipLength = p.value("laenge").toDouble() > 0 ? p.value("laenge").toDouble() : 3.0;
    proj.stabDefault = stabModeFromName(p.value("stab"));
    proj.exportSettings.format = p.value("format").isEmpty() ? "sdr" : p.value("format");
    proj.exportSettings.longEdge = p.value("breite").toInt() > 0 ? p.value("breite").toInt() : 1920;
    proj.exportSettings.aspect = p.value("seite").isEmpty() ? "16:9" : p.value("seite");
    proj.transitionDefault.type = p.value("uebergang").isEmpty() ? "ueberblenden" : p.value("uebergang");
    ViewState view;
    view.yaw = p.value("yaw").toDouble();
    view.pitch = p.value("pitch").toDouble();
    view.fov = p.value("fov").toDouble() > 0 ? p.value("fov").toDouble() : 90;
    view.kind = p.value("art").isEmpty() ? ViewKind::Flat : viewKindFromName(p.value("art"));
    for (const QString& s : p.value("klicks").split(',', Qt::SkipEmptyParts)) {
        Clip* c = clickCut(proj, m.id, s.toDouble(), &view);
        if (c) {
            c->color.denoise = p.value("entrauschen").toDouble();
            c->color.sharpness = p.value("schaerfe").toDouble();
            if (p.isSet("ohne-ton")) c->gain = 0;
        }
    }
    if (proj.clips.empty()) {
        out() << "keine Klicks (--klicks 5,12,20)\n";
        return 2;
    }
    if (!p.value("projekt").isEmpty()) proj.save(p.value("projekt"));
    QString outFile = p.value("aus").isEmpty() ? "film.mp4" : p.value("aus");
    return runExport(proj, outFile, p.isSet("vorschau"));
}

int main(int argc, char** argv)
{
    QGuiApplication app(argc, argv);
    QCoreApplication::setApplicationName("videoapp-cli");
    QCommandLineParser p;
    p.addPositionalArgument("befehl", "info | still | export | schnell");
    p.addPositionalArgument("datei", "Video- oder Projektdatei");
    p.addOption({ "zeit", "Zeitpunkt (s)", "s", "0" });
    p.addOption({ "naht", "Naht-Diagnose: voll (Standard) | einfach | aus", "art", "voll" });
    p.addOption({ "art", "Blickart: normal | dewarp | zylinder | fisheye | planet | rundum | auto", "art", "" });
    p.addOption({ "entrauschen", "Entrauschen 0…1 (schnell)", "x", "0" });
    p.addOption({ "rolling", "Rolling-Shutter-Ausgleich: 1 (Standard) | -1 | 0 aus (still)", "r", "" });
    p.addOption({ "rolling-flip2", "zweiter Sensor gegenläufig (still, Diagnose)" });
    p.addOption({ "schaerfe", "Schärfe 0…1 (schnell)", "x", "0" });
    p.addOption({ "aus", "Ausgabedatei", "datei" });
    p.addOption({ "rundum", "Rundumbild statt flacher Ansicht" });
    p.addOption({ "yaw", "Blick nach rechts/links (Grad)", "g", "0" });
    p.addOption({ "pitch", "Blick hoch/runter (Grad)", "g", "0" });
    p.addOption({ "fov", "Sichtfeld (Grad)", "g", "90" });
    p.addOption({ "stab", "Stabilisierung: aus | horizont-folgt | richtung-fest | nur-horizont", "modus", "horizont-folgt" });
    p.addOption({ "hlg", "HLG-Ausgabe (Standbild)" });
    p.addOption({ "breite", "Auflösung der langen Kante", "px" });
    p.addOption({ "seite", "Seitenverhältnis 16:9 | 9:16 | 1:1 | 4:5 | 2.35:1", "v", "" });
    p.addOption({ "format", "sdr | hlg | pq | h264 | dovi81", "f" });
    p.addOption({ "klicks", "Klickzeiten (s), kommagetrennt", "liste" });
    p.addOption({ "laenge", "Cliplänge (s)", "s" });
    p.addOption({ "uebergang", "Übergang: keiner | ueberblenden | schwarz | weiss | wischen-rechts | zoom | kreis", "typ" });
    p.addOption({ "ohne-ton", "Ton der Clips weglassen" });
    p.addOption({ "vorschau", "Vorschau-Dateien statt Originale" });
    p.addOption({ "projekt", "Projekt zusätzlich speichern", "datei" });
    p.addHelpOption();
    p.process(app);
    QStringList args = p.positionalArguments();
    if (args.isEmpty()) {
        out() << p.helpText();
        return 2;
    }
    QString cmd = args[0];
    if (cmd == "info") return cmdInfo(args);
    if (cmd == "still") return cmdStill(args, p);
    if (cmd == "export") return cmdExport(args, p);
    if (cmd == "schnell") return cmdSchnell(args, p);
    out() << "unbekannter Befehl\n";
    return 2;
}
