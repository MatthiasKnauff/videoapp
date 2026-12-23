// Projektmodell: Medien, Clips (Klick-Schnitt), Übergänge, Musik, Einstellungen.
// Gespeichert als JSON (.vaprojekt).
#pragma once
#include <QJsonObject>
#include <QString>
#include <optional>
#include <string>
#include <vector>
#include <cmath>
#include "color.h"
#include "rig.h"
#include "stabilize.h"

namespace va {

enum class MediaKind { DualFisheye, Flat, Equirect };

struct MediaItem {
    QString id;
    QString path;
    QString name;
    MediaKind kind = MediaKind::Flat;
    QString source;                 // "DJI", "Insta360", "iPhone", …
    QString model;                  // Kameramodell
    double duration = 0;
    double fps = 30;
    int width = 0, height = 0;      // Spurgröße (bei DualFisheye: ein Objektivbild)
    int bitDepth = 8;
    bool sideBySide = false;
    int trackIndex[2] { 0, 1 };     // Stream-Indizes der Objektivspuren bzw. [0] = Hauptvideo
    int audioIndex = -1;
    int dataIndex = -1;             // DJI djmd
    QString colorTrc;
    color::Input colorInput = color::Input::SDR709;
    bool colorAuto = true;
    QString lutPath;
    bool hasAttitude = false;       // Lagedaten vorhanden
    QString rigNote;
    Adjust adjust;
    double seamScore = -1;
    QString proxyPath;              // Vorschau-Datei (side-by-side, klein)
    QString error;

    QJsonObject toJson() const;
    static MediaItem fromJson(const QJsonObject& o);
};

/// Blickart (Projektion der Ausgabe)
/// Flat = Linear (geradlinig), Panini = „Dewarp/UltraWide“ (weit, senkrechte Linien bleiben gerade),
/// Cylindrical = „MegaView“ (zylindrisch, für breite Formate), Fisheye, Stereographic = Kleiner Planet,
/// Equirect = Rundumbild, Auto = Projektion nach Sichtfeld (eng: linear, weit: Panini, sehr weit: Planet)
enum class ViewKind { Flat, Fisheye, Stereographic, Equirect, Panini, Cylindrical, Auto };
/// Für Auto: tatsächliche Projektion zu einem Sichtfeld
ViewKind resolveViewKind(ViewKind k, double fovDeg);

/// Blick auf das Rundumbild zu einem Zeitpunkt (Keyframe); ein Clip hat mindestens einen.
struct Keyframe {
    double t = 0;                   // Zeit relativ zum Clipanfang (s)
    double yaw = 0, pitch = 0, roll = 0, fov = 90;
    ViewKind kind = ViewKind::Flat;
    QString easing = "weich";       // "linear" | "weich" | "halten"
};

/// Blick zu einer Clipzeit aus den Keyframes (interpoliert)
struct ViewState {
    double yaw = 0, pitch = 0, roll = 0, fov = 90;
    ViewKind kind = ViewKind::Flat;
};
ViewState viewAt(const std::vector<Keyframe>& keys, double t);
QString viewKindName(ViewKind k);
ViewKind viewKindFromName(const QString& s);

struct ColorAdjust {
    double brightness = 0, contrast = 1, saturation = 1, sharpness = 0;
    double exposure = 0;            // Blenden (EV)
    double denoise = 0;             // Entrauschen 0 … 1 (räumlich + zeitlich über Nachbarbilder)
};

struct Transition {
    QString type = "ueberblenden";  // "keiner", "ueberblenden", "schwarz", "weiss", "wischen", "zoom", "schwenk", …
    double duration = 0.5;
};

struct Clip {
    QString id;
    QString mediaId;
    double start = 0, end = 0;      // Quellzeit (s)
    std::vector<Keyframe> keyframes { Keyframe {} };
    double speed = 1.0;             // Wiedergabetempo (0.25 … 8), negativ = rückwärts
    /// Tempo-Rampe: Stützstellen (Quellzeit relativ zum Clipanfang, Tempo), linear interpoliert; leer = konstantes speed
    std::vector<std::pair<double, double>> speedRamp;
    bool mirror = false;
    ColorAdjust color;
    StabMode stab = StabMode::HorizonFollow;
    bool stabDefault = true;        // Projektstandard übernehmen
    Transition transition;          // zum nächsten Clip
    double gain = 1.0;              // Tonlautstärke des Clips
    double length() const { return end - start; }                       // Quelldauer
    double outLength() const;                                           // Dauer im Film
    /// Tempo an einer Quellzeit (relativ zum Clipanfang)
    double speedAtSrc(double srcRel) const;
    /// Quellzeit (relativ zum Clipanfang, 0 … length) zu einer Ausgabezeit im Clip
    double srcAtOut(double outT) const;
    /// Ausgabezeit zu einer Quellzeit (relativ)
    double outAtSrc(double srcRel) const;
    ViewState viewAtClipTime(double t) const { return viewAt(keyframes, t); }

