#include <cmath>
#include "rig.h"

namespace va {

Rig Rig::ideal(double size, double fovDeg)
{
    Rig r;
    r.source = RigSource::Ideal;
    r.model = "Unbekannt";
    r.note = "keine Kalibrierdaten – ideales Fischauge";
    RigLens a;
    a.track = 0;
    a.lens = Lens::ideal(size, fovDeg);
    RigLens b;
    b.track = 1;
    b.lens = Lens::ideal(size, fovDeg);
    b.rot = v360(180, 0, 0);
    r.lenses = { a, b };
    return r;
}

dmat3 Rig::worldToRig(const Adjust& a)
{
    dmat3 base = a.flat ? rotX(-90 * D2R) : dmat3(1.0); // Welt-oben → Rig-z (Objektiv 0 schaut nach oben)
    return base * v360(a.heading, a.levelPitch, a.levelRoll);
}

dmat3 Rig::worldToLens(int i, const Adjust& a, const dmat3& w2r) const
{
    dmat3 r = lenses[i].rot;
    if (i == 1) r = v360(a.rot2[0], a.rot2[1], a.rot2[2]) * r;
    return r * w2r;
}

Lens Rig::lens(int i, const Adjust& a) const
{
    Lens l = lenses[i].lens;
    double f = i < 2 ? a.fscale[i] : 1.0;
    if (std::abs(f - 1) > 1e-9) {
        if (l.model == LensModel::Poly) {
            for (auto& c : l.k) c *= f;
        } else {
            l.fx *= f;
            l.fy *= f;
        }
    }
    return l;
}

dvec3 Rig::axis(int i) const
{
    return glm::transpose(lenses[i].rot) * dvec3(0, 0, 1);
}

double Rig::axisAngleDeg() const
{
    dvec3 a = axis(0), b = axis(1);
    return std::acos(std::clamp(glm::dot(a, b), -1.0, 1.0)) * R2D;
}

} // namespace va
