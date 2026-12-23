#include <cmath>
#include "insta.h"
#include "pb.h"
#include <cstdio>
#include <cstring>
#include <stdexcept>

namespace va::insta {

using pb::Msg;

static const char MAGIC[] = "8db42d694ccc418790edff439fe026bf";
static const size_t FOOTER = 32 + 4 + 4 + 32;

static std::optional<int> fieldsPerLens(int version)
{
    switch (version) {
    case 0: return 6;
    case 2: return 16;
    case 3: return 19;
    case 6: return 27;
    default: return std::nullopt;
    }
}

static std::vector<std::string> split(const std::string& s, char c)
{
    std::vector<std::string> out;
    std::string cur;
    for (char ch : s) {
        if (ch == c) {
            out.push_back(cur);
            cur.clear();
        } else {
            cur += ch;
        }
    }
    out.push_back(cur);
    return out;
}

static std::optional<double> num(const std::vector<std::string>& t, size_t i)
{
    if (i >= t.size()) return std::nullopt;
    char* end = nullptr;
    double v = std::strtod(t[i].c_str(), &end);
    if (end == t[i].c_str() || !std::isfinite(v)) return std::nullopt;
    return v;
}

std::optional<Offset> parseOffset(const std::string& raw)
{
    std::string s = raw;
    while (!s.empty() && (s.back() == ' ' || s.back() == '\n' || s.back() == '\r' || s.back() == '\0')) s.pop_back();
    auto t = split(s, '_');
    if (t.size() < 3) return std::nullopt;
    auto flagsD = num(t, t.size() - 1);
    if (!flagsD || *flagsD < 0) return std::nullopt;
    long long flags = (long long)*flagsD;
    int version = int(flags >> 16);
    auto per = fieldsPerLens(version);
    if (!per) return std::nullopt;
    auto numD = num(t, 0);
    if (!numD) return std::nullopt;
    size_t n = size_t(*numD);
    size_t expected = n * size_t(*per) + (version == 0 ? 4 : 2);
    if (n == 0 || t.size() != expected) return std::nullopt;
    Offset o;
    o.version = version;
    o.x = int((flags >> 8) & 0xff);
    o.text = s;
    for (size_t i = 0; i < n; ++i) {
        size_t b = 1 + i * size_t(*per);
        OffsetLens l;
        auto f = [&](size_t k) -> std::optional<double> { return num(t, k); };
        try {
            auto req = [&](size_t k) { auto v = f(k); if (!v) throw std::runtime_error("token"); return *v; };
            if (version == 0) {
                l.radius = req(b);
                l.centre = { req(b + 1), req(b + 2) };
                l.ypr = { req(b + 3), req(b + 4), req(b + 5) };
                l.width = req(1 + n * size_t(*per));
                l.height = req(2 + n * size_t(*per));
                l.lensType = int(flags & 0xff);
            } else if (version == 2) {
                l.radius = req(b);
                l.centre = { req(b + 1), req(b + 2) };
                l.ypr = { req(b + 3), req(b + 4), req(b + 5) };
                l.translation = { req(b + 6), req(b + 7), req(b + 8) };
                for (size_t k = 9; k < 13; ++k) l.coeffs.push_back(req(b + k));
                l.width = req(b + 13);
                l.height = req(b + 14);
                l.lensType = int(req(b + 15));
            } else {
                size_t nc = version == 3 ? 5 : 13;
                l.xi = req(b);
                l.focal = { req(b + 1), req(b + 2) };
                l.centre = { req(b + 3), req(b + 4) };
                l.ypr = { req(b + 5), req(b + 6), req(b + 7) };
                l.translation = { req(b + 8), req(b + 9), req(b + 10) };
                for (size_t k = 11; k < 11 + nc; ++k) l.coeffs.push_back(req(b + k));
                l.width = req(b + 11 + nc);
                l.height = req(b + 12 + nc);
                l.lensType = int(req(b + 13 + nc));
            }
        } catch (const std::runtime_error&) {
            return std::nullopt;
        }
        o.lenses.push_back(l);
    }
    return o;
}

double classHalfFieldDeg(int lt)
{
    double full = 190;
    switch (lt) {
    case 19: case 33: case 38: case 40: case 41: case 44: case 70: case 71: case 85: case 113: case 131: case 142: case 149: case 150: case 193: full = 200; break;
    case 140: case 141: case 156: full = 195; break;
    default: break;
    }
    return full / 2;
}

Meta Meta::parse(const uint8_t* b, size_t n)
{
    Msg m(b, n);
    Meta me;
    auto off = [&](uint32_t f) -> std::optional<Offset> {
        auto s = m.str(f);
        if (!s) return std::nullopt;
        return parseOffset(*s);
    };
    me.serial = m.str(1).value_or("");
    me.camera = m.str(2).value_or("");
    me.firmware = m.str(3).value_or("");
    me.offsetV1 = off(5);
    me.offsetV2 = off(53);
    me.offsetV3 = off(54);
    me.offsetV6 = off(111);
    if (auto w = m.sub(27)) {
        auto sw = w->u64(1), sh = w->u64(2), dw = w->u64(3), dh = w->u64(4);
        if (sw && sh && dw && dh && *sw > 0 && *sh > 0 && *dw > 0 && *dh > 0) {
            WindowCrop c;
            c.srcW = uint32_t(*sw);
            c.srcH = uint32_t(*sh);
            c.dstW = uint32_t(*dw);
            c.dstH = uint32_t(*dh);
            c.offX = int32_t(w->i64(5).value_or(0));
            c.offY = int32_t(w->i64(6).value_or(0));
            me.windowCrop = c;
        }
    }
    if (auto d = m.sub(19)) {
        auto x = d->u64(1), y = d->u64(2);
        if (x && y) me.dimension = std::make_pair(uint32_t(*x), uint32_t(*y));
    }
    auto u32 = [&](uint32_t f) -> std::optional<uint32_t> { auto v = m.u64(f); if (!v) return std::nullopt; return uint32_t(*v); };
    me.frameRate = u32(20);
    me.totalTimeS = u32(10);
    me.multiTrackOrder = u32(80);
    me.fileRotate = u32(130);
    me.camPosture = u32(46);
    me.gyroType = u32(51);
    me.panoRecordType = u32(79);
    me.firstFrameTimestampUs = m.i64(24);
    if (m.boolean(29).value_or(false)) me.gyroTimestampMs = m.f64(28);
    me.rollingShutterMs = m.f64(25);
    me.isRawGyro = m.boolean(62).value_or(false);
    if (auto g = m.sub(65)) {
        if (auto a = g->u64(1)) me.accRangeG = double(*a);
        if (auto gy = g->u64(2)) me.gyroRangeDps = double(*gy);
    }
    return me;
}

const Offset* Meta::bestOffset() const
{
    if (offsetV6) return &*offsetV6;
    if (offsetV3) return &*offsetV3;
    if (offsetV2) return &*offsetV2;
    if (offsetV1) return &*offsetV1;
    return nullptr;
}

std::vector<ImuSample> parseGyro(const uint8_t* b, size_t n, const Meta& meta)
{
    std::vector<ImuSample> out;
    if (meta.isRawGyro) {
        double as = meta.accRangeG.value_or(16.0) / 32768.0;
        double gs = meta.gyroRangeDps.value_or(2000.0) / 32768.0;
        out.reserve(n / 20);
        for (size_t i = 0; i + 20 <= n; i += 20) {
            ImuSample s;
            std::memcpy(&s.tUs, b + i, 8);
            auto v = [&](size_t o) { uint16_t x; std::memcpy(&x, b + i + o, 2); return double(x) - 32768.0; };
            s.acc = dvec3(v(8) * as, v(10) * as, v(12) * as);
            s.gyro = dvec3(v(14) * gs, v(16) * gs, v(18) * gs);
            out.push_back(s);
        }
    } else {
        out.reserve(n / 56);
        for (size_t i = 0; i + 56 <= n; i += 56) {
            ImuSample s;
            uint64_t t;
            std::memcpy(&t, b + i, 8);
            s.tUs = t * 1000; // ms → µs
            auto d = [&](size_t o) { double x; std::memcpy(&x, b + i + o, 8); return x; };
            s.acc = dvec3(d(8), d(16), d(24));
            s.gyro = dvec3(d(32), d(40), d(48)) * R2D; // rad/s → °/s
            out.push_back(s);
        }
    }
    return out;
}

std::vector<std::pair<uint64_t, double>> parseExposure(const uint8_t* b, size_t n)
{
    std::vector<std::pair<uint64_t, double>> out;
    out.reserve(n / 16);
    for (size_t i = 0; i + 16 <= n; i += 16) {
        uint64_t t;
        double e;
        std::memcpy(&t, b + i, 8);
        std::memcpy(&e, b + i + 8, 8);
        out.emplace_back(t, e);
    }
    return out;
}

namespace {

struct FileHandle {
    FILE* f = nullptr;
    explicit FileHandle(const std::string& p) { f = std::fopen(p.c_str(), "rb"); }
    ~FileHandle() { if (f) std::fclose(f); }
    std::vector<uint8_t> readAt(uint64_t pos, uint64_t size)
    {
        std::vector<uint8_t> b((size_t)size);
#ifdef _WIN32
        _fseeki64(f, (long long)pos, SEEK_SET);
#else
        fseeko(f, (off_t)pos, SEEK_SET);
#endif
        if (size && std::fread(b.data(), 1, size_t(size), f) != size_t(size)) throw std::runtime_error("Lesefehler im Insta360-Trailer");
        return b;
    }
    uint64_t size()
    {
#ifdef _WIN32
        _fseeki64(f, 0, SEEK_END);
        return (uint64_t)_ftelli64(f);
#else
        fseeko(f, 0, SEEK_END);
        return (uint64_t)ftello(f);
#endif
    }
};

/// R = Ry(pitch + 90°)·Rz(yaw)·Rx(roll); Objektiv 0 zusätzlich um 180° um z (Welt → Objektiv).
dmat3 vendorRotation(const std::array<double, 3>& yprDeg, int lensIndex, int num)
{
    double yaw = yprDeg[0] * D2R, pitch = yprDeg[1] * D2R, roll = yprDeg[2] * D2R;
    dmat3 r = rotY(pitch + PI / 2) * rotZ(yaw) * rotX(roll);
    if (lensIndex == 0 && num == 2) r = r * rotZ(PI);
    return r;
}

} // namespace

File File::read(const std::string& path)
{
    FileHandle fh(path);
    if (!fh.f) throw std::runtime_error("Datei nicht lesbar: " + path);
    uint64_t size = fh.size();
    if (size < FOOTER + 16) throw std::runtime_error("Datei zu klein für einen Insta360-Trailer");
    auto foot = fh.readAt(size - FOOTER, FOOTER);
    if (std::memcmp(foot.data() + FOOTER - 32, MAGIC, 32) != 0) throw std::runtime_error("keine Insta360-Kennung am Dateiende");
    uint32_t trailer32, version;
    std::memcpy(&trailer32, foot.data() + 32, 4);
    std::memcpy(&version, foot.data() + 36, 4);
    uint64_t trailer = trailer32;
    if (trailer < FOOTER || trailer > size) throw std::runtime_error("Trailer-Größe unplausibel");
    uint64_t start = size - trailer;
    File out;
    out.trailerVersion = version;
    uint64_t off = FOOTER;
    while (off + 6 <= trailer && out.records.size() < 64) {
        auto h = fh.readAt(size - off - 6, 6);
        uint32_t rsize;
        std::memcpy(&rsize, h.data() + 2, 4);
        if (off + 6 + rsize > trailer) break;
        out.records.push_back(RecordInfo { h[1], h[0], rsize, size - off - 6 - rsize });
        off += 6 + rsize;
    }
    auto find = [&](uint8_t id) -> const RecordInfo* {
        for (const auto& r : out.records)
            if (r.id == id) return &r;
        return nullptr;
    };
    if (const RecordInfo* t = find(0)) {
        auto b = fh.readAt(t->pos, t->size);
        for (size_t i = 0; i + 10 <= b.size(); i += 10) {
            uint8_t id = b[i], format = b[i + 1];
            uint32_t rsize, o;
            std::memcpy(&rsize, b.data() + i + 2, 4);
            std::memcpy(&o, b.data() + i + 6, 4);
            if (id > 0 && !find(id) && uint64_t(o) + rsize <= trailer) out.records.push_back(RecordInfo { id, format, rsize, start + o });
        }
    }
    const RecordInfo* mr = find(1);
    if (!mr) throw std::runtime_error("Insta360: Metadaten-Record fehlt");
    auto mb = fh.readAt(mr->pos, mr->size);
    out.meta = Meta::parse(mb.data(), mb.size());
    if (const RecordInfo* g = find(3); g && g->size <= 512ull * 1024 * 1024) {
        auto gb = fh.readAt(g->pos, g->size);
        out.imu = parseGyro(gb.data(), gb.size(), out.meta);
    }
    if (const RecordInfo* e = find(4)) {
        auto eb = fh.readAt(e->pos, e->size);
        out.exposure = parseExposure(eb.data(), eb.size());
    }
    if (const RecordInfo* e = find(12)) {
        auto eb = fh.readAt(e->pos, e->size);
        out.exposure2 = parseExposure(eb.data(), eb.size());
    }
    return out;
}

int File::trackOfLens(int lens) const
{
    return meta.multiTrackOrder == 1 ? 1 - lens : lens;
}

std::optional<Rig> File::rig(double size) const
{
    const Offset* off = meta.bestOffset();
    if (!off || off->lenses.size() < 2) return std::nullopt;
    int n = int(off->lenses.size());
    double frameW = off->lenses[0].width / n;
    double frameH = off->lenses[0].height;
    dmat3 base = vendorRotation({ 0, 0, 90 }, 0, n);
    Rig rig;
    rig.source = RigSource::Insta;
    for (int i = 0; i < 2; ++i) {
        const OffsetLens& l = off->lenses[size_t(i)];
        double cx = l.centre[0] - frameW * i, cy = l.centre[1];
        double fx = l.focal[0], fy = l.focal[1], radius = l.radius;
        double w = frameW, h = frameH;
        if (meta.windowCrop) {
            const auto& c = *meta.windowCrop;
            double sw = c.srcW, sh = c.srcH, dw = c.dstW, dh = c.dstH;
            if (std::abs(frameW * sh - frameH * sw) < 1.0) {
                double s = sw / frameW;
                cx = s * (cx + 0.5) - 0.5 - (sw - dw) * 0.5 - c.offX;
                cy = s * (cy + 0.5) - 0.5 - (sh - dh) * 0.5 - c.offY;
                fx *= s;
                fy *= s;
                radius *= s;
                w = dw;
                h = dh;
            }
        }
        double tm = classHalfFieldDeg(l.lensType) * D2R;
        Lens lens;
        lens.cx = cx;
        lens.cy = cy;
        lens.w = w;
        lens.h = h;
        lens.mirror = (i == 0 && off->x == 5);
        if (off->version == 3 || off->version == 6) {
            lens.model = LensModel::Mei;
            lens.fx = fx;
            lens.fy = fy;
            auto c = [&](size_t k) { return k < l.coeffs.size() ? l.coeffs[k] : 0.0; };
            lens.k = { c(0), c(1), c(2), 0, 0 };
            lens.p = { c(3), c(4) };
            lens.xi = l.xi;
            lens.maxTheta = tm;
        } else if (off->version == 2 && l.coeffs.size() >= 4) {
            const auto& c = l.coeffs;
            double r = tm * (c[0] + c[1] * tm + c[2] * tm * tm + c[3] * tm * tm * tm);
            double f = r > 0 ? radius / r : 0;
            lens.model = LensModel::Poly;
            lens.fx = lens.fy = 1;
            lens.k = { f * c[0], f * c[1], f * c[2], f * c[3], 0 };
            lens.maxTheta = tm;
            lens.hasRim = true;
            lens.rimCx = cx;
            lens.rimCy = cy;
            lens.rimR = radius;
        } else {
            lens.model = LensModel::Ideal;
            lens.fx = lens.fy = radius / tm;
            lens.maxTheta = tm;
            lens.hasRim = true;
            lens.rimCx = cx;
            lens.rimCy = cy;
            lens.rimR = radius;
        }
        if (lens.w > 0 && std::abs(lens.w - size) > 0.5) lens = lens.scaled(size / lens.w);
        lens.maxTheta = std::min(lens.maxTheta, lens.validity(classHalfFieldDeg(l.lensType) + 5));
        RigLens rl;
        rl.track = trackOfLens(i);
        rl.lens = lens;
        rl.rot = vendorRotation(l.ypr, i, n) * glm::transpose(base);
        rig.lenses.push_back(rl);
    }
    rig.model = meta.camera.empty() ? "Insta360" : meta.camera;
    rig.note = "Herstellerkalibrierung Insta360 (offset_v" + std::to_string(off->version == 0 ? 1 : off->version) + ")";
    return rig;
}

} // namespace va::insta
