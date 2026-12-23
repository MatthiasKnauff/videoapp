// Export: Film (Clips, Übergänge, Ton, Musik) → MP4 (SDR/HLG/PQ, optional Dolby Vision 8.1).
#pragma once
#include <QString>
#include <functional>
#include "core/project.h"
#include "media/decoder.h"

namespace va::engine {

struct ExportJob {
    Project project;
    QString outPath;
    QString cacheDir;
    bool hwaccel = true;
    bool proxy = false;             // Vorschau-Dateien statt Originale (schnell, geringe Qualität)
    QString doviTool;               // Pfad zu dovi_tool (für Dolby Vision 8.1), leer = nicht verfügbar
};

using ExportProgress = std::function<void(double fraction, const QString& text)>;
using Cancelled = std::function<bool()>;

/// Tonspur des Films mischen (Clips mit Tempo/Lautstärke, Übergänge als Überblendung, Musik mit Ausblenden).
media::AudioBuffer mixFilmAudio(const Project& p, int sampleRate, double* durationOut = nullptr, const Cancelled& cancelled = nullptr);

/// Ausgabegröße aus Seitenverhältnis und Zielbreite.
/// Seitenverhältnis als Zahl (Breite/Höhe) aus "9:16", "16:9", "1:1", "4:5", "4:3", "3:4", "2.35:1".
double aspectRatio(const QString& aspect);
/// Ausgabegröße aus langer Kante und Seitenverhältnis (gerade Zahlen).
std::pair<int, int> outputSize(const ExportSettings& s);

class Exporter {
public:
    bool run(const ExportJob& job, const ExportProgress& progress, const Cancelled& cancelled = nullptr);
    const QString& error() const { return error_; }
    const QString& info() const { return info_; }

private:
    bool applyDolbyVision(const ExportJob& job, const QString& hdr10File, const ExportProgress& progress);
    QString error_, info_;
};

} // namespace va::engine
