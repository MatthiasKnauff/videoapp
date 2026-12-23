// Decoder für Video-, Daten- und Audiospuren (libavcodec).
#pragma once
#include <cstdint>
#include <memory>
#include <string>
#include <vector>

struct AVFormatContext;
struct AVCodecContext;
struct AVFrame;
struct AVPacket;
struct SwsContext;
struct SwrContext;
struct AVBufferRef;

namespace va::media {

/// Dekodiertes Bild, planar YUV 4:2:0, 8 Bit (uint8) oder 10/12/16 Bit (uint16 little endian).
struct Frame {
    int width = 0, height = 0;
    int bitDepth = 8;
    bool fullRange = false;
    std::string colorSpace, colorTrc, colorPrimaries;
    double pts = 0;                 // Sekunden
    int64_t index = -1;             // laufende Nummer seit Spulen/Start (−1 unbekannt)
    std::vector<uint8_t> y, u, v;   // Zeilenlänge: width·bps bzw. (width/2)·bps
    size_t bytesPerSample() const { return bitDepth > 8 ? 2 : 1; }
    size_t strideY() const { return size_t(width) * bytesPerSample(); }
    size_t strideC() const { return size_t((width + 1) / 2) * bytesPerSample(); }
    int chromaW() const { return (width + 1) / 2; }
    int chromaH() const { return (height + 1) / 2; }
    bool empty() const { return y.empty(); }
};

/// Bild (8/10 Bit, planar) in RGB 8 Bit umrechnen, auf höchstens maxW×maxH verkleinert (Seitenverhältnis bleibt);
/// optional nur ein Ausschnitt (x, y, w, h in Pixeln der Quelle). Liefert Breite/Höhe des Ergebnisses.
bool frameToRgb(const Frame& f, int maxW, int maxH, std::vector<uint8_t>& rgb, int& outW, int& outH, int cropX = 0, int cropY = 0, int cropW = 0, int cropH = 0);

class VideoDecoder {
public:
    VideoDecoder();
    ~VideoDecoder();
    VideoDecoder(const VideoDecoder&) = delete;
    VideoDecoder& operator=(const VideoDecoder&) = delete;

    /// streamIndex: Stream-Index in der Datei (aus probe()); hwaccel: Hardware-Decoder versuchen (CUDA/D3D11/VAAPI).
    bool open(const std::string& path, int streamIndex, bool hwaccel = false);
    void close();
    bool isOpen() const { return fmt_ != nullptr; }
    const std::string& error() const { return error_; }
    bool hwActive() const { return hwDevice_ != nullptr; }

    int width() const { return width_; }
    int height() const { return height_; }
    double fps() const { return fps_; }
    double duration() const { return duration_; }

    /// Zum Zeitpunkt springen: das nächste next() liefert das erste Bild mit pts >= sec (bzw. das nächstgelegene).
    bool seek(double sec);
    /// Nächstes Bild; false am Ende oder bei Fehler.
    bool next(Frame& out);

private:
    bool decodeOne(Frame& out);
    bool convert(AVFrame* f, Frame& out);
    AVFormatContext* fmt_ = nullptr;
    AVCodecContext* codec_ = nullptr;
    AVFrame* frame_ = nullptr;
    AVFrame* swFrame_ = nullptr;
    AVPacket* pkt_ = nullptr;
    SwsContext* sws_ = nullptr;
    AVBufferRef* hwDevice_ = nullptr;
    int stream_ = -1;
    int width_ = 0, height_ = 0;
    double fps_ = 0, duration_ = 0;
    double seekTarget_ = -1;
    int64_t counter_ = 0;
    bool eof_ = false;
    std::string error_;
};

/// Pakete einer Datenspur (z. B. DJI "djmd") der Reihe nach lesen.
class DataReader {
public:
    DataReader();
    ~DataReader();
    bool open(const std::string& path, int streamIndex);
    /// Nächstes Paket (Rohbytes + pts in Sekunden); false am Ende.
    bool next(std::vector<uint8_t>& data, double& pts);
    /// Alle Pakete lesen.
    static std::vector<std::pair<double, std::vector<uint8_t>>> readAll(const std::string& path, int streamIndex, size_t maxPackets = 0);

private:
    AVFormatContext* fmt_ = nullptr;
    AVPacket* pkt_ = nullptr;
    int stream_ = -1;
};

/// Audiospur komplett in interleaved float32 (−1..1) wandeln.
struct AudioBuffer {
    int sampleRate = 0;
    int channels = 0;
    std::vector<float> samples; // interleaved
    size_t frames() const { return channels ? samples.size() / size_t(channels) : 0; }
    double duration() const { return sampleRate ? double(frames()) / sampleRate : 0; }
};

/// startSec/lengthSec: Ausschnitt (lengthSec <= 0: bis zum Ende).
bool decodeAudio(const std::string& path, int streamIndex, int sampleRate, int channels, AudioBuffer& out, double startSec = 0, double lengthSec = -1, std::string* error = nullptr);

} // namespace va::media
