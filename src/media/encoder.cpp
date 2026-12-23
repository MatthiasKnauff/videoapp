#include <cmath>
#include "encoder.h"
#include "probe.h"
#include <algorithm>
#include <cstring>

extern "C" {
#include <libavcodec/avcodec.h>
#include <libavformat/avformat.h>
#include <libavutil/channel_layout.h>
#include <libavutil/imgutils.h>
#include <libavutil/mastering_display_metadata.h>
#include <libavutil/opt.h>
#include <libavutil/pixdesc.h>
#include <libswresample/swresample.h>
#include <libswscale/swscale.h>
}

namespace va::media {

static bool supportsPixFmt(const AVCodec* c, AVPixelFormat f)
{
#if LIBAVCODEC_VERSION_INT >= AV_VERSION_INT(61, 13, 100)
    const void* cfg = nullptr;
    int n = 0;
    if (avcodec_get_supported_config(nullptr, c, AV_CODEC_CONFIG_PIX_FORMAT, 0, &cfg, &n) >= 0 && cfg) {
        const AVPixelFormat* p = static_cast<const AVPixelFormat*>(cfg);
        for (int i = 0; i < n; ++i)
            if (p[i] == f) return true;
        return false;
    }
#endif
    if (!c->pix_fmts) return true;
    for (const AVPixelFormat* p = c->pix_fmts; *p != AV_PIX_FMT_NONE; ++p)
        if (*p == f) return true;
    return false;
}

std::vector<EncoderInfo> probeEncoders()
{
    initFFmpeg();
    std::vector<EncoderInfo> out;
    for (const char* name : { "hevc_nvenc", "h264_nvenc", "libx265", "libx264", "hevc_amf", "h264_amf", "hevc_qsv", "h264_qsv" }) {
        EncoderInfo info;
        info.name = name;
        const AVCodec* c = avcodec_find_encoder_by_name(name);
        if (!c) {
            info.error = "nicht enthalten";
            out.push_back(info);
            continue;
        }
        AVCodecContext* cc = avcodec_alloc_context3(c);
        AVDictionary* popts = nullptr;
        if (std::string(name).find("x26") != std::string::npos) av_dict_set(&popts, std::string(name) == "libx265" ? "x265-params" : "x264-params", "log-level=none", 0);
        cc->width = 256;
        cc->height = 144;
        cc->time_base = { 1, 30 };
        cc->framerate = { 30, 1 };
        cc->pix_fmt = supportsPixFmt(c, AV_PIX_FMT_YUV420P) ? AV_PIX_FMT_YUV420P : (supportsPixFmt(c, AV_PIX_FMT_NV12) ? AV_PIX_FMT_NV12 : AV_PIX_FMT_P010);
        int r = avcodec_open2(cc, c, &popts);
        av_dict_free(&popts);
        if (r == 0) {
            // echtes Bild encodieren, damit Treiberfehler sichtbar werden
            AVFrame* f = av_frame_alloc();
            f->format = cc->pix_fmt;
            f->width = cc->width;
            f->height = cc->height;
            av_frame_get_buffer(f, 0);
            av_frame_make_writable(f);
            f->pts = 0;
            r = avcodec_send_frame(cc, f);
            av_frame_free(&f);
        }
        info.works = r == 0;
        if (!info.works) {
            char buf[128];
            av_strerror(r, buf, sizeof buf);
            info.error = buf;
        }
        avcodec_free_context(&cc);
        out.push_back(info);
    }
    return out;
}

Encoder::Encoder() { initFFmpeg(); }
Encoder::~Encoder()
{
    if (fmt_ && !headerWritten_) {
        // nie geöffnet geschrieben: nur aufräumen
    }
    if (sws_) sws_freeContext(sws_);
    if (swr_) swr_free(&swr_);
    if (vframe_) av_frame_free(&vframe_);
    if (aframe_) av_frame_free(&aframe_);
    if (pkt_) av_packet_free(&pkt_);
    if (vc_) avcodec_free_context(&vc_);
    if (ac_) avcodec_free_context(&ac_);
    if (fmt_) {
        if (fmt_->pb) avio_closep(&fmt_->pb);
        avformat_free_context(fmt_);
    }
}

bool Encoder::openVideo(const std::string& name, std::string& err)
{
    const AVCodec* c = avcodec_find_encoder_by_name(name.c_str());
    if (!c) {
        err = "Encoder " + name + " nicht enthalten";
        return false;
    }
    AVCodecContext* cc = avcodec_alloc_context3(c);
    cc->width = s_.width;
    cc->height = s_.height;
    cc->time_base = { s_.fpsDen, s_.fpsNum };
    cc->framerate = { s_.fpsNum, s_.fpsDen };
    cc->gop_size = int(std::lround(2.0 * s_.fpsNum / s_.fpsDen));
    cc->max_b_frames = 2;
    bool nvenc = name.find("nvenc") != std::string::npos;
    bool amf = name.find("amf") != std::string::npos;
    bool qsv = name.find("qsv") != std::string::npos;
    bool hw = nvenc || amf || qsv;
    if (s_.tenBit) {
        cc->pix_fmt = supportsPixFmt(c, AV_PIX_FMT_YUV420P10LE) ? AV_PIX_FMT_YUV420P10LE : (supportsPixFmt(c, AV_PIX_FMT_P010) ? AV_PIX_FMT_P010 : AV_PIX_FMT_NONE);
        if (cc->pix_fmt == AV_PIX_FMT_NONE) {
            avcodec_free_context(&cc);
            err = name + " kann kein 10-Bit-Video";
            return false;
        }
    } else {
        cc->pix_fmt = supportsPixFmt(c, AV_PIX_FMT_YUV420P) ? AV_PIX_FMT_YUV420P : AV_PIX_FMT_NV12;
    }
    switch (s_.transfer) {
    case Transfer::HLG:
        cc->color_primaries = AVCOL_PRI_BT2020;
        cc->color_trc = AVCOL_TRC_ARIB_STD_B67;
        cc->colorspace = AVCOL_SPC_BT2020_NCL;
        break;
    case Transfer::PQ:
        cc->color_primaries = AVCOL_PRI_BT2020;
        cc->color_trc = AVCOL_TRC_SMPTE2084;
        cc->colorspace = AVCOL_SPC_BT2020_NCL;
        break;
    default:
        cc->color_primaries = AVCOL_PRI_BT709;
        cc->color_trc = AVCOL_TRC_BT709;
        cc->colorspace = AVCOL_SPC_BT709;
    }
    cc->color_range = AVCOL_RANGE_MPEG;
    if (fmt_->oformat->flags & AVFMT_GLOBALHEADER) cc->flags |= AV_CODEC_FLAG_GLOBAL_HEADER;
    AVDictionary* opts = nullptr;
    if (nvenc) {
        av_dict_set(&opts, "preset", "p5", 0);
        av_dict_set(&opts, "tune", "hq", 0);
        if (s_.bitrateMbps > 0) {
            av_dict_set(&opts, "rc", "vbr", 0);
            cc->bit_rate = int64_t(s_.bitrateMbps) * 1000000;
            cc->rc_max_rate = cc->bit_rate * 3 / 2;
        } else {
            av_dict_set(&opts, "rc", "vbr", 0);
            av_dict_set_int(&opts, "cq", s_.quality, 0);
            cc->bit_rate = 0;
        }
        av_dict_set(&opts, "spatial_aq", "1", 0);
        av_dict_set(&opts, "temporal_aq", "1", 0);
        if (s_.tenBit && name == "hevc_nvenc") av_dict_set(&opts, "profile", "main10", 0);
    } else if (!hw) {
        av_dict_set(&opts, "preset", "medium", 0);
        if (s_.bitrateMbps > 0) cc->bit_rate = int64_t(s_.bitrateMbps) * 1000000;
        else av_dict_set_int(&opts, "crf", s_.quality, 0);
        if (name == "libx264") av_dict_set(&opts, "x264-params", "log-level=none", 0);
        if (name == "libx265") {
            std::string params = "repeat-headers=1:log-level=none";
            if (s_.transfer == Transfer::PQ) {
                char md[256];
                std::snprintf(md, sizeof md, ":hdr-opt=1:master-display=G(13250,34500)B(7500,3000)R(34000,16000)WP(15635,16450)L(%lld,%lld):max-cll=%d,%d",
                    (long long)std::llround(s_.masterMaxNits * 10000), (long long)std::llround(s_.masterMinNits * 10000), s_.maxCll, s_.maxFall);
                params += md;
            }
            av_dict_set(&opts, "x265-params", params.c_str(), 0);
        }
    } else {
        if (s_.bitrateMbps > 0) cc->bit_rate = int64_t(s_.bitrateMbps) * 1000000;
        else av_dict_set_int(&opts, "qp", s_.quality, 0);
    }
    cc->thread_count = 0;
    int r = avcodec_open2(cc, c, &opts);
    av_dict_free(&opts);
    if (r < 0) {
        char buf[128];
        av_strerror(r, buf, sizeof buf);
        err = name + ": " + buf;
        avcodec_free_context(&cc);
        return false;
    }
    vc_ = cc;
    codecUsed_ = name;
    return true;
}

bool Encoder::open(const EncodeSettings& s)
{
    s_ = s;
    error_.clear();
    if (avformat_alloc_output_context2(&fmt_, nullptr, "mp4", s.path.c_str()) < 0 || !fmt_) {
        error_ = "MP4-Container konnte nicht angelegt werden";
        return false;
    }
    std::vector<std::string> candidates;
    if (!s.videoCodec.empty()) candidates.push_back(s.videoCodec);
    else if (s.h264) candidates = { "h264_nvenc", "h264_amf", "h264_qsv", "libx264" };
    else candidates = { "hevc_nvenc", "hevc_amf", "hevc_qsv", "libx265" };
    std::string errs;
    for (const auto& c : candidates) {
        std::string e;
        if (openVideo(c, e)) break;
        errs += (errs.empty() ? "" : "; ") + e;
    }
    if (!vc_) {
        error_ = "Kein Video-Encoder: " + errs;
        return false;
    }
    vs_ = avformat_new_stream(fmt_, nullptr);
    vs_->time_base = vc_->time_base;
    avcodec_parameters_from_context(vs_->codecpar, vc_);
    if (vc_->codec_id == AV_CODEC_ID_HEVC) vs_->codecpar->codec_tag = MKTAG('h', 'v', 'c', '1');
    if (s.transfer == Transfer::PQ) {
        // Mastering-Display und Inhaltshelligkeit als Stream-Seitendaten (werden als mdcv/clli-Boxen geschrieben)
        AVPacketSideData* sd = av_packet_side_data_new(&vs_->codecpar->coded_side_data, &vs_->codecpar->nb_coded_side_data, AV_PKT_DATA_MASTERING_DISPLAY_METADATA, sizeof(AVMasteringDisplayMetadata), 0);
        if (sd) {
            auto* m = reinterpret_cast<AVMasteringDisplayMetadata*>(sd->data);
            std::memset(m, 0, sizeof *m);
            m->display_primaries[0][0] = av_make_q(34000, 50000); m->display_primaries[0][1] = av_make_q(16000, 50000);
            m->display_primaries[1][0] = av_make_q(13250, 50000); m->display_primaries[1][1] = av_make_q(34500, 50000);
            m->display_primaries[2][0] = av_make_q(7500, 50000);  m->display_primaries[2][1] = av_make_q(3000, 50000);
            m->white_point[0] = av_make_q(15635, 50000); m->white_point[1] = av_make_q(16450, 50000);
            m->max_luminance = av_d2q(s.masterMaxNits, 100000);
            m->min_luminance = av_d2q(s.masterMinNits, 100000);
            m->has_primaries = 1;
            m->has_luminance = 1;
        }
        if (s.maxCll > 0) {
            AVPacketSideData* sd2 = av_packet_side_data_new(&vs_->codecpar->coded_side_data, &vs_->codecpar->nb_coded_side_data, AV_PKT_DATA_CONTENT_LIGHT_LEVEL, sizeof(AVContentLightMetadata), 0);
            if (sd2) {
                auto* cl = reinterpret_cast<AVContentLightMetadata*>(sd2->data);
                cl->MaxCLL = unsigned(s.maxCll);
                cl->MaxFALL = unsigned(s.maxFall);
            }
        }
    }
    vframe_ = av_frame_alloc();
    vframe_->format = vc_->pix_fmt;
    vframe_->width = s.width;
    vframe_->height = s.height;
    av_frame_get_buffer(vframe_, 0);
    if (s.audio) {
        const AVCodec* ac = avcodec_find_encoder(AV_CODEC_ID_AAC);
        if (ac) {
            ac_ = avcodec_alloc_context3(ac);
            ac_->sample_rate = s.audioRate;
            av_channel_layout_default(&ac_->ch_layout, s.audioChannels);
            ac_->sample_fmt = AV_SAMPLE_FMT_FLTP;
            ac_->bit_rate = int64_t(s.audioKbps) * 1000;
            ac_->time_base = { 1, s.audioRate };
            if (fmt_->oformat->flags & AVFMT_GLOBALHEADER) ac_->flags |= AV_CODEC_FLAG_GLOBAL_HEADER;
            if (avcodec_open2(ac_, ac, nullptr) < 0) {
                avcodec_free_context(&ac_);
            } else {
                as_ = avformat_new_stream(fmt_, nullptr);
                as_->time_base = ac_->time_base;
                avcodec_parameters_from_context(as_->codecpar, ac_);
                aframe_ = av_frame_alloc();
                aframe_->format = AV_SAMPLE_FMT_FLTP;
                aframe_->nb_samples = ac_->frame_size > 0 ? ac_->frame_size : 1024;
                av_channel_layout_copy(&aframe_->ch_layout, &ac_->ch_layout);
                aframe_->sample_rate = s.audioRate;
                av_frame_get_buffer(aframe_, 0);
            }
        }
    }
    if (!s.comment.empty()) av_dict_set(&fmt_->metadata, "comment", s.comment.c_str(), 0);
    av_dict_set(&fmt_->metadata, "encoder", "Video-App", 0);
    if (!(fmt_->oformat->flags & AVFMT_NOFILE) && avio_open(&fmt_->pb, s.path.c_str(), AVIO_FLAG_WRITE) < 0) {
        error_ = "Ausgabedatei konnte nicht angelegt werden";
        return false;
    }
    AVDictionary* mopts = nullptr;
    av_dict_set(&mopts, "movflags", "+faststart+write_colr", 0);
    int r = avformat_write_header(fmt_, &mopts);
    av_dict_free(&mopts);
    if (r < 0) {
        error_ = "MP4-Kopf konnte nicht geschrieben werden";
        return false;
    }
    headerWritten_ = true;
    pkt_ = av_packet_alloc();
    return true;
}

bool Encoder::writePacket(AVPacket* p, AVCodecContext* cc, AVStream* st)
{
    av_packet_rescale_ts(p, cc->time_base, st->time_base);
    p->stream_index = st->index;
    int r = av_interleaved_write_frame(fmt_, p);
    if (r < 0) {
        error_ = "Schreibfehler beim Muxen";
        return false;
    }
    return true;
}

bool Encoder::sendVideo(AVFrame* f)
{
    int r = avcodec_send_frame(vc_, f);
    if (r < 0) {
        char buf[128];
        av_strerror(r, buf, sizeof buf);
        error_ = std::string("Video-Encoder: ") + buf;
        return false;
    }
    for (;;) {
        r = avcodec_receive_packet(vc_, pkt_);
        if (r == AVERROR(EAGAIN) || r == AVERROR_EOF) break;
        if (r < 0) {
            error_ = "Video-Encoder: Paketfehler";
            return false;
        }
        bool ok = writePacket(pkt_, vc_, vs_);
        av_packet_unref(pkt_);
        if (!ok) return false;
    }
    return true;
}

bool Encoder::pushVideoRgb16(const uint16_t* data, size_t strideBytes, bool rgba)
{
    if (!vc_) return false;
    AVPixelFormat src = rgba ? AV_PIX_FMT_RGBA64LE : AV_PIX_FMT_RGB48LE;
    sws_ = sws_getCachedContext(sws_, s_.width, s_.height, src, s_.width, s_.height, vc_->pix_fmt, SWS_BICUBIC | SWS_ACCURATE_RND, nullptr, nullptr, nullptr);
    if (!sws_) {
        error_ = "Farbwandlung nicht möglich";
        return false;
    }
    // Farbraum-Koeffizienten für die RGB→YUV-Wandlung passend zum Ziel
    const int* coeff = sws_getCoefficients(s_.transfer == Transfer::SDR709 ? SWS_CS_ITU709 : SWS_CS_BT2020);
    int* inv = nullptr; int* tbl = nullptr; int br, con, sat;
    int bri, cont, satu, sr, dr;
    if (sws_getColorspaceDetails(sws_, &inv, &sr, &tbl, &dr, &bri, &cont, &satu) >= 0) {
        br = bri; con = cont; sat = satu;
        sws_setColorspaceDetails(sws_, coeff, 1, coeff, 0, br, con, sat);
    }
    av_frame_make_writable(vframe_);
    const uint8_t* sd[1] = { reinterpret_cast<const uint8_t*>(data) };
    int sl[1] = { int(strideBytes) };
    sws_scale(sws_, sd, sl, 0, s_.height, vframe_->data, vframe_->linesize);
    vframe_->pts = vcount_++;
    vframe_->color_primaries = vc_->color_primaries;
    vframe_->color_trc = vc_->color_trc;
    vframe_->colorspace = vc_->colorspace;
    vframe_->color_range = vc_->color_range;
    return sendVideo(vframe_);
}

bool Encoder::pushVideoRgb8(const uint8_t* data, size_t strideBytes, bool rgba)
{
    if (!vc_) return false;
    AVPixelFormat src = rgba ? AV_PIX_FMT_RGBA : AV_PIX_FMT_RGB24;
    sws_ = sws_getCachedContext(sws_, s_.width, s_.height, src, s_.width, s_.height, vc_->pix_fmt, SWS_BICUBIC | SWS_ACCURATE_RND, nullptr, nullptr, nullptr);
    if (!sws_) {
        error_ = "Farbwandlung nicht möglich";
        return false;
    }
    const int* coeff = sws_getCoefficients(s_.transfer == Transfer::SDR709 ? SWS_CS_ITU709 : SWS_CS_BT2020);
    int* inv = nullptr; int* tbl = nullptr;
    int bri, cont, satu, sr, dr;
    if (sws_getColorspaceDetails(sws_, &inv, &sr, &tbl, &dr, &bri, &cont, &satu) >= 0) sws_setColorspaceDetails(sws_, coeff, 1, coeff, 0, bri, cont, satu);
    av_frame_make_writable(vframe_);
    const uint8_t* sd[1] = { data };
    int sl[1] = { int(strideBytes) };
    sws_scale(sws_, sd, sl, 0, s_.height, vframe_->data, vframe_->linesize);
    vframe_->pts = vcount_++;
    return sendVideo(vframe_);
}

bool Encoder::pushVideoYuv420(const uint8_t* y, int strideY, const uint8_t* u, const uint8_t* v, int strideC)
{
    if (!vc_) return false;
    sws_ = sws_getCachedContext(sws_, s_.width, s_.height, AV_PIX_FMT_YUV420P, s_.width, s_.height, vc_->pix_fmt, SWS_POINT, nullptr, nullptr, nullptr);
    if (!sws_) {
        error_ = "Pixelformat nicht umwandelbar";
        return false;
    }
    av_frame_make_writable(vframe_);
    const uint8_t* sd[3] = { y, u, v };
    int sl[3] = { strideY, strideC, strideC };
    sws_scale(sws_, sd, sl, 0, s_.height, vframe_->data, vframe_->linesize);
    vframe_->pts = vcount_++;
    return sendVideo(vframe_);
}

bool Encoder::flushAudio(bool final)
{
    if (!ac_) return true;
    int n = aframe_->nb_samples;
    size_t ch = size_t(s_.audioChannels);
    while (afifo_.size() >= size_t(n) * ch || (final && !afifo_.empty())) {
        size_t have = std::min(size_t(n), afifo_.size() / ch);
        av_frame_make_writable(aframe_);
        for (size_t c = 0; c < ch; ++c) {
            float* dst = reinterpret_cast<float*>(aframe_->data[c]);
            for (size_t i = 0; i < size_t(n); ++i) dst[i] = i < have ? afifo_[i * ch + c] : 0.0f;
        }
        afifo_.erase(afifo_.begin(), afifo_.begin() + long(have * ch));
        aframe_->pts = acount_;
        acount_ += n;
        int r = avcodec_send_frame(ac_, aframe_);
        if (r < 0) {
            error_ = "Audio-Encoder";
            return false;
        }
        for (;;) {
            r = avcodec_receive_packet(ac_, pkt_);
            if (r == AVERROR(EAGAIN) || r == AVERROR_EOF) break;
            if (r < 0) return false;
            bool ok = writePacket(pkt_, ac_, as_);
            av_packet_unref(pkt_);
            if (!ok) return false;
        }
    }
    return true;
}

bool Encoder::pushAudio(const float* interleaved, size_t frames)
{
    if (!ac_) return true;
    afifo_.insert(afifo_.end(), interleaved, interleaved + frames * size_t(s_.audioChannels));
    return flushAudio(false);
}

bool Encoder::finish()
{
    if (!fmt_ || !headerWritten_) return false;
    bool ok = sendVideo(nullptr);
    if (ac_) {
        flushAudio(true);
        avcodec_send_frame(ac_, nullptr);
        for (;;) {
            int r = avcodec_receive_packet(ac_, pkt_);
            if (r < 0) break;
            writePacket(pkt_, ac_, as_);
            av_packet_unref(pkt_);
        }
    }
    av_write_trailer(fmt_);
    if (fmt_->pb) avio_closep(&fmt_->pb);
    return ok && error_.empty();
}

} // namespace va::media
