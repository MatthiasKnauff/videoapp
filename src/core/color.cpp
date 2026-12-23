#include "color.h"
#include <algorithm>
#include <cctype>
#include <cmath>
#include <fstream>
#include <sstream>

namespace va::color {

static const DLogM DLOGM_OSMO { -2.360862594, 0.630835854, 6.691455736, 1.011886004, 3.035658045, 0.822056039, 0.00786506109, 0.406199919 };
static const DLogM DLOGM_AVATA { -2.668848182, 0.675351607, 6.490939315, 1.010880517, 3.032641596, 1.083523670, 0.00849230825, 0.535930621 };

// Zeilen aus OpenOSV → GLM (spaltenweise konstruieren): m[col][row]
static dmat3 rows(double a, double b, double c, double d, double e, double f, double g, double h, double i)
{
    return dmat3(dvec3(a, d, g), dvec3(b, e, h), dvec3(c, f, i));
}
static const dmat3 N2020_OSMO = rows(0.807268560, 0.152663648, 0.040067792, 0.042878162, 0.990737677, -0.033615828, -0.009603872, -0.094263740, 1.103867650);
static const dmat3 N2020_AVATA = rows(0.750926971, 0.190621704, 0.058451325, 0.018074622, 0.940968931, 0.040956438, -0.008520790, -0.100171611, 1.108692408);
const dmat3 BT2020_TO_709 = rows(1.660491, -0.587641, -0.072850, -0.124550, 1.132900, -0.008349, -0.018151, -0.100579, 1.118730);
const dmat3 BT709_TO_2020 = rows(0.627404, 0.329283, 0.043313, 0.069097, 0.919540, 0.011362, 0.016391, 0.088013, 0.895595);

const DLogM& dlogm(Input in) { return in == Input::DLogMAvata ? DLOGM_AVATA : DLOGM_OSMO; }
dmat3 nativeTo2020(Input in) { return in == Input::DLogMAvata ? N2020_AVATA : N2020_OSMO; }

double dlogmToLinear(double code, const DLogM& c)
{
    double tmp = std::pow(2.0, c.scale * code + c.yShift) + c.xShift;
    return (tmp < c.cut ? tmp * c.slope + c.intercept : tmp * c.slope2) * c.mid;
}

static const double HLG_A = 0.17883277, HLG_B = 0.28466892, HLG_C = 0.55991073;
double hlgOetf(double e)
{
    e = std::clamp(e, 0.0, 1.0);
    return e <= 1.0 / 12 ? std::sqrt(3 * e) : HLG_A * std::log(12 * e - HLG_B) + HLG_C;
}
double hlgInverse(double v)
{
    v = std::clamp(v, 0.0, 1.0);
    return v <= 0.5 ? v * v / 3.0 : (std::exp((v - HLG_C) / HLG_A) + HLG_B) / 12.0;
}
static const double PQ_M1 = 0.1593017578125, PQ_M2 = 78.84375, PQ_C1 = 0.8359375, PQ_C2 = 18.8515625, PQ_C3 = 18.6875;
double pqOetf(double nits)
{
    double y = std::clamp(nits, 0.0, 10000.0) / 10000.0;
    double p = std::pow(y, PQ_M1);
    return std::pow((PQ_C1 + PQ_C2 * p) / (1 + PQ_C3 * p), PQ_M2);
}
double pqEotf(double v)
{
    v = std::clamp(v, 0.0, 1.0);
    double p = std::pow(v, 1.0 / PQ_M2);
    double y = std::pow(std::max(0.0, p - PQ_C1) / (PQ_C2 - PQ_C3 * p), 1.0 / PQ_M1);
    return y * 10000.0;
}
double bt709Oetf(double l)
{
    l = std::clamp(l, 0.0, 1.0);
    return l < 0.018 ? 4.5 * l : 1.099 * std::pow(l, 0.45) - 0.099;
}
double bt709Eotf(double v)
{
    v = std::clamp(v, 0.0, 1.0);
    return v < 0.081 ? v / 4.5 : std::pow((v + 0.099) / 1.099, 1.0 / 0.45);
}
double softClip(double x, double knee, double max)
{
    if (x <= knee) return x;
    double r = max - knee;
    return knee + r * (1 - std::exp(-(x - knee) / r));
}
double filmic(double x)
{
    x = std::max(0.0, x);
    return std::min(1.0, (x * (2.51 * x + 0.03)) / (x * (2.43 * x + 0.59) + 0.14));
}

dvec3 decodeInput(const dvec3& rgb, Input in)
{
    switch (in) {
    case Input::DLogMAvata:
    case Input::DLogMOsmo: {
        const DLogM& c = dlogm(in);
        dvec3 lin(dlogmToLinear(rgb.x, c), dlogmToLinear(rgb.y, c), dlogmToLinear(rgb.z, c));
        return nativeTo2020(in) * lin;
    }
    case Input::HLG: {
        // relatives Szenenlicht (0..1, 18 % Grau ≈ 0,0673) → 18 % Grau = 0,18
        dvec3 l(hlgInverse(rgb.x), hlgInverse(rgb.y), hlgInverse(rgb.z));
        return l / 0.2674;
    }
    case Input::PQ: {
        dvec3 n(pqEotf(rgb.x), pqEotf(rgb.y), pqEotf(rgb.z));
        return n * (0.18 / 26.0);
    }
    case Input::Linear2020:
        return rgb;
    default: {
        dvec3 l(bt709Eotf(rgb.x), bt709Eotf(rgb.y), bt709Eotf(rgb.z));
        return BT709_TO_2020 * (l / 0.8 * 0.18 / 0.2);
    }
    }
}

dvec3 encodeOutput(const dvec3& lin, Output out, double exposure, bool sdrIn)
{
    dvec3 v = lin * exposure;
    switch (out) {
    case Output::HLG: return dvec3(hlgOetf(v.x * 0.2674), hlgOetf(v.y * 0.2674), hlgOetf(v.z * 0.2674));
    case Output::PQ: {
        auto f = [](double x) { return pqOetf(softClip(x * (26.0 / 0.18), 600, 1000)); };
        return dvec3(f(v.x), f(v.y), f(v.z));
    }
    case Output::Linear: return v;
    default: {
        dvec3 r = BT2020_TO_709 * v;
        if (sdrIn) {
            auto g = [](double x) { return bt709Oetf(std::clamp(x / 1.125, 0.0, 1.0)); };
            return dvec3(g(r.x), g(r.y), g(r.z));
        }
        auto f = [](double x) { return bt709Oetf(filmic(x * 0.8)); };
        return dvec3(f(r.x), f(r.y), f(r.z));
    }
    }
}

int inputCode(Input in)
{
    switch (in) {
    case Input::HLG: return 1;
    case Input::PQ: return 2;
    case Input::DLogMAvata: return 3;
    case Input::DLogMOsmo: return 4;
    case Input::Linear2020: return 5;
    default: return 0;
    }
}
int outputCode(Output out)
{
    switch (out) {
    case Output::HLG: return 1;
    case Output::PQ: return 2;
    case Output::Linear: return 3;
    default: return 0;
    }
}

static std::string f(double v)
{
    std::ostringstream s;
    s.precision(10);
    s << std::scientific << float(v);
    return s.str();
}
static std::string mat(const dmat3& m)
{
    // GLSL mat3 ist spaltenweise wie GLM
    std::ostringstream s;
    s << "mat3(";
    for (int c = 0; c < 3; ++c)
        for (int r = 0; r < 3; ++r) s << (c || r ? ", " : "") << f(m[c][r]);
    s << ")";
    return s.str();
}

std::string glsl()
{
    std::ostringstream s;
    s << "const mat3 BT2020_TO_709 = " << mat(BT2020_TO_709) << ";\n"
      << "const mat3 BT709_TO_2020 = " << mat(BT709_TO_2020) << ";\n"
      << "const mat3 N2020_AVATA = " << mat(N2020_AVATA) << ";\n"
      << "const mat3 N2020_OSMO = " << mat(N2020_OSMO) << ";\n";
    auto dl = [&](const char* name, const DLogM& c) {
        s << "float " << name << "(float code) {\n  float tmp = pow(2.0, " << f(c.scale) << " * code + " << f(c.yShift) << ") + " << f(c.xShift) << ";\n"
          << "  return (tmp < " << f(c.cut) << " ? tmp * " << f(c.slope) << " + " << f(c.intercept) << " : tmp * " << f(c.slope2) << ") * " << f(c.mid) << ";\n}\n";
    };
    dl("dlogmAvata", DLOGM_AVATA);
    dl("dlogmOsmo", DLOGM_OSMO);
    s << R"GLSL(
float hlgOetf(float e) { e = clamp(e, 0.0, 1.0); return e <= 1.0 / 12.0 ? sqrt(3.0 * e) : 0.17883277 * log(12.0 * e - 0.28466892) + 0.55991073; }
float hlgInv(float v) { v = clamp(v, 0.0, 1.0); return v <= 0.5 ? v * v / 3.0 : (exp((v - 0.55991073) / 0.17883277) + 0.28466892) / 12.0; }
float pqOetf(float nits) { float y = clamp(nits, 0.0, 10000.0) / 10000.0; float p = pow(y, 0.1593017578125); return pow((0.8359375 + 18.8515625 * p) / (1.0 + 18.6875 * p), 78.84375); }
float pqEotf(float v) { v = clamp(v, 0.0, 1.0); float p = pow(v, 1.0 / 78.84375); return pow(max(0.0, p - 0.8359375) / (18.8515625 - 18.6875 * p), 1.0 / 0.1593017578125) * 10000.0; }
float bt709Oetf(float l) { l = clamp(l, 0.0, 1.0); return l < 0.018 ? 4.5 * l : 1.099 * pow(l, 0.45) - 0.099; }
float bt709Eotf(float v) { v = clamp(v, 0.0, 1.0); return v < 0.081 ? v / 4.5 : pow((v + 0.099) / 1.099, 1.0 / 0.45); }
float softClip(float x, float knee, float mx) { if (x <= knee) return x; float r = mx - knee; return knee + r * (1.0 - exp(-(x - knee) / r)); }
float filmic(float x) { x = max(0.0, x); return min(1.0, (x * (2.51 * x + 0.03)) / (x * (2.43 * x + 0.59) + 0.14)); }
vec3 decodeInput(vec3 rgb, int mode) {
  if (mode == 3) return N2020_AVATA * vec3(dlogmAvata(rgb.r), dlogmAvata(rgb.g), dlogmAvata(rgb.b));
  if (mode == 4) return N2020_OSMO * vec3(dlogmOsmo(rgb.r), dlogmOsmo(rgb.g), dlogmOsmo(rgb.b));
  if (mode == 1) return vec3(hlgInv(rgb.r), hlgInv(rgb.g), hlgInv(rgb.b)) / 0.2674;
  if (mode == 2) return vec3(pqEotf(rgb.r), pqEotf(rgb.g), pqEotf(rgb.b)) * (0.18 / 26.0);
  if (mode == 5) return rgb;
  return BT709_TO_2020 * (vec3(bt709Eotf(rgb.r), bt709Eotf(rgb.g), bt709Eotf(rgb.b)) * (0.18 / 0.2 / 0.8));
}
// sdrIn: Quelle ist schon ein fertiges SDR-Bild (Rec.709) → bei SDR-Ausgabe ohne Tonwertkurve (1:1), nur Belichtung
vec3 encodeOutput(vec3 lin, int mode, float exposure, bool sdrIn) {
  vec3 v = lin * exposure;
  if (mode == 1) return vec3(hlgOetf(v.r * 0.2674), hlgOetf(v.g * 0.2674), hlgOetf(v.b * 0.2674));
  if (mode == 2) return vec3(pqOetf(softClip(v.r * (26.0 / 0.18), 600.0, 1000.0)), pqOetf(softClip(v.g * (26.0 / 0.18), 600.0, 1000.0)), pqOetf(softClip(v.b * (26.0 / 0.18), 600.0, 1000.0)));
  if (mode == 3) return v;
  vec3 r = BT2020_TO_709 * v;
  if (sdrIn) { r = clamp(r / 1.125, 0.0, 1.0); return vec3(bt709Oetf(r.r), bt709Oetf(r.g), bt709Oetf(r.b)); }
  return vec3(bt709Oetf(filmic(r.r * 0.8)), bt709Oetf(filmic(r.g * 0.8)), bt709Oetf(filmic(r.b * 0.8)));
}
)GLSL";
    return s.str();
}

