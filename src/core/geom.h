// Drehungen (double) auf Basis von GLM.
// Koordinaten wie im FFmpeg-Filter v360: x rechts, y unten, z vorne (optische Achse).
// Matrizen wirken auf Spaltenvektoren: R * v. GLM: m[spalte][zeile].
#pragma once
#define GLM_ENABLE_EXPERIMENTAL
#include <glm/glm.hpp>
#include <glm/gtc/quaternion.hpp>
#include <glm/gtx/quaternion.hpp>
#include <cmath>
#include <tuple>
#include <algorithm>

namespace va {

using glm::dmat3;
using glm::dquat;
using glm::dvec3;
using glm::dvec2;

constexpr double PI = 3.14159265358979323846;
constexpr double D2R = PI / 180.0;
constexpr double R2D = 180.0 / PI;

inline dmat3 rotX(double a) { double s = std::sin(a), c = std::cos(a); return dmat3(dvec3(1, 0, 0), dvec3(0, c, s), dvec3(0, -s, c)); }
inline dmat3 rotY(double a) { double s = std::sin(a), c = std::cos(a); return dmat3(dvec3(c, 0, -s), dvec3(0, 1, 0), dvec3(s, 0, c)); }
inline dmat3 rotZ(double a) { double s = std::sin(a), c = std::cos(a); return dmat3(dvec3(c, s, 0), dvec3(-s, c, 0), dvec3(0, 0, 1)); }

/// Drehung wie im FFmpeg-Filter v360 (Grad): R = Ry(yaw)·Rx(pitch)·Rz(roll).
inline dmat3 v360(double yawDeg, double pitchDeg, double rollDeg)
{
    return rotY(yawDeg * D2R) * rotX(pitchDeg * D2R) * rotZ(rollDeg * D2R);
}

/// Winkel (Grad, v360-Konvention) aus einer Matrix: (yaw, pitch, roll).
inline std::tuple<double, double, double> toV360(const dmat3& r)
{
    auto m = [&](int i, int j) { return r[j][i]; };
    double sp = std::clamp(-m(1, 2), -1.0, 1.0);
    double pitch = std::asin(sp) * R2D;
    if (std::abs(sp) > 0.999999) return { std::atan2(m(0, 1) * sp, m(0, 0)) * R2D, pitch, 0.0 };
    return { std::atan2(m(0, 2), m(2, 2)) * R2D, pitch, std::atan2(m(1, 0), m(1, 1)) * R2D };
}

/// Quaternion aus (w, x, y, z) wie in Kameradateien.
inline dquat quatWXYZ(double w, double x, double y, double z) { return glm::normalize(dquat(w, x, y, z)); }

inline dmat3 quatToMat(const dquat& q) { return glm::mat3_cast(glm::normalize(q)); }
inline dquat matToQuat(const dmat3& m) { return glm::normalize(glm::quat_cast(m)); }

/// Drehwinkel (rad) zwischen zwei Drehungen.
inline double angleBetween(const dmat3& a, const dmat3& b)
{
    dquat qa = matToQuat(a), qb = matToQuat(b);
    double d = std::abs(glm::dot(qa, qb));
    return 2.0 * std::acos(std::min(1.0, d));
}

/// Drehvektor (rad·Achse) → Matrix (Rodrigues).
inline dmat3 expRot(const dvec3& v)
{
    double a = glm::length(v);
    if (a < 1e-12) return dmat3(1.0);
    return glm::mat3_cast(glm::angleAxis(a, v / a));
}

/// Matrix → Drehvektor (rad·Achse).
inline dvec3 logRot(const dmat3& r)
{
    dquat q = matToQuat(r);
    if (q.w < 0) q = -q;
    double s = std::sqrt(std::max(0.0, 1.0 - q.w * q.w));
    if (s < 1e-9) return dvec3(0.0);
    double ang = 2.0 * std::acos(std::clamp(q.w, -1.0, 1.0));
    return dvec3(q.x, q.y, q.z) / s * ang;
}

/// Kleinste Drehung, die a auf b dreht.
inline dmat3 rotBetween(dvec3 a, dvec3 b)
{
    a = glm::normalize(a);
    b = glm::normalize(b);
    double d = glm::dot(a, b);
    if (d < -0.999999) {
        dvec3 ax = std::abs(a.x) < 0.9 ? glm::cross(a, dvec3(1, 0, 0)) : glm::cross(a, dvec3(0, 1, 0));
        return glm::mat3_cast(glm::angleAxis(PI, glm::normalize(ax)));
    }
    dvec3 c = glm::cross(a, b);
    double s = std::sqrt((1.0 + d) * 2.0);
    return glm::mat3_cast(glm::normalize(dquat(s / 2.0, c.x / s, c.y / s, c.z / s)));
}

/// Richtung aus Azimut (um y, 0 = vorne, + = rechts) und Elevation (+ = oben), rad.
inline dvec3 dirFromAngles(double azimuth, double elevation)
{
    double sa = std::sin(azimuth), ca = std::cos(azimuth), se = std::sin(elevation), ce = std::cos(elevation);
    return dvec3(sa * ce, -se, ca * ce);
}

} // namespace va
