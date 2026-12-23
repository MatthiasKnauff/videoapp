#include <cmath>
#include "lens.h"
#include <algorithm>
#include <sstream>
#include <iomanip>

namespace va {

Lens Lens::ideal(double size, double fovDeg)
{
    Lens l;
    l.model = LensModel::Ideal;
    l.fx = l.fy = size / (fovDeg * D2R);
    l.cx = l.cy = (size - 1) / 2;
    l.w = l.h = size;
    l.maxTheta = fovDeg / 2 * D2R;
    return l;
}

std::optional<Projected> Lens::project(const dvec3& d) const
{
    double r = std::hypot(d.x, d.y);
    double th = std::atan2(r, d.z);
    if (th > maxTheta) return std::nullopt;
    double xd, yd;
    switch (model) {
    case LensModel::Mei: {
        double n = glm::length(d);
        if (n < 1e-12) return std::nullopt;
        double den = d.z / n + xi;
        if (den <= 1e-6) return std::nullopt;
        double xs = d.x / n / den, ys = d.y / n / den;
        double r2 = xs * xs + ys * ys;
        double rad = 1 + r2 * (k[0] + r2 * (k[1] + r2 * k[2]));
        xd = xs * rad + 2 * p[0] * xs * ys + p[1] * (r2 + 2 * xs * xs);
        yd = ys * rad + p[0] * (r2 + 2 * ys * ys) + 2 * p[1] * xs * ys;
        break;
    }
    case LensModel::ThetaPoly: {
        double t2 = th * th;
        double td = th * (1 + t2 * (k[0] + t2 * (k[1] + t2 * (k[2] + t2 * (k[3] + t2 * k[4])))));
        double s = r > 1e-12 ? td / r : 0;
        double xs = d.x * s, ys = d.y * s, td2 = td * td;
        xd = xs + 2 * p[0] * xs * ys + p[1] * (td2 + 2 * xs * xs);
        yd = ys + p[0] * (td2 + 2 * ys * ys) + 2 * p[1] * xs * ys;
        break;
    }
    case LensModel::Poly: {
        double rr = th * (k[0] + th * (k[1] + th * (k[2] + th * (k[3] + th * k[4]))));
        double s = r > 1e-12 ? rr / r : 0;
        xd = d.x * s;
        yd = d.y * s;
        break;
    }
    default: {
        double s = r > 1e-12 ? th / r : 0;
        xd = d.x * s;
        yd = d.y * s;
    }
    }
    double u = fx * xd + cx;
    if (mirror) u = (w - 1) - u;
    return Projected { u, fy * yd + cy, th };
}

std::optional<double> Lens::radiusAt(double th) const
{
    Lens probe = *this;
    probe.maxTheta = PI;
    probe.mirror = false;
    auto p = probe.project(dvec3(std::sin(th), 0, std::cos(th)));
    if (!p) return std::nullopt;
    return p->u - cx;
}

double Lens::validity(double capDeg) const
{
    double edge = std::min({ cx, w - 1 - cx, cy, h - 1 - cy });
    double step = 0.05 * D2R;
    double prev = 0;
    for (double th = step; th <= capDeg * D2R; th += step) {
        auto rx = radiusAt(th);
        if (!rx || !std::isfinite(*rx) || *rx < prev) return th - step;
        double ry = *rx * (fy / fx);
        if (std::max(*rx, ry) >= edge) return th;
        prev = *rx;
    }
    return capDeg * D2R;
}

double Lens::insideMargin(double u, double v) const
{
    double d = std::min({ u, w - 1 - u, v, h - 1 - v });
    if (hasRim) d = std::min(d, rimR - std::hypot(u - rimCx, v - rimCy));
    return d;
}

Lens Lens::scaled(double f) const
{
    if (std::abs(f - 1) < 1e-12) return *this;
    Lens o = *this;
    o.cx = (cx + 0.5) * f - 0.5;
    o.cy = (cy + 0.5) * f - 0.5;
    o.w = std::round(w * f);
    o.h = std::round(h * f);
    if (model == LensModel::Poly) {
        for (auto& c : o.k) c *= f;
    } else {
        o.fx *= f;
        o.fy *= f;
    }
    if (hasRim) {
        o.rimCx = (rimCx + 0.5) * f - 0.5;
        o.rimCy = (rimCy + 0.5) * f - 0.5;
        o.rimR = rimR * f;
    }
    return o;
}

Lens Lens::cropped(double dx, double dy, double nw, double nh) const
{
    Lens o = *this;
    o.cx -= dx;
    o.cy -= dy;
    o.w = nw;
    o.h = nh;
    if (hasRim) {
        o.rimCx -= dx;
        o.rimCy -= dy;
    }
    return o;
}

static std::string fl(double v)
{
    if (!std::isfinite(v)) return "0.0";
    std::ostringstream s;
    s << std::setprecision(10) << std::scientific << float(v);
    return s.str();
}

std::string Lens::glsl(const std::string& name) const
{
    std::ostringstream o;
    o << "vec3 " << name << "(vec3 d) {\n"
      << "  float r = length(d.xy);\n  float th = atan(r, d.z);\n"
      << "  if (th > " << fl(maxTheta) << ") return vec3(-1.0);\n  float xd = 0.0; float yd = 0.0;\n";
    switch (model) {
    case LensModel::Mei:
        o << "  float n = length(d);\n  float den = d.z / n + " << fl(xi) << ";\n  if (den <= 1e-6) return vec3(-1.0);\n"
          << "  float xs = d.x / n / den; float ys = d.y / n / den;\n  float r2 = xs * xs + ys * ys;\n"
          << "  float rad = 1.0 + r2 * (" << fl(k[0]) << " + r2 * (" << fl(k[1]) << " + r2 * " << fl(k[2]) << "));\n"
          << "  xd = xs * rad + 2.0 * " << fl(p[0]) << " * xs * ys + " << fl(p[1]) << " * (r2 + 2.0 * xs * xs);\n"
          << "  yd = ys * rad + " << fl(p[0]) << " * (r2 + 2.0 * ys * ys) + 2.0 * " << fl(p[1]) << " * xs * ys;\n";
        break;
    case LensModel::ThetaPoly:
        o << "  float t2 = th * th;\n  float td = th * (1.0 + t2 * (" << fl(k[0]) << " + t2 * (" << fl(k[1]) << " + t2 * (" << fl(k[2])
          << " + t2 * (" << fl(k[3]) << " + t2 * " << fl(k[4]) << ")))));\n"
          << "  float s = r > 1e-12 ? td / r : 0.0;\n  float xs = d.x * s; float ys = d.y * s; float td2 = td * td;\n"
          << "  xd = xs + 2.0 * " << fl(p[0]) << " * xs * ys + " << fl(p[1]) << " * (td2 + 2.0 * xs * xs);\n"
          << "  yd = ys + " << fl(p[0]) << " * (td2 + 2.0 * ys * ys) + 2.0 * " << fl(p[1]) << " * xs * ys;\n";
        break;
    case LensModel::Poly:
        o << "  float rr = th * (" << fl(k[0]) << " + th * (" << fl(k[1]) << " + th * (" << fl(k[2]) << " + th * (" << fl(k[3]) << " + th * " << fl(k[4]) << "))));\n"
          << "  float s = r > 1e-12 ? rr / r : 0.0;\n  xd = d.x * s; yd = d.y * s;\n";
        break;
    default:
        o << "  float s = r > 1e-12 ? th / r : 0.0;\n  xd = d.x * s; yd = d.y * s;\n";
    }
    if (mirror)
        o << "  float u = " << fl(w - 1) << " - (" << fl(fx) << " * xd + " << fl(cx) << ");\n";
    else
        o << "  float u = " << fl(fx) << " * xd + " << fl(cx) << ";\n";
    o << "  return vec3(u, " << fl(fy) << " * yd + " << fl(cy) << ", th);\n}\n";
    return o.str();
}

std::string Lens::modelName() const
{
    switch (model) {
    case LensModel::ThetaPoly: return "DJI (θ-Polynom, 5 Terme + tangential)";
    case LensModel::Mei: return "Insta360 (Einheitskugel + Brown)";
    case LensModel::Poly: return "Insta360 (Radialpolynom)";
    default: return "ideales Fischauge";
    }
}

} // namespace va
