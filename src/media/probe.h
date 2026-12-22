// Dateiinformationen über FFmpeg (libavformat/libavcodec).
#pragma once
#include <cstdint>
#include <map>
#include <optional>
#include <string>
#include <vector>

namespace va::media {

struct VideoStream {
    int index = -1;          // Stream-Index in der Datei
    int width = 0, height = 0;
    double fps = 0;
    double duration = 0;     // s
    int64_t frames = 0;      // laut Container (0 = unbekannt)
    std::string codec;       // "hevc", "h264", …
    std::string pixFmt;      // "yuv420p", "yuv420p10le", …
    int bitDepth = 8;
    std::string colorPrimaries, colorTrc, colorSpace, colorRange;
    bool isThumbnail = false; // mjpeg-Vorschaubild
    int rotation = 0;         // Anzeige-Drehung (Grad)
};

struct AudioStream {
    int index = -1;
    std::string codec;
    int sampleRate = 0;
    int channels = 0;
    double duration = 0;
};

struct DataStream {
    int index = -1;
    std::string codecTag; // z. B. "djmd"
    std::string handler;
};

enum class FileKind { Flat, Equirect, DualFisheye, Unknown };

struct ProbeResult {
    std::string path;
    double duration = 0;
    std::vector<VideoStream> video;   // ohne Vorschaubilder
    std::vector<AudioStream> audio;
    std::vector<DataStream> data;
    std::map<std::string, std::string> tags; // Container-Tags (kleingeschrieben)
    FileKind kind = FileKind::Unknown;
    /// Bei DualFisheye: Indizes der beiden Objektivspuren (in `video`)
    int lensTrack[2] { -1, -1 };
    bool sideBySide = false;          // beide Objektive in einer Spur nebeneinander
    std::string sourceHint;           // "DJI", "Insta360", "iPhone", …
    std::string error;

    bool ok() const { return error.empty(); }
    const VideoStream* mainVideo() const { return video.empty() ? nullptr : &video[0]; }
};

ProbeResult probe(const std::string& path);

/// FFmpeg einmalig initialisieren (Logging dämpfen).
void initFFmpeg();
std::string ffmpegVersion();

} // namespace va::media
