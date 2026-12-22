#include "probe.h"
#include <algorithm>
#include <cctype>
#include <cmath>
#include <mutex>

extern "C" {
#include <libavcodec/avcodec.h>
#include <libavformat/avformat.h>
#include <libavutil/display.h>
#include <libavutil/pixdesc.h>
}

namespace va::media {

static std::string lower(std::string s)
{
    for (auto& c : s) c = char(std::tolower(uint8_t(c)));
    return s;
}

void initFFmpeg()
{
    static std::once_flag once;
    std::call_once(once, [] { av_log_set_level(AV_LOG_ERROR); });
}

std::string ffmpegVersion()
{
    return std::string("libavformat ") + std::to_string(avformat_version() >> 16) + "." + std::to_string((avformat_version() >> 8) & 0xff);
}

static std::string nameOr(const char* n) { return n ? std::string(n) : std::string(); }

ProbeResult probe(const std::string& path)
{
    initFFmpeg();
    ProbeResult r;
    r.path = path;
    AVFormatContext* ctx = nullptr;
    if (avformat_open_input(&ctx, path.c_str(), nullptr, nullptr) < 0) {
        r.error = "Datei konnte nicht geöffnet werden";
        return r;
    }
    if (avformat_find_stream_info(ctx, nullptr) < 0) {
        avformat_close_input(&ctx);
        r.error = "Keine Stream-Informationen – ist es ein Video?";
        return r;
    }
    r.duration = ctx->duration > 0 ? ctx->duration / double(AV_TIME_BASE) : 0;
    const AVDictionaryEntry* e = nullptr;
    while ((e = av_dict_iterate(ctx->metadata, e))) r.tags[lower(e->key)] = e->value;
    for (unsigned i = 0; i < ctx->nb_streams; ++i) {
        AVStream* st = ctx->streams[i];
        AVCodecParameters* p = st->codecpar;
        while ((e = av_dict_iterate(st->metadata, e))) r.tags[lower(e->key)] = e->value;
        double dur = st->duration > 0 ? st->duration * av_q2d(st->time_base) : r.duration;
        if (p->codec_type == AVMEDIA_TYPE_VIDEO) {
            VideoStream v;
            v.index = int(i);
            v.width = p->width;
            v.height = p->height;
            AVRational fr = av_guess_frame_rate(ctx, st, nullptr);
            v.fps = fr.num > 0 && fr.den > 0 ? av_q2d(fr) : 0;
            v.duration = dur;
            v.frames = st->nb_frames;
            v.codec = nameOr(avcodec_get_name(p->codec_id));
            const AVPixFmtDescriptor* d = av_pix_fmt_desc_get(AVPixelFormat(p->format));
            v.pixFmt = d ? d->name : "";
            v.bitDepth = d ? d->comp[0].depth : 8;
            v.colorPrimaries = nameOr(av_color_primaries_name(p->color_primaries));
            v.colorTrc = nameOr(av_color_transfer_name(p->color_trc));
            v.colorSpace = nameOr(av_color_space_name(p->color_space));
            v.colorRange = nameOr(av_color_range_name(p->color_range));
            v.isThumbnail = (st->disposition & AV_DISPOSITION_ATTACHED_PIC) || p->codec_id == AV_CODEC_ID_MJPEG || p->codec_id == AV_CODEC_ID_PNG;
            for (int k = 0; k < st->codecpar->nb_coded_side_data; ++k) {
                const AVPacketSideData& sd = st->codecpar->coded_side_data[k];
                if (sd.type == AV_PKT_DATA_DISPLAYMATRIX && sd.size >= 9 * 4) {
                    double rot = av_display_rotation_get(reinterpret_cast<const int32_t*>(sd.data));
                    if (std::isfinite(rot)) v.rotation = int(std::lround(-rot)) % 360;
                    if (v.rotation < 0) v.rotation += 360;
                }
            }
            if (!v.isThumbnail) r.video.push_back(v);
        } else if (p->codec_type == AVMEDIA_TYPE_AUDIO) {
            AudioStream a;
            a.index = int(i);
            a.codec = nameOr(avcodec_get_name(p->codec_id));
            a.sampleRate = p->sample_rate;
            a.channels = p->ch_layout.nb_channels;
            a.duration = dur;
            r.audio.push_back(a);
        } else if (p->codec_type == AVMEDIA_TYPE_DATA) {
            DataStream ds;
            ds.index = int(i);
            char tag[8] = { 0 };
            uint32_t t = p->codec_tag;
            for (int k = 0; k < 4; ++k) tag[k] = char((t >> (8 * k)) & 0xff);
            ds.codecTag = tag;
            if (const AVDictionaryEntry* h = av_dict_get(st->metadata, "handler_name", nullptr, 0)) ds.handler = h->value;
            r.data.push_back(ds);
        }
    }
    avformat_close_input(&ctx);

    // Art der Datei
    std::string ext = lower(path.size() > 5 ? path.substr(path.size() - 5) : path);
    bool osv = ext.size() >= 4 && ext.substr(ext.size() - 4) == ".osv";
    bool insv = ext.size() >= 5 && ext.substr(ext.size() - 5) == ".insv";
    std::string enc = lower(r.tags.count("encoder") ? r.tags["encoder"] : "") + " " + lower(r.tags.count("comment") ? r.tags["comment"] : "") + " " + lower(r.tags.count("model") ? r.tags["model"] : "") + " " + lower(r.tags.count("make") ? r.tags["make"] : "");
    if (enc.find("dji") != std::string::npos || osv) r.sourceHint = "DJI";
    else if (enc.find("insta") != std::string::npos || insv) r.sourceHint = "Insta360";
    else if (enc.find("apple") != std::string::npos || enc.find("iphone") != std::string::npos) r.sourceHint = "iPhone";
    // zwei gleich große quadratische Spuren → zwei Fischaugen
    std::vector<int> sq;
    for (size_t i = 0; i < r.video.size(); ++i)
        if (r.video[i].width == r.video[i].height && r.video[i].width >= 512) sq.push_back(int(i));
    if (sq.size() >= 2 && r.video[sq[0]].width == r.video[sq[1]].width) {
        r.kind = FileKind::DualFisheye;
        r.lensTrack[0] = sq[0];
        r.lensTrack[1] = sq[1];
    } else if (!r.video.empty()) {
        const auto& v = r.video[0];
        if (v.width == 2 * v.height && (osv || insv || (r.sourceHint != "iPhone" && v.width >= 3000 && (enc.find("360") != std::string::npos || r.tags.count("spherical"))))) {
            // nebeneinander liegende Fischaugen (Vorschau-Dateien) vs. Rundumbild: Dateiendung entscheidet
            if (osv || insv) {
                r.kind = FileKind::DualFisheye;
                r.sideBySide = true;
                r.lensTrack[0] = 0;
                r.lensTrack[1] = 0;
            } else {
                r.kind = FileKind::Equirect;
            }
        } else if (v.width == 2 * v.height && v.width >= 3000) {
            r.kind = FileKind::Equirect;
        } else {
            r.kind = FileKind::Flat;
        }
    }
    return r;
}

} // namespace va::media
