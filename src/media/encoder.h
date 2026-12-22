// Encoder: Videobilder (RGB 16 Bit oder planar YUV) + Ton → MP4 (HEVC/H.264), SDR/HLG/PQ.
#pragma once
#include <cstdint>
#include <string>
#include <vector>

struct AVFormatContext;
struct AVCodecContext;
struct AVStream;
struct AVFrame;
struct AVPacket;
struct SwsContext;
struct SwrContext;

namespace va::media {

enum class Transfer { SDR709, HLG, PQ };

struct EncodeSettings {
    std::string path;
    int width = 1920, height = 1080;
    int fpsNum = 30, fpsDen = 1;
    std::string videoCodec;     // "hevc_nvenc", "libx265", "h264_nvenc", "libx264" oder leer = automatisch (HEVC)
    bool h264 = false;          // bei automatischer Wahl H.264 statt HEVC
    bool tenBit = true;
    int quality = 20;           // CRF/CQ (kleiner = besser)
    int bitrateMbps = 0;        // > 0: Bitrate statt Qualität
    Transfer transfer = Transfer::SDR709;
    int maxCll = 0, maxFall = 0;         // PQ: Inhaltshelligkeit (nits)
    double masterMaxNits = 1000, masterMinNits = 0.0001;
    bool audio = true;
    int audioRate = 48000, audioChannels = 2, audioKbps = 192;
    std::string comment;
};

/// Liefert die verfügbaren Encoder (durch kurzen Probelauf geprüft).
struct EncoderInfo {
    std::string name;
    bool works = false;
    std::string error;
};
std::vector<EncoderInfo> probeEncoders();

class Encoder {
public:
    Encoder();
    ~Encoder();
    Encoder(const Encoder&) = delete;
    Encoder& operator=(const Encoder&) = delete;

    bool open(const EncodeSettings& s);
    /// RGB(A) 16 Bit je Kanal, interleaved, little endian; stride in Bytes; linear Zeilen von oben.
    bool pushVideoRgb16(const uint16_t* data, size_t strideBytes, bool rgba);
    /// RGB(A) 8 Bit je Kanal.
    bool pushVideoRgb8(const uint8_t* data, size_t strideBytes, bool rgba);
    /// Planar YUV 4:2:0, 8 Bit (Stride in Bytes).
    bool pushVideoYuv420(const uint8_t* y, int strideY, const uint8_t* u, const uint8_t* v, int strideC);
    /// Ton, interleaved float (−1..1), Kanalzahl wie in den Einstellungen.
    bool pushAudio(const float* interleaved, size_t frames);
    bool finish();
    const std::string& error() const { return error_; }
    const std::string& videoCodecUsed() const { return codecUsed_; }
    int64_t framesWritten() const { return vcount_; }

private:
    bool openVideo(const std::string& codecName, std::string& err);
    bool sendVideo(AVFrame* f);
    bool flushAudio(bool final);
    bool writePacket(AVPacket* p, AVCodecContext* cc, AVStream* st);
    EncodeSettings s_;
    AVFormatContext* fmt_ = nullptr;
    AVCodecContext* vc_ = nullptr;
    AVCodecContext* ac_ = nullptr;
    AVStream* vs_ = nullptr;
    AVStream* as_ = nullptr;
    AVFrame* vframe_ = nullptr;
    AVFrame* aframe_ = nullptr;
    AVPacket* pkt_ = nullptr;
    SwsContext* sws_ = nullptr;
    SwrContext* swr_ = nullptr;
    std::vector<float> afifo_;
    int64_t vcount_ = 0, acount_ = 0;
    bool headerWritten_ = false;
    std::string error_, codecUsed_;
};

} // namespace va::media
