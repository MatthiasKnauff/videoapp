#include <cmath>
#include "decoder.h"
#include "probe.h"
#include <algorithm>
#include <cstring>

extern "C" {
#include <libavcodec/avcodec.h>
#include <libavformat/avformat.h>
#include <libavutil/hwcontext.h>
#include <libavutil/imgutils.h>
#include <libavutil/opt.h>
#include <libavutil/pixdesc.h>
#include <libswresample/swresample.h>
#include <libswscale/swscale.h>
}

namespace va::media {

static std::string nameOr(const char* n) { return n ? std::string(n) : std::string(); }

// ------------------------------------------------------------ VideoDecoder

static AVPixelFormat g_hwFormat = AV_PIX_FMT_NONE;

static AVPixelFormat getHwFormat(AVCodecContext*, const AVPixelFormat* fmts)
{
    for (const AVPixelFormat* p = fmts; *p != AV_PIX_FMT_NONE; ++p)
        if (*p == g_hwFormat) return *p;
    return AV_PIX_FMT_NONE;
}

VideoDecoder::VideoDecoder() { initFFmpeg(); }
VideoDecoder::~VideoDecoder() { close(); }

void VideoDecoder::close()
{
    if (sws_) sws_freeContext(sws_);
    sws_ = nullptr;
    if (frame_) av_frame_free(&frame_);
    if (swFrame_) av_frame_free(&swFrame_);
    if (pkt_) av_packet_free(&pkt_);
    if (codec_) avcodec_free_context(&codec_);
    if (fmt_) avformat_close_input(&fmt_);
    if (hwDevice_) av_buffer_unref(&hwDevice_);
    stream_ = -1;
    eof_ = false;
    counter_ = 0;
}

bool VideoDecoder::open(const std::string& path, int streamIndex, bool hwaccel)
{
    close();
    error_.clear();
    if (avformat_open_input(&fmt_, path.c_str(), nullptr, nullptr) < 0) {
        error_ = "Datei konnte nicht geöffnet werden";
        return false;
    }
    if (avformat_find_stream_info(fmt_, nullptr) < 0) {
        error_ = "Keine Stream-Informationen";
        close();
        return false;
    }
    if (streamIndex < 0 || streamIndex >= int(fmt_->nb_streams) || fmt_->streams[streamIndex]->codecpar->codec_type != AVMEDIA_TYPE_VIDEO) {
        error_ = "Videospur nicht gefunden";
        close();
        return false;
    }
    stream_ = streamIndex;
    AVStream* st = fmt_->streams[stream_];
    const AVCodec* dec = avcodec_find_decoder(st->codecpar->codec_id);
    if (!dec) {
        error_ = "Kein Decoder für " + nameOr(avcodec_get_name(st->codecpar->codec_id));
        close();
        return false;
    }
    codec_ = avcodec_alloc_context3(dec);
    avcodec_parameters_to_context(codec_, st->codecpar);
    codec_->thread_count = 0;
    codec_->thread_type = FF_THREAD_FRAME | FF_THREAD_SLICE;
    if (hwaccel) {
        const AVHWDeviceType types[] = {
#ifdef _WIN32
            AV_HWDEVICE_TYPE_CUDA, AV_HWDEVICE_TYPE_D3D11VA, AV_HWDEVICE_TYPE_DXVA2,
#else
            AV_HWDEVICE_TYPE_CUDA, AV_HWDEVICE_TYPE_VAAPI,
#endif
        };
        for (AVHWDeviceType t : types) {
            for (int i = 0;; ++i) {
                const AVCodecHWConfig* cfg = avcodec_get_hw_config(dec, i);
                if (!cfg) break;
                if ((cfg->methods & AV_CODEC_HW_CONFIG_METHOD_HW_DEVICE_CTX) && cfg->device_type == t) {
                    if (av_hwdevice_ctx_create(&hwDevice_, t, nullptr, nullptr, 0) == 0) {
                        g_hwFormat = cfg->pix_fmt;
                        codec_->hw_device_ctx = av_buffer_ref(hwDevice_);
                        codec_->get_format = getHwFormat;
                    }
                    break;
                }
            }
            if (hwDevice_) break;
        }
    }
    if (avcodec_open2(codec_, dec, nullptr) < 0) {
        error_ = "Decoder konnte nicht gestartet werden";
        close();
        return false;
    }
    width_ = st->codecpar->width;
    height_ = st->codecpar->height;
    AVRational fr = av_guess_frame_rate(fmt_, st, nullptr);
    fps_ = fr.num > 0 && fr.den > 0 ? av_q2d(fr) : 30;
    duration_ = st->duration > 0 ? st->duration * av_q2d(st->time_base) : (fmt_->duration > 0 ? fmt_->duration / double(AV_TIME_BASE) : 0);
    frame_ = av_frame_alloc();
    swFrame_ = av_frame_alloc();
    pkt_ = av_packet_alloc();
    return true;
}

bool VideoDecoder::seek(double sec)
{
    if (!fmt_) return false;
    AVStream* st = fmt_->streams[stream_];
    int64_t ts = int64_t(std::llround(std::max(0.0, sec) / av_q2d(st->time_base)));
    if (av_seek_frame(fmt_, stream_, ts, AVSEEK_FLAG_BACKWARD) < 0) return false;
    avcodec_flush_buffers(codec_);
    seekTarget_ = std::max(0.0, sec);
    eof_ = false;
    counter_ = int64_t(std::llround(seekTarget_ * fps_));
    return true;
}

bool VideoDecoder::convert(AVFrame* src, Frame& out)
{
    AVFrame* f = src;
    if (hwDevice_ && src->format == g_hwFormat) {
        av_frame_unref(swFrame_);
        if (av_hwframe_transfer_data(swFrame_, src, 0) < 0) {
            error_ = "Hardware-Bild konnte nicht übertragen werden";
            return false;
        }
        swFrame_->pts = src->pts;
        f = swFrame_;
    }
    AVPixelFormat fmt = AVPixelFormat(f->format);
    const AVPixFmtDescriptor* d = av_pix_fmt_desc_get(fmt);
    int depth = d ? d->comp[0].depth : 8;
    AVPixelFormat target = depth > 8 ? AV_PIX_FMT_YUV420P10LE : AV_PIX_FMT_YUV420P;
    out.width = f->width;
    out.height = f->height;
    out.bitDepth = depth > 8 ? 10 : 8;
    out.fullRange = f->color_range == AVCOL_RANGE_JPEG || fmt == AV_PIX_FMT_YUVJ420P;
    out.colorSpace = nameOr(av_color_space_name(f->colorspace));
    out.colorTrc = nameOr(av_color_transfer_name(f->color_trc));
    out.colorPrimaries = nameOr(av_color_primaries_name(f->color_primaries));
    size_t bps = out.bytesPerSample();
    out.y.resize(size_t(out.width) * out.height * bps);
    out.u.resize(size_t(out.chromaW()) * out.chromaH() * bps);
    out.v.resize(out.u.size());
    bool direct = (fmt == target) || (fmt == AV_PIX_FMT_YUVJ420P && target == AV_PIX_FMT_YUV420P) || (fmt == AV_PIX_FMT_YUV420P10LE && depth == 10);
    if (direct) {
        for (int p = 0; p < 3; ++p) {
            uint8_t* dst = p == 0 ? out.y.data() : (p == 1 ? out.u.data() : out.v.data());
            int rows = p == 0 ? out.height : out.chromaH();
            size_t rowBytes = p == 0 ? out.strideY() : out.strideC();
            for (int r = 0; r < rows; ++r) std::memcpy(dst + r * rowBytes, f->data[p] + r * f->linesize[p], rowBytes);
        }
    } else {
        sws_ = sws_getCachedContext(sws_, f->width, f->height, fmt, out.width, out.height, target, SWS_BILINEAR, nullptr, nullptr, nullptr);
        if (!sws_) {
            error_ = std::string("Pixelformat nicht umwandelbar: ") + (d ? d->name : "?");
            return false;
        }
        uint8_t* dst[4] = { out.y.data(), out.u.data(), out.v.data(), nullptr };
        int ls[4] = { int(out.strideY()), int(out.strideC()), int(out.strideC()), 0 };
        sws_scale(sws_, f->data, f->linesize, 0, f->height, dst, ls);
    }
    AVStream* st = fmt_->streams[stream_];
    int64_t pts = f->best_effort_timestamp != AV_NOPTS_VALUE ? f->best_effort_timestamp : f->pts;
    out.pts = pts != AV_NOPTS_VALUE ? pts * av_q2d(st->time_base) : 0;
    return true;
}

bool VideoDecoder::decodeOne(Frame& out)
{
    for (;;) {
        int r = avcodec_receive_frame(codec_, frame_);
        if (r == 0) {
            bool ok = convert(frame_, out);
            av_frame_unref(frame_);
            return ok;
        }
        if (r == AVERROR_EOF) return false;
        if (r != AVERROR(EAGAIN)) {
            error_ = "Decodierfehler";
            return false;
        }
        if (eof_) return false;
        // nächstes Paket der Spur
        for (;;) {
            int rr = av_read_frame(fmt_, pkt_);
            if (rr < 0) {
                eof_ = true;
                avcodec_send_packet(codec_, nullptr);
                break;
            }
            if (pkt_->stream_index == stream_) {
                int s = avcodec_send_packet(codec_, pkt_);
                av_packet_unref(pkt_);
                if (s < 0 && s != AVERROR(EAGAIN)) {
                    error_ = "Paket konnte nicht decodiert werden";
                    return false;
                }
                break;
            }
            av_packet_unref(pkt_);
        }
    }
}

bool VideoDecoder::next(Frame& out)
{
    if (!fmt_) return false;
    for (;;) {
        if (!decodeOne(out)) return false;
        if (seekTarget_ >= 0 && out.pts + 0.5 / std::max(1.0, fps_) < seekTarget_) continue; // bis zum Ziel vorspulen
        seekTarget_ = -1;
        out.index = counter_++;
        return true;
    }
}

// ------------------------------------------------------------ DataReader

DataReader::DataReader() { initFFmpeg(); }
DataReader::~DataReader()
{
    if (pkt_) av_packet_free(&pkt_);
    if (fmt_) avformat_close_input(&fmt_);
}

bool DataReader::open(const std::string& path, int streamIndex)
{
    if (avformat_open_input(&fmt_, path.c_str(), nullptr, nullptr) < 0) return false;
    if (avformat_find_stream_info(fmt_, nullptr) < 0) return false;
    if (streamIndex < 0 || streamIndex >= int(fmt_->nb_streams)) return false;
    stream_ = streamIndex;
    pkt_ = av_packet_alloc();
    return true;
}

bool DataReader::next(std::vector<uint8_t>& data, double& pts)
{
    if (!fmt_) return false;
    for (;;) {
        if (av_read_frame(fmt_, pkt_) < 0) return false;
        if (pkt_->stream_index == stream_) {
            data.assign(pkt_->data, pkt_->data + pkt_->size);
            AVStream* st = fmt_->streams[stream_];
            pts = pkt_->pts != AV_NOPTS_VALUE ? pkt_->pts * av_q2d(st->time_base) : (pkt_->dts != AV_NOPTS_VALUE ? pkt_->dts * av_q2d(st->time_base) : 0);
            av_packet_unref(pkt_);
            return true;
        }
        av_packet_unref(pkt_);
    }
}

std::vector<std::pair<double, std::vector<uint8_t>>> DataReader::readAll(const std::string& path, int streamIndex, size_t maxPackets)
{
    std::vector<std::pair<double, std::vector<uint8_t>>> out;
    DataReader r;
    if (!r.open(path, streamIndex)) return out;
    std::vector<uint8_t> d;
    double pts;
    while (r.next(d, pts)) {
        out.emplace_back(pts, std::move(d));
        d = {};
        if (maxPackets && out.size() >= maxPackets) break;
    }
    return out;
}

// ------------------------------------------------------------ Audio

bool decodeAudio(const std::string& path, int streamIndex, int sampleRate, int channels, AudioBuffer& out, double startSec, double lengthSec, std::string* error)
{
    initFFmpeg();
    auto fail = [&](const char* m) {
        if (error) *error = m;
        return false;
    };
    AVFormatContext* fmt = nullptr;
    if (avformat_open_input(&fmt, path.c_str(), nullptr, nullptr) < 0) return fail("Datei konnte nicht geöffnet werden");
    if (avformat_find_stream_info(fmt, nullptr) < 0) {
        avformat_close_input(&fmt);
        return fail("Keine Stream-Informationen");
    }
    if (streamIndex < 0) streamIndex = av_find_best_stream(fmt, AVMEDIA_TYPE_AUDIO, -1, -1, nullptr, 0);
    if (streamIndex < 0 || streamIndex >= int(fmt->nb_streams) || fmt->streams[streamIndex]->codecpar->codec_type != AVMEDIA_TYPE_AUDIO) {
        avformat_close_input(&fmt);
        return fail("Keine Tonspur");
    }
    AVStream* st = fmt->streams[streamIndex];
    const AVCodec* dec = avcodec_find_decoder(st->codecpar->codec_id);
    AVCodecContext* cc = avcodec_alloc_context3(dec);
    avcodec_parameters_to_context(cc, st->codecpar);
    if (!dec || avcodec_open2(cc, dec, nullptr) < 0) {
        avcodec_free_context(&cc);
        avformat_close_input(&fmt);
        return fail("Audio-Decoder konnte nicht gestartet werden");
    }
    AVChannelLayout outLayout;
    av_channel_layout_default(&outLayout, channels);
    SwrContext* swr = nullptr;
    if (swr_alloc_set_opts2(&swr, &outLayout, AV_SAMPLE_FMT_FLT, sampleRate, &cc->ch_layout, cc->sample_fmt, cc->sample_rate, 0, nullptr) < 0 || swr_init(swr) < 0) {
        avcodec_free_context(&cc);
        avformat_close_input(&fmt);
        return fail("Audio-Umwandlung nicht möglich");
    }
    if (startSec > 0) {
        int64_t ts = int64_t(std::llround(startSec / av_q2d(st->time_base)));
        av_seek_frame(fmt, streamIndex, ts, AVSEEK_FLAG_BACKWARD);
        avcodec_flush_buffers(cc);
    }
    out.sampleRate = sampleRate;
    out.channels = channels;
    out.samples.clear();
    AVPacket* pkt = av_packet_alloc();
    AVFrame* fr = av_frame_alloc();
    std::vector<float> tmp;
    size_t maxFrames = lengthSec > 0 ? size_t(lengthSec * sampleRate) : size_t(-1);
    bool done = false;
    bool first = true;
    auto handle = [&](AVFrame* f) {
        double pts = f->pts != AV_NOPTS_VALUE ? f->pts * av_q2d(st->time_base) : -1;
        int outCount = int(av_rescale_rnd(swr_get_delay(swr, cc->sample_rate) + f->nb_samples, sampleRate, cc->sample_rate, AV_ROUND_UP));
        tmp.resize(size_t(outCount) * channels);
        uint8_t* op[1] = { reinterpret_cast<uint8_t*>(tmp.data()) };
        int n = swr_convert(swr, op, outCount, const_cast<const uint8_t**>(f->extended_data), f->nb_samples);
        if (n <= 0) return;
        size_t skip = 0;
        if (first && startSec > 0 && pts >= 0 && pts < startSec) skip = std::min(size_t(n), size_t((startSec - pts) * sampleRate));
        first = false;
        size_t have = out.samples.size() / channels;
        size_t take = std::min(size_t(n) - skip, maxFrames > have ? maxFrames - have : 0);
        out.samples.insert(out.samples.end(), tmp.begin() + skip * channels, tmp.begin() + (skip + take) * channels);
        if (out.samples.size() / channels >= maxFrames) done = true;
    };
    while (!done && av_read_frame(fmt, pkt) >= 0) {
        if (pkt->stream_index == streamIndex && avcodec_send_packet(cc, pkt) >= 0) {
            while (avcodec_receive_frame(cc, fr) == 0) {
                handle(fr);
                av_frame_unref(fr);
                if (done) break;
            }
        }
        av_packet_unref(pkt);
    }
    if (!done) {
        avcodec_send_packet(cc, nullptr);
        while (avcodec_receive_frame(cc, fr) == 0) {
            handle(fr);
            av_frame_unref(fr);
        }
    }
    av_frame_free(&fr);
    av_packet_free(&pkt);
    swr_free(&swr);
    avcodec_free_context(&cc);
    avformat_close_input(&fmt);
    return true;
}

bool frameToRgb(const Frame& f, int maxW, int maxH, std::vector<uint8_t>& rgb, int& outW, int& outH, int cropX, int cropY, int cropW, int cropH)
{
    if (f.empty()) return false;
    if (cropW <= 0 || cropH <= 0) {
        cropX = 0;
        cropY = 0;
        cropW = f.width;
        cropH = f.height;
    }
    cropX = std::clamp(cropX, 0, f.width - 2) / 2 * 2;
    cropY = std::clamp(cropY, 0, f.height - 2) / 2 * 2;
    cropW = std::clamp(cropW, 2, f.width - cropX);
    cropH = std::clamp(cropH, 2, f.height - cropY);
    double sc = std::min(1.0, std::min(double(maxW) / cropW, double(maxH) / cropH));
    outW = std::max(2, int(cropW * sc) / 2 * 2);
    outH = std::max(2, int(cropH * sc) / 2 * 2);
    AVPixelFormat src = f.bitDepth > 8 ? AV_PIX_FMT_YUV420P10LE : AV_PIX_FMT_YUV420P;
    SwsContext* sws = sws_getContext(cropW, cropH, src, outW, outH, AV_PIX_FMT_RGB24, SWS_AREA, nullptr, nullptr, nullptr);
    if (!sws) return false;
    int bps = int(f.bytesPerSample());
    const uint8_t* planes[4] = { f.y.data() + size_t(cropY) * f.strideY() + size_t(cropX) * bps,
                                 f.u.data() + size_t(cropY / 2) * f.strideC() + size_t(cropX / 2) * bps,
                                 f.v.data() + size_t(cropY / 2) * f.strideC() + size_t(cropX / 2) * bps, nullptr };
    int ls[4] = { int(f.strideY()), int(f.strideC()), int(f.strideC()), 0 };
    rgb.assign(size_t(outW) * outH * 3, 0);
    uint8_t* dst[4] = { rgb.data(), nullptr, nullptr, nullptr };
    int dls[4] = { outW * 3, 0, 0, 0 };
    sws_scale(sws, planes, ls, 0, cropH, dst, dls);
    sws_freeContext(sws);
    return true;
}

} // namespace va::media
