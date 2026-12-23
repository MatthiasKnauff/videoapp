#include <cmath>
#include "dji.h"
#include "pb.h"
#include <algorithm>
#include <cctype>

namespace va::dji {

using pb::Msg;

namespace {

struct PairDef {
    Family family;
    double dist;
};
const PairDef PAIRS[12] = {
    { Family::NativeRefine, 0 }, { Family::RefineFar, 0 }, { Family::LensGuards, 0 }, { Family::AboveWater, 0 },
    { Family::UnderWater, 0 }, { Family::Native, 0 }, { Family::RefineFarAt, 7 }, { Family::RefineFarAt, 9 },
    { Family::RefineFarAt, 11 }, { Family::RefineFarAt, 12.5 }, { Family::RefineFarAt, 14 }, { Family::RefineFarAt, 16 },
};

std::optional<Dewarp> parseDewarp(const Msg& m)
{
    auto fx = m.f64(1);
    if (!fx || !std::isfinite(*fx) || *fx <= 0) return std::nullopt;
    Dewarp d;
    d.fx = *fx;
    d.fy = m.f64Or(2, *fx);
    d.cx = m.f64Or(3, 0);
    d.cy = m.f64Or(4, 0);
    d.k = { m.f64Or(5, 0), m.f64Or(6, 0), m.f64Or(7, 0), m.f64Or(8, 0), m.f64Or(15, 0) };
    auto pv = m.floats(20);
    d.p = { pv.size() > 0 ? pv[0] : 0.0, pv.size() > 1 ? pv[1] : 0.0 };
    // Ältere Tabellen in OpenCV-Reihenfolge [k1 k2 p1 p2 k3]: tangentiale Terme stehen in k3/k4
    if (d.p[0] == 0 && d.p[1] == 0) {
        d.p = { d.k[2], d.k[3] };
        d.k[2] = d.k[3] = 0;
    }
    d.w = m.f64Or(10, 0);
    d.h = m.f64Or(11, 0);
    d.yaw = m.f64Or(12, 0);
    d.pitch = m.f64Or(13, 90);
    d.roll = m.f64Or(14, 0);
    d.lensModel = m.f64Or(24, 0);
    d.temperature = m.f64Or(25, 0);
    auto ox = m.floats(22), oy = m.floats(23);
    bool allZero = true;
    for (size_t i = 0; i < std::min(ox.size(), oy.size()); ++i) {
        d.occlusion.push_back(dvec2(ox[i], oy[i]));
        if (ox[i] != 0 || oy[i] != 0) allZero = false;
    }
    if (allZero) d.occlusion.clear();
    if (auto q = m.sub(26)) {
        auto w = q->f64(1), x = q->f64(2), y = q->f64(3), z = q->f64(4);
        if (w && x && y && z) d.camImuQ = quatWXYZ(*w, *x, *y, *z);
    }
    return d;
}

std::vector<Slot> parseSlots(const Msg& stream, uint32_t field)
{
    std::vector<Slot> out;
    auto pano = stream.sub(field);
    if (!pano) return out;
    std::vector<std::pair<uint32_t, Dewarp>> byIndex;
    for (const auto& f : pano->fields()) {
        if (f.wire != pb::Wire::Bytes) continue;
        if (auto d = parseDewarp(Msg(f.data, f.len))) byIndex.emplace_back(f.num, *d);
    }
    for (int i = 0; i < 12; ++i) {
        uint32_t si = 2 * i + 1, mi = si + 1;
        const Dewarp* s = nullptr;
        const Dewarp* mm = nullptr;
        for (auto& [n, d] : byIndex) {
            if (n == si) s = &d;
            if (n == mi) mm = &d;
        }
        if (s && mm) {
            Slot sl;
            sl.family = PAIRS[i].family;
            sl.distanceM = PAIRS[i].dist;
            sl.slave = *s;
            sl.master = *mm;
            out.push_back(sl);
        }
    }
    return out;
}

std::string lower(std::string s)
{
    for (auto& c : s) c = char(std::tolower(uint8_t(c)));
    return s;
}

} // namespace

Lens Dewarp::lens(double size) const
{
    Lens l;
    l.model = LensModel::ThetaPoly;
    l.fx = fx;
    l.fy = fy;
    l.cx = cx;
    l.cy = cy;
    l.k = k;
    l.p = p;
    l.w = std::max(1.0, w);
    l.h = std::max(1.0, h);
    l.maxTheta = 110 * D2R;
    if (w > 0 && std::abs(w - size) > 0.5) l = l.scaled(size / w);
    l.maxTheta = l.validity(110);
    return l;
}

dmat3 Dewarp::rotation() const
{
    return rotY(yaw * D2R) * rotZ(roll * D2R) * rotX((pitch - 90) * D2R);
}

std::string Slot::label() const
{
    switch (family) {
    case Family::NativeRefine: return "Werkskalibrierung (verfeinert, unendlich)";
    case Family::RefineFar: return "Werkskalibrierung (verfeinert, fern)";
    case Family::RefineFarAt: { char b[64]; std::snprintf(b, sizeof b, "Stitching-Distanz %.1f m", distanceM); return b; }
    case Family::LensGuards: return "Objektivschutz";
    case Family::AboveWater: return "Tauchgehäuse über Wasser";
    case Family::UnderWater: return "Tauchgehäuse unter Wasser";
    default: return "Werkskalibrierung (unverfeinert)";
    }
}

std::optional<Clip> Clip::parse(const uint8_t* packet, size_t len)
{
    Msg root(packet, len);
    auto clip = root.sub(1);
    if (!clip) return std::nullopt;
    Msg hdr = clip->sub(1).value_or(Msg());
    Clip c;
    c.product = hdr.str(10).value_or("");
    c.protoFile = hdr.str(1).value_or("");
    c.serial = hdr.str(5).value_or("");
    c.firmware = hdr.str(6).value_or("");
    if (auto m = clip->sub(4)) c.sensorReadoutNs = m->u64(1);
    if (auto m = clip->sub(11)) c.lroNs = m->u64(1);
    if (auto m = clip->sub(12)) {
        auto w = m->u64(1), h = m->u64(2);
        if (w && h) c.sensorSize = std::make_pair(uint32_t(*w), uint32_t(*h));
    }
    if (auto m = clip->sub(8)) if (auto v = m->u64(1)) c.imuRateHz = uint32_t(*v);
    if (auto m = clip->sub(9)) c.sensorFps = m->f64(1);
    if (auto m = clip->sub(7)) if (auto v = m->u64(1)) c.eis = uint32_t(*v);
    if (auto s = root.sub(2)) {
        if (auto cm = s->sub(2)) if (auto col = cm->sub(4)) if (auto v = col->u64(1)) c.colorMode = uint32_t(*v);
        std::string pf = lower(c.protoFile);
        bool prefer6 = c.product == "Osmo 360" || c.product == "DJI Osmo360" || (pf.find("oq101") != std::string::npos && pf.find("wa530") == std::string::npos);
        uint32_t order[2] = { prefer6 ? 6u : 5u, prefer6 ? 5u : 6u };
        for (uint32_t f : order) {
            auto calibSlots = parseSlots(*s, f);
            if (!calibSlots.empty()) {
                c.calibSlots = calibSlots;
                if (f == 5) if (auto em = s->sub(6)) c.extriLensMode = uint32_t(em->u64(1).value_or(0));
                break;
            }
        }
    }
    return c;
}

int Clip::masterTrack() const
{
    if (product == "Osmo 360 II" || product == "Osmo 360 Air" || product == "DJI Avata360") return 0;
    return 1;
}

const Slot* Clip::activeSlot() const
{
    std::optional<Family> housing;
    if (extriLensMode == 1) housing = Family::LensGuards;
    if (extriLensMode == 2) housing = Family::UnderWater;
    if (housing)
        for (const auto& s : calibSlots)
            if (s.family == *housing) return &s;
    for (const auto& s : calibSlots)
        if (!s.isHousing()) return &s;
    return nullptr;
}

std::string Clip::modelName() const
{
    std::string p = product;
    if (p.empty()) return "DJI";
    auto rep = [&](const std::string& a, const std::string& b) {
        for (size_t i; (i = p.find(a)) != std::string::npos;) p.replace(i, a.size(), b);
    };
    rep("Avata360", "Avata 360");
    rep("Osmo360", "Osmo 360");
    return p;
}

std::optional<Rig> Clip::rig(double size, const Slot* slot) const
{
    if (!slot) slot = activeSlot();
    if (!slot) return std::nullopt;
    int mt = masterTrack();
    auto mk = [&](const Dewarp& d, int track) {
        RigLens l;
        l.track = track;
        l.lens = d.lens(size);
        l.rot = d.rotation();
        l.occlusion = d.occlusion;
        l.camImuQ = d.camImuQ;
        return l;
    };
    Rig r;
    r.source = RigSource::Dji;
    r.model = modelName();
    r.note = "Herstellerkalibrierung DJI – " + slot->label();
    r.lenses = { mk(slot->master, mt), mk(slot->slave, 1 - mt) };
    return r;
}

std::optional<Frame> Frame::parse(const uint8_t* packet, size_t len)
{
    Msg root(packet, len);
    auto fm = root.sub(3);
    if (!fm) return std::nullopt;
    auto hdr = fm->sub(1);
    if (!hdr) return std::nullopt;
    auto ts = hdr->u64(2);
    if (!ts) return std::nullopt;
    Frame fr;
    fr.seq = hdr->u64(1);
    fr.tsUs = *ts;
    if (auto cam = fm->sub(2)) {
        if (auto iso = cam->sub(3)) fr.iso = iso->f64(1);
        if (auto e = cam->sub(4)) {
            auto v = e->varints(1);
            if (v.size() >= 2 && v[1] > 0) fr.exposure = std::make_pair(uint32_t(v[0]), uint32_t(v[1]));
        }
    }
    if (auto imu = fm->sub(3)) {
        std::optional<Msg> att;
        if (auto multi = imu->sub(2)) att = multi->sub(1);
        if (!att) att = imu->sub(4);
        if (att) {
            fr.quatTsUs = att->u64(1);
            for (const auto& q : att->subs(3)) {
                auto w = q.f64(1), x = q.f64(2), y = q.f64(3), z = q.f64(4);
                if (w && x && y && z && (*w * *w + *x * *x + *y * *y + *z * *z) > 0.5) fr.quats.push_back(quatWXYZ(*w, *x, *y, *z));
            }
        }
        if (auto r = imu->sub(5)) {
            fr.rawTsUs = r->u64(1);
            for (const auto& s : r->subs(2))
                fr.raw.push_back({ float(s.f64Or(1, 0)), float(s.f64Or(2, 0)), float(s.f64Or(3, 0)), float(s.f64Or(4, 0)), float(s.f64Or(5, 0)), float(s.f64Or(6, 0)) });
        }
    }
    if (auto d = fm->sub(4)) {
        if (auto v = d->sub(2)) {
            auto x = v->f64(1), y = v->f64(2), z = v->f64(3);
            if (x && y && z) fr.velocity = dvec3(*x, *y, *z);
        }
        if (auto a = d->sub(3)) {
            auto p = a->i64(1), r = a->i64(2), y = a->i64(3);
            if (p && r && y) fr.attitudeDeg = dvec3(*p / 10.0, *r / 10.0, *y / 10.0);
        }
        if (auto al = d->sub(5)) fr.relAltMm = al->f64(1);
    }
    return fr;
}

} // namespace va::dji
