// Geladene Quelle: Datei-Informationen, Kamera-Rig (Kalibrierung), Lagedaten
// und Zeitzuordnung Video ↔ Kamerauhr. Wird je Medium einmal aufgebaut.
#pragma once
#include <QString>
#include <functional>
#include <memory>
#include <optional>
#include <string>
#include "core/imu.h"
#include "core/project.h"
#include "core/rig.h"
#include "core/stabilize.h"
#include "media/probe.h"

namespace va::engine {

using Progress = std::function<void(double fraction, const QString& text)>;

struct Source {
    MediaItem item;
    media::ProbeResult probe;
    std::optional<Rig> rig;
    AttitudeTrack attitude;
    FrameClock clock;
    bool imuLoaded = false;
    double readoutSec = 0;          // Rolling Shutter: Auslesedauer eines Bildes (s), 0 = unbekannt
    QString error;

    bool stabilizable() const { return !attitude.empty() && !clock.empty(); }
    /// Tatsächliche Objektivbildgröße (bei side-by-side die halbe Spurbreite).
    int lensWidth() const;
    int lensHeight() const;
};

/// Datei untersuchen: Art, Kalibrierung, Farbprofil (ohne Vorschau-Datei).
MediaItem inspectFile(const QString& path, QString* error = nullptr);

/// Quelle vollständig laden (Rig, Lagedaten). Liefert nullptr bei Fehler.
std::shared_ptr<Source> loadSource(const MediaItem& item, QString* error = nullptr);

/// Vorschau-Datei (side-by-side, lensSize² je Objektiv, H.264) erzeugen; liefert Pfad.
QString makeProxy(const MediaItem& item, const QString& cacheDir, int lensSize, const Progress& progress, QString* error = nullptr, const std::function<bool()>& cancelled = nullptr);

/// Verzeichnis für Zwischendateien (Vorschau, LUTs).
QString defaultCacheDir();
QString proxyPathFor(const MediaItem& item, const QString& cacheDir, int lensSize);

} // namespace va::engine