    QJsonObject toJson() const;
    static Clip fromJson(const QJsonObject& o);
};

struct MusicTrack {
    QString path;
    QString title, artist, license, licenseUrl, sourceUrl, attribution;
    double offset = 0;              // Startversatz im Musikstück (s)
    double gain = 0.8;
    double fadeOut = 2.0;
    double bpm = 0;
    std::vector<double> beats;      // Beat-Zeiten im Musikstück (s)

    QJsonObject toJson() const;
    static MusicTrack fromJson(const QJsonObject& o);
};

struct ExportSettings {
    int longEdge = 3840;            // Auflösung der langen Bildkante (4K = 3840)
    QString aspect = "9:16";        // Standard Hochformat; "16:9", "1:1", "4:5", "4:3", "2.35:1"
    QString format = "hlg";         // "sdr", "hlg", "pq", "dovi81", "h264"
    int quality = 20;
    int bitrateMbps = 0;
    double fps = 0;                 // 0 = wie Quelle
    bool stabilize = true;
};

struct Project {
    int version = 3;
    QString path;
    std::vector<MediaItem> media;
    std::vector<Clip> clips;
    std::optional<MusicTrack> music;
    double clipLength = 3.0;        // Standardlänge eines Klick-Clips (s)
    bool beatSnap = true;
    StabMode stabDefault = StabMode::HorizonFollow;
    double stabSmooth = 1.0;
    Transition transitionDefault;
    ExportSettings exportSettings;
    QString viewMode = "film";      // "clip" | "film"

    const MediaItem* mediaById(const QString& id) const;
    MediaItem* mediaById(const QString& id);
    const Clip* clipById(const QString& id) const;
    Clip* clipById(const QString& id);
    /// Gesamtdauer des Films (Übergänge überlappen)
    double filmDuration() const;
    /// Startzeit eines Clips im Film
    double clipFilmStart(size_t index) const;

    QJsonObject toJson() const;
    static Project fromJson(const QJsonObject& o);
    bool save(const QString& path, QString* error = nullptr) const;
    static std::optional<Project> load(const QString& path, QString* error = nullptr);
};

/// Klick-Schnitt: Clip um den Klickpunkt anlegen (Länge gesamt), an Dateigrenzen verschoben,
/// Überlappungen mit vorhandenen Clips desselben Mediums werden zusammengeführt.
Clip* addClick(Project& p, const QString& mediaId, double time, double length, double mediaDuration);
/// Clip-Grenzen auf Beats runden: Länge auf ganze Beat-Abstände, Klickmitte bleibt.
double snapLengthToBeats(double length, double beatInterval);
/// Klick-Schnitt mit den Projekteinstellungen: Standardlänge (bei Musik auf Beats gerastet, Übergangs-Überlappung
/// berücksichtigt), Blick des neuen Clips = view (falls angegeben), Standard-Übergang. Liefert den Clip (ggf. zusammengeführt).
Clip* clickCut(Project& p, const QString& mediaId, double time, const ViewState* view = nullptr);

QString stabModeName(StabMode m);
StabMode stabModeFromName(const QString& s);
QString newId();

} // namespace va