bool readCube(const std::string& path, int& size, std::vector<float>& data, std::string* error)
{
    std::ifstream in(path);
    if (!in) {
        if (error) *error = "LUT-Datei nicht lesbar";
        return false;
    }
    size = 0;
    data.clear();
    std::string line;
    while (std::getline(in, line)) {
        auto p = line.find_first_not_of(" \t\r");
        if (p == std::string::npos) continue;
        line = line.substr(p);
        if (line[0] == '#' || line.rfind("TITLE", 0) == 0 || line.rfind("DOMAIN", 0) == 0) continue;
        if (line.rfind("LUT_3D_SIZE", 0) == 0) {
            size = std::atoi(line.c_str() + 11);
            data.reserve(size_t(size) * size * size * 3);
            continue;
        }
        if (line.rfind("LUT_1D_SIZE", 0) == 0) {
            if (error) *error = "1D-LUTs werden nicht unterstützt";
            return false;
        }
        std::istringstream ls(line);
        float r, g, b;
        if (ls >> r >> g >> b) {
            data.push_back(r);
            data.push_back(g);
            data.push_back(b);
        }
    }
    if (size < 2 || data.size() != size_t(size) * size * size * 3) {
        if (error) *error = "LUT unvollständig";
        return false;
    }
    return true;
}

Input guessInput(const std::string& trc, const std::string& source, const std::string& model, const std::string& hint)
{
    auto lower = [](std::string s) { for (auto& c : s) c = char(std::tolower(uint8_t(c))); return s; };
    std::string h = lower(hint), m = lower(model), t = lower(trc), src = lower(source);
    if (h.find("dlog") != std::string::npos || h.find("d-log") != std::string::npos || h.find("d_log") != std::string::npos)
        return m.find("avata") != std::string::npos ? Input::DLogMAvata : Input::DLogMOsmo;
    if (t == "arib-std-b67") return Input::HLG;
    if (t == "smpte2084") return Input::PQ;
    if (src == "dji" && (h.empty() || h.find("default") == std::string::npos)) return m.find("avata") != std::string::npos ? Input::DLogMAvata : Input::DLogMOsmo;
    return Input::SDR709;
}

} // namespace va::color
