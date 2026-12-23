#include <cmath>
#include "project.h"
#include <QFile>
#include <QFileInfo>
#include <QJsonArray>
#include <QJsonDocument>
#include <QUuid>
#include <algorithm>

namespace va {

QString newId() { return QUuid::createUuid().toString(QUuid::WithoutBraces).left(8); }

QString stabModeName(StabMode m)
{
    switch (m) {
    case StabMode::Off: return "aus";
    case StabMode::DirectionLock: return "richtung-fest";
    case StabMode::HorizonOnly: return "nur-horizont";
    default: return "horizont-folgt";
    }
}
StabMode stabModeFromName(const QString& s)
{
    if (s == "aus") return StabMode::Off;
    if (s == "richtung-fest") return StabMode::DirectionLock;
    if (s == "nur-horizont") return StabMode::HorizonOnly;
    return StabMode::HorizonFollow;
}

QString viewKindName(ViewKind k)
{
    switch (k) {
    case ViewKind::Fisheye: return "fisheye";
    case ViewKind::Stereographic: return "planet";
    case ViewKind::Equirect: return "rundum";
    case ViewKind::Panini: return "dewarp";
    case ViewKind::Cylindrical: return "zylinder";
    case ViewKind::Auto: return "auto";
    default: return "normal";
    }
}
ViewKind viewKindFromName(const QString& s)
{
    if (s == "fisheye") return ViewKind::Fisheye;
    if (s == "planet") return ViewKind::Stereographic;
    if (s == "rundum") return ViewKind::Equirect;
    if (s == "dewarp") return ViewKind::Panini;
    if (s == "zylinder") return ViewKind::Cylindrical;
    if (s == "auto") return ViewKind::Auto;
    return ViewKind::Flat;
}
ViewKind resolveViewKind(ViewKind k, double fovDeg)
{
    if (k != ViewKind::Auto) return k;
    if (fovDeg <= 100) return ViewKind::Flat;
    if (fovDeg <= 170) return ViewKind::Panini;
    return ViewKind::Stereographic;
}

static double ease(const QString& e, double f)
{
    if (e == "linear") return f;
    if (e == "halten") return f >= 1.0 ? 1.0 : 0.0;
    return f * f * (3 - 2 * f); // weich
}

static double lerpAngle(double a, double b, double f)
{
    double d = std::fmod(b - a + 540.0, 360.0) - 180.0;
    return a + d * f;
}

ViewState viewAt(const std::vector<Keyframe>& keys, double t)
{
    ViewState v;
    if (keys.empty()) return v;
    if (keys.size() == 1 || t <= keys.front().t) {
        const Keyframe& k = keys.front();
        return ViewState { k.yaw, k.pitch, k.roll, k.fov, k.kind };
    }
    if (t >= keys.back().t) {
        const Keyframe& k = keys.back();
        return ViewState { k.yaw, k.pitch, k.roll, k.fov, k.kind };
    }
    size_t i = 1;
    while (i < keys.size() && keys[i].t < t) ++i;
    const Keyframe& a = keys[i - 1];
    const Keyframe& b = keys[i];
    double span = b.t - a.t;
    double f = span > 1e-9 ? (t - a.t) / span : 1.0;
    f = ease(b.easing, std::clamp(f, 0.0, 1.0));
    v.yaw = lerpAngle(a.yaw, b.yaw, f);
    v.pitch = a.pitch + (b.pitch - a.pitch) * f;
    v.roll = lerpAngle(a.roll, b.roll, f);
    v.fov = a.fov + (b.fov - a.fov) * f;
    v.kind = f < 0.5 ? a.kind : b.kind;
    if (a.kind != b.kind) v.kind = b.kind;
    return v;
}

static QString inputName(color::Input i)
{
    switch (i) {
    case color::Input::HLG: return "hlg";
    case color::Input::PQ: return "pq";
    case color::Input::DLogMAvata: return "dlogm-avata";
    case color::Input::DLogMOsmo: return "dlogm-osmo";
    case color::Input::Linear2020: return "linear";
    default: return "sdr";
    }
}
static color::Input inputFromName(const QString& s)
{
    if (s == "hlg") return color::Input::HLG;
    if (s == "pq") return color::Input::PQ;
    if (s == "dlogm-avata") return color::Input::DLogMAvata;
    if (s == "dlogm-osmo") return color::Input::DLogMOsmo;
    if (s == "linear") return color::Input::Linear2020;
    return color::Input::SDR709;
}

static QJsonObject adjustJson(const Adjust& a)
{
    QJsonObject o;
    o["rot2"] = QJsonArray { a.rot2[0], a.rot2[1], a.rot2[2] };
    o["fscale"] = QJsonArray { a.fscale[0], a.fscale[1] };
    o["gain"] = QJsonArray { a.gain[0], a.gain[1] };
    o["flat"] = a.flat;
    o["heading"] = a.heading;
    o["levelPitch"] = a.levelPitch;
    o["levelRoll"] = a.levelRoll;
    o["blendDeg"] = a.blendDeg;
    o["blendWideDeg"] = a.blendWideDeg;
    o["seamGain"] = a.seamGain;
    o["seamCut"] = a.seamCut;
    o["seamFlow"] = a.seamFlow;
    o["stickConeDeg"] = a.stickConeDeg;
    o["rollingDir"] = a.rollingDir;
    o["rollingFlip2"] = a.rollingFlip2;
    o["stickDir"] = QJsonArray { a.stickDir[0], a.stickDir[1], a.stickDir[2] };
    return o;
}
static Adjust adjustFrom(const QJsonObject& o)
{
    Adjust a;
    auto arr = [&](const char* k, int n, double* out) {
        QJsonArray v = o[k].toArray();
        for (int i = 0; i < n && i < v.size(); ++i) out[i] = v[i].toDouble(out[i]);
    };
    arr("rot2", 3, a.rot2.data());
    arr("fscale", 2, a.fscale.data());
    arr("gain", 2, a.gain.data());
    a.flat = o["flat"].toBool(a.flat);
    a.heading = o["heading"].toDouble(a.heading);
    a.levelPitch = o["levelPitch"].toDouble(a.levelPitch);
    a.levelRoll = o["levelRoll"].toDouble(a.levelRoll);
    a.blendDeg = o["blendDeg"].toDouble(a.blendDeg);
    a.blendWideDeg = o["blendWideDeg"].toDouble(a.blendWideDeg);
    a.seamGain = o["seamGain"].toBool(a.seamGain);
    a.seamCut = o["seamCut"].toBool(a.seamCut);
    a.seamFlow = o["seamFlow"].toBool(a.seamFlow);
    a.stickConeDeg = o["stickConeDeg"].toDouble(a.stickConeDeg);
    a.rollingDir = o["rollingDir"].toInt(a.rollingDir);
    a.rollingFlip2 = o["rollingFlip2"].toBool(a.rollingFlip2);
    if (o["stickDir"].isArray() && o["stickDir"].toArray().size() == 3)
        for (int i = 0; i < 3; ++i) a.stickDir[size_t(i)] = o["stickDir"].toArray()[i].toDouble();
    return a;
}

QJsonObject MediaItem::toJson() const
{
    QJsonObject o;
    o["id"] = id;
    o["path"] = path;
    o["name"] = name;
    o["kind"] = kind == MediaKind::DualFisheye ? "dualfisheye" : (kind == MediaKind::Equirect ? "equirect" : "flat");
    o["source"] = source;
    o["model"] = model;
    o["duration"] = duration;
    o["fps"] = fps;
    o["width"] = width;
    o["height"] = height;
    o["bitDepth"] = bitDepth;
    o["sideBySide"] = sideBySide;
    o["tracks"] = QJsonArray { trackIndex[0], trackIndex[1] };
    o["audioIndex"] = audioIndex;
    o["dataIndex"] = dataIndex;
    o["colorTrc"] = colorTrc;
    o["colorInput"] = inputName(colorInput);
    o["colorAuto"] = colorAuto;
    o["lutPath"] = lutPath;
    o["hasAttitude"] = hasAttitude;
    o["rigNote"] = rigNote;
    o["adjust"] = adjustJson(adjust);
    o["seamScore"] = seamScore;
    o["proxyPath"] = proxyPath;
    return o;
}

MediaItem MediaItem::fromJson(const QJsonObject& o)
{
    MediaItem m;
    m.id = o["id"].toString();
    m.path = o["path"].toString();
    m.name = o["name"].toString();
    QString k = o["kind"].toString();
    m.kind = k == "dualfisheye" ? MediaKind::DualFisheye : (k == "equirect" ? MediaKind::Equirect : MediaKind::Flat);
    m.source = o["source"].toString();
    m.model = o["model"].toString();
    m.duration = o["duration"].toDouble();
    m.fps = o["fps"].toDouble(30);
    m.width = o["width"].toInt();
    m.height = o["height"].toInt();
    m.bitDepth = o["bitDepth"].toInt(8);
    m.sideBySide = o["sideBySide"].toBool();
    QJsonArray t = o["tracks"].toArray();
    if (t.size() >= 2) {
        m.trackIndex[0] = t[0].toInt();
        m.trackIndex[1] = t[1].toInt();
    }
    m.audioIndex = o["audioIndex"].toInt(-1);
    m.dataIndex = o["dataIndex"].toInt(-1);
    m.colorTrc = o["colorTrc"].toString();
    m.colorInput = inputFromName(o["colorInput"].toString());
    m.colorAuto = o["colorAuto"].toBool(true);
    m.lutPath = o["lutPath"].toString();
    m.hasAttitude = o["hasAttitude"].toBool();
    m.rigNote = o["rigNote"].toString();
    m.adjust = adjustFrom(o["adjust"].toObject());
    m.seamScore = o["seamScore"].toDouble(-1);
    m.proxyPath = o["proxyPath"].toString();
    return m;
}

double Clip::speedAtSrc(double srcRel) const
{
    if (speedRamp.empty()) return std::max(0.01, std::abs(speed));
    if (srcRel <= speedRamp.front().first) return std::max(0.01, speedRamp.front().second);
    if (srcRel >= speedRamp.back().first) return std::max(0.01, speedRamp.back().second);
    for (size_t i = 1; i < speedRamp.size(); ++i) {
        if (srcRel <= speedRamp[i].first) {
            double a = speedRamp[i - 1].first, b = speedRamp[i].first;
            double f = b > a ? (srcRel - a) / (b - a) : 1.0;
            return std::max(0.01, speedRamp[i - 1].second + (speedRamp[i].second - speedRamp[i - 1].second) * f);
        }
    }
    return std::max(0.01, speedRamp.back().second);
}

double Clip::outAtSrc(double srcRel) const
{
    if (speedRamp.empty()) return srcRel / std::max(0.01, std::abs(speed));
    // Ausgabezeit = ∫ dt / Tempo(t) (Trapezregel in 2-ms-Schritten)
    const double h = 0.002;
    double t = 0, acc = 0;
    srcRel = std::clamp(srcRel, 0.0, length());
    while (t + h <= srcRel) {
        acc += 0.5 * h * (1.0 / speedAtSrc(t) + 1.0 / speedAtSrc(t + h));
        t += h;
    }
    if (srcRel > t) acc += (srcRel - t) / speedAtSrc(t);
    return acc;
}

double Clip::outLength() const
{
    return outAtSrc(length());
}

double Clip::srcAtOut(double outT) const
{
    if (speedRamp.empty()) {
        double local = std::clamp(outT * std::max(0.01, std::abs(speed)), 0.0, length());
        return speed >= 0 ? local : length() - local;
    }
    const double h = 0.002;
    double t = 0, acc = 0;
    double len = length();
    while (t + h <= len) {
        double step = 0.5 * h * (1.0 / speedAtSrc(t) + 1.0 / speedAtSrc(t + h));
        if (acc + step >= outT) return t + h * std::clamp((outT - acc) / std::max(1e-9, step), 0.0, 1.0);
        acc += step;
        t += h;
    }
    return len;
}

QJsonObject Clip::toJson() const
{
    QJsonObject o;
    o["id"] = id;
    o["mediaId"] = mediaId;
    o["start"] = start;
    o["end"] = end;
    QJsonArray kf;
    for (const auto& k : keyframes)
        kf.push_back(QJsonObject { { "t", k.t }, { "yaw", k.yaw }, { "pitch", k.pitch }, { "roll", k.roll }, { "fov", k.fov }, { "kind", viewKindName(k.kind) }, { "easing", k.easing } });
    o["keyframes"] = kf;
    o["speed"] = speed;
    {
        QJsonArray ramp;
        for (const auto& [t, sp] : speedRamp) ramp.push_back(QJsonObject { { "t", t }, { "speed", sp } });
        o["speedRamp"] = ramp;
    }
    o["mirror"] = mirror;
    o["color"] = QJsonObject { { "brightness", color.brightness }, { "contrast", color.contrast }, { "saturation", color.saturation }, { "sharpness", color.sharpness }, { "exposure", color.exposure }, { "denoise", color.denoise } };
    o["stab"] = stabModeName(stab);
    o["stabDefault"] = stabDefault;
    o["transition"] = QJsonObject { { "type", transition.type }, { "duration", transition.duration } };
    o["gain"] = gain;
    return o;
}

Clip Clip::fromJson(const QJsonObject& o)
{
    Clip c;
    c.id = o["id"].toString();
    c.mediaId = o["mediaId"].toString();
    c.start = o["start"].toDouble();
    c.end = o["end"].toDouble();
    c.keyframes.clear();
    for (const auto& kv : o["keyframes"].toArray()) {
        const QJsonObject k = kv.toObject();
        Keyframe f;
        f.t = k["t"].toDouble();
        f.yaw = k["yaw"].toDouble();
        f.pitch = k["pitch"].toDouble();
        f.roll = k["roll"].toDouble();
        f.fov = k["fov"].toDouble(90);
        f.kind = viewKindFromName(k["kind"].toString());
        f.easing = k["easing"].toString("weich");
        c.keyframes.push_back(f);
    }
    if (c.keyframes.empty()) c.keyframes.push_back(Keyframe {});
    c.speed = o["speed"].toDouble(1.0);
    for (const QJsonValue& v : o["speedRamp"].toArray()) c.speedRamp.emplace_back(v.toObject()["t"].toDouble(), v.toObject()["speed"].toDouble(1.0));
    c.mirror = o["mirror"].toBool(false);
    const QJsonObject col = o["color"].toObject();
    c.color.brightness = col["brightness"].toDouble(0);
    c.color.contrast = col["contrast"].toDouble(1);
    c.color.saturation = col["saturation"].toDouble(1);
    c.color.sharpness = col["sharpness"].toDouble(0);
    c.color.exposure = col["exposure"].toDouble(0);
    c.color.denoise = col["denoise"].toDouble(0);
    c.stab = stabModeFromName(o["stab"].toString());
    c.stabDefault = o["stabDefault"].toBool(true);
    const QJsonObject t = o["transition"].toObject();
    c.transition.type = t["type"].toString("ueberblenden");
    c.transition.duration = t["duration"].toDouble(0.5);
    c.gain = o["gain"].toDouble(1.0);
    return c;
}

QJsonObject MusicTrack::toJson() const
{
    QJsonObject o;
    o["path"] = path;
    o["title"] = title;
    o["artist"] = artist;
    o["license"] = license;
    o["licenseUrl"] = licenseUrl;
    o["sourceUrl"] = sourceUrl;
    o["attribution"] = attribution;
    o["offset"] = offset;
    o["gain"] = gain;
    o["fadeOut"] = fadeOut;
    o["bpm"] = bpm;
    QJsonArray b;
    for (double t : beats) b.push_back(t);
    o["beats"] = b;
    return o;
}

MusicTrack MusicTrack::fromJson(const QJsonObject& o)
{
    MusicTrack m;
    m.path = o["path"].toString();
    m.title = o["title"].toString();
    m.artist = o["artist"].toString();
    m.license = o["license"].toString();
    m.licenseUrl = o["licenseUrl"].toString();
    m.sourceUrl = o["sourceUrl"].toString();
    m.attribution = o["attribution"].toString();
    m.offset = o["offset"].toDouble();
    m.gain = o["gain"].toDouble(0.8);
    m.fadeOut = o["fadeOut"].toDouble(2.0);
    m.bpm = o["bpm"].toDouble();
    for (const auto& v : o["beats"].toArray()) m.beats.push_back(v.toDouble());
    return m;
}

const MediaItem* Project::mediaById(const QString& id) const
{
    for (const auto& m : media)
        if (m.id == id) return &m;
    return nullptr;
}
MediaItem* Project::mediaById(const QString& id)
{
    for (auto& m : media)
        if (m.id == id) return &m;
    return nullptr;
}
const Clip* Project::clipById(const QString& id) const
{
    for (const auto& c : clips)
        if (c.id == id) return &c;
    return nullptr;
}
Clip* Project::clipById(const QString& id)
{
    for (auto& c : clips)
        if (c.id == id) return &c;
    return nullptr;
}

double Project::clipFilmStart(size_t index) const
{
    double t = 0;
    for (size_t i = 0; i < index && i < clips.size(); ++i) {
        t += clips[i].outLength();
        if (i + 1 < clips.size() && clips[i].transition.type != "keiner") t -= std::min(clips[i].transition.duration, std::min(clips[i].outLength(), clips[i + 1].outLength()) / 2);
    }
    return t;
}

double Project::filmDuration() const
{
    if (clips.empty()) return 0;
    return clipFilmStart(clips.size() - 1) + clips.back().outLength();
}

QJsonObject Project::toJson() const
{
    QJsonObject o;
    o["version"] = version;
    o["app"] = "Video-App";
    QJsonArray m, c;
    for (const auto& x : media) m.push_back(x.toJson());
    for (const auto& x : clips) c.push_back(x.toJson());
    o["media"] = m;
    o["clips"] = c;
    if (music) o["music"] = music->toJson();
    o["clipLength"] = clipLength;
    o["beatSnap"] = beatSnap;
    o["stabDefault"] = stabModeName(stabDefault);
    o["stabSmooth"] = stabSmooth;
    o["transitionDefault"] = QJsonObject { { "type", transitionDefault.type }, { "duration", transitionDefault.duration } };
    o["export"] = QJsonObject { { "longEdge", exportSettings.longEdge }, { "aspect", exportSettings.aspect }, { "format", exportSettings.format }, { "quality", exportSettings.quality }, { "bitrateMbps", exportSettings.bitrateMbps }, { "fps", exportSettings.fps }, { "stabilize", exportSettings.stabilize } };
    o["viewMode"] = viewMode;
    return o;
}

Project Project::fromJson(const QJsonObject& o)
{
    Project p;
    p.version = o["version"].toInt(3);
    for (const auto& v : o["media"].toArray()) p.media.push_back(MediaItem::fromJson(v.toObject()));
    for (const auto& v : o["clips"].toArray()) p.clips.push_back(Clip::fromJson(v.toObject()));
    if (o.contains("music")) p.music = MusicTrack::fromJson(o["music"].toObject());
    p.clipLength = o["clipLength"].toDouble(3.0);
    p.beatSnap = o["beatSnap"].toBool(true);
    p.stabDefault = stabModeFromName(o["stabDefault"].toString());
    p.stabSmooth = o["stabSmooth"].toDouble(1.0);
    const QJsonObject t = o["transitionDefault"].toObject();
    p.transitionDefault.type = t["type"].toString("ueberblenden");
    p.transitionDefault.duration = t["duration"].toDouble(0.5);
    const QJsonObject e = o["export"].toObject();
    p.exportSettings.longEdge = e["longEdge"].toInt(std::max(e["width"].toInt(3840), e["height"].toInt(0)));
    p.exportSettings.aspect = e["aspect"].toString("9:16");
    p.exportSettings.format = e["format"].toString("hlg");
    p.exportSettings.quality = e["quality"].toInt(20);
    p.exportSettings.bitrateMbps = e["bitrateMbps"].toInt(0);
    p.exportSettings.fps = e["fps"].toDouble(0);
    p.exportSettings.stabilize = e["stabilize"].toBool(true);
    p.viewMode = o["viewMode"].toString("film");
    return p;
}

bool Project::save(const QString& file, QString* error) const
{
    QFile f(file);
    if (!f.open(QIODevice::WriteOnly)) {
        if (error) *error = "Projektdatei konnte nicht geschrieben werden";
        return false;
    }
    f.write(QJsonDocument(toJson()).toJson(QJsonDocument::Indented));
    return true;
}

std::optional<Project> Project::load(const QString& file, QString* error)
{
    QFile f(file);
    if (!f.open(QIODevice::ReadOnly)) {
        if (error) *error = "Projektdatei konnte nicht gelesen werden";
        return std::nullopt;
    }
    QJsonParseError pe;
    QJsonDocument d = QJsonDocument::fromJson(f.readAll(), &pe);
    if (!d.isObject()) {
        if (error) *error = "Projektdatei ist kein gültiges JSON: " + pe.errorString();
        return std::nullopt;
    }
    Project p = fromJson(d.object());
    p.path = file;
    return p;
}

Clip* clickCut(Project& p, const QString& mediaId, double time, const ViewState* view)
{
    const MediaItem* m = p.mediaById(mediaId);
    if (!m) return nullptr;
    double len = p.clipLength;
    if (p.beatSnap && p.music && p.music->bpm > 0) {
        // Clipgrenzen im Film auf Beats: Clipdauer abzüglich der Übergangs-Überlappung ist ein Vielfaches des Beats
        double beat = 60.0 / p.music->bpm;
        double ov = p.transitionDefault.type == "keiner" ? 0 : std::min(p.transitionDefault.duration, len / 2);
        len = snapLengthToBeats(len - ov, beat) + ov;
    }
    size_t before = p.clips.size();
    Clip* c = addClick(p, mediaId, time, len, m->duration);
    if (!c) return nullptr;
    bool fresh = p.clips.size() > before;
    if (fresh) {
        if (view) {
            c->keyframes[0].yaw = view->yaw;
            c->keyframes[0].pitch = view->pitch;
            c->keyframes[0].roll = view->roll;
            c->keyframes[0].fov = view->fov;
            c->keyframes[0].kind = view->kind;
        }
        c->transition = p.transitionDefault;
    }
    return c;
}

double snapLengthToBeats(double length, double beatInterval)
{
    if (beatInterval <= 0) return length;
    double n = std::max(1.0, std::round(length / beatInterval));
    return n * beatInterval;
}

Clip* addClick(Project& p, const QString& mediaId, double time, double length, double mediaDuration)
{
    double half = length / 2;
    double s = time - half, e = time + half;
    if (s < 0) {
        e -= s;
        s = 0;
    }
    if (mediaDuration > 0 && e > mediaDuration) {
        s = std::max(0.0, s - (e - mediaDuration));
        e = mediaDuration;
    }
    Clip c;
    c.id = newId();
    c.mediaId = mediaId;
    c.start = s;
    c.end = e;
    c.stab = p.stabDefault;
    c.transition = p.transitionDefault;
    // Überlappung mit vorhandenen Clips desselben Mediums zusammenführen
    for (size_t i = 0; i < p.clips.size(); ++i) {
        Clip& o = p.clips[i];
        if (o.mediaId != mediaId) continue;
        if (c.start <= o.end && c.end >= o.start) {
            o.start = std::min(o.start, c.start);
            o.end = std::max(o.end, c.end);
            // weitere Überlappungen einsammeln
            for (size_t j = 0; j < p.clips.size();) {
                Clip& q = p.clips[j];
                if (j != i && q.mediaId == mediaId && q.start <= o.end && q.end >= o.start) {
                    o.start = std::min(o.start, q.start);
                    o.end = std::max(o.end, q.end);
                    p.clips.erase(p.clips.begin() + long(j));
                    if (j < i) --i;
                } else {
                    ++j;
                }
            }
            return &p.clips[i];
        }
    }
    // Einordnen: nach Medium und Startzeit
    size_t pos = p.clips.size();
    for (size_t i = 0; i < p.clips.size(); ++i) {
        if (p.clips[i].mediaId == mediaId && p.clips[i].start > c.start) {
            pos = i;
            break;
        }
    }
    if (pos == p.clips.size()) {
        // ans Ende der Clips dieses Mediums, sonst ans Ende
        for (size_t i = p.clips.size(); i > 0; --i)
            if (p.clips[i - 1].mediaId == mediaId) {
                pos = i;
                break;
            }
    }
    p.clips.insert(p.clips.begin() + long(pos), c);
    return &p.clips[pos];
}

} // namespace va
