#include <cmath>
#include "imu.h"
#include <algorithm>

namespace va {

dquat AttitudeTrack::at(double tUs) const
{
    if (poses_.empty()) return dquat(1, 0, 0, 0);
    if (tUs <= poses_.front().tUs) return poses_.front().q;
    if (tUs >= poses_.back().tUs) return poses_.back().q;
    auto it = std::lower_bound(poses_.begin(), poses_.end(), tUs, [](const Pose& p, double t) { return p.tUs < t; });
    const Pose& b = *it;
    const Pose& a = *(it - 1);
    double span = b.tUs - a.tUs;
    double f = span > 0 ? (tUs - a.tUs) / span : 0;
    return glm::normalize(glm::slerp(a.q, b.q, f));
}

dmat3 AttitudeTrack::nedToWorld()
{
    // W = (Ost, unten, Nord) = (ned.y, ned.z, ned.x)
    return dmat3(dvec3(0, 0, 1), dvec3(1, 0, 0), dvec3(0, 1, 0));
}

dmat3 AttitudeTrack::djiBodyToRig()
{
    // Körper x = optische Achse des Masters (rig z), y = Bild rechts (rig x), z = Bild unten (rig y)
    // Spalten: Bild von body x, body y, body z
    return dmat3(dvec3(0, 0, 1), dvec3(1, 0, 0), dvec3(0, 1, 0));
}

dmat3 AttitudeTrack::instaRawToRig()
{
    // Rig = (−z_raw, x_raw, −y_raw): raw y zeigt entgegen der Achse von Objektiv 0, raw x (Kamera-Oberseite)
    // ist im Bild von Objektiv 0 "unten", raw z ist im Bild "links". Spalten = Bild von raw x, raw y, raw z.
    // An der X4-Aufnahme geprüft (Baumstämme stehen im stabilisierten Bild senkrecht).
    return dmat3(dvec3(0, 1, 0), dvec3(0, 0, -1), dvec3(-1, 0, 0));
}

AttitudeTrack AttitudeTrack::fromDji(const std::vector<dji::Frame>& frames, double rateHz, const dmat3& bodyToRig)
{
    AttitudeTrack t;
    dmat3 P = nedToWorld();
    dmat3 rigToBody = glm::transpose(bodyToRig);
    double stepUs = rateHz > 0 ? 1e6 / rateHz : 0;
    double lastT = -1;
    for (const auto& f : frames) {
        if (f.quats.empty()) continue;
        double t0 = f.quatTsUs ? double(*f.quatTsUs) : double(f.tsUs);
        double step = stepUs;
        if (step <= 0) step = 20000.0 / double(f.quats.size());
        for (size_t i = 0; i < f.quats.size(); ++i) {
            double tu = t0 + double(i) * step;
            if (tu <= lastT) continue;
            // R_W←rig = P · R_NED←body · R_body←rig
            dmat3 R = P * quatToMat(f.quats[i]) * rigToBody;
            t.push(tu, matToQuat(R));
            lastT = tu;
        }
    }
    return t;
}

AttitudeTrack AttitudeTrack::fromInsta(const std::vector<insta::ImuSample>& samples, const dmat3& rawToRig)
{
    AttitudeTrack t;
    if (samples.size() < 2) return t;
    // Anfangslage: Schwerkraft aus den ersten 250 ms (ruhigste Annahme), Richtung "vorne" = Projektion der Rig-z-Achse
    size_t n0 = 0;
    dvec3 accSum(0.0);
    for (; n0 < samples.size() && samples[n0].tUs - samples[0].tUs < 250000; ++n0) accSum += rawToRig * samples[n0].acc;
    dvec3 upRig = glm::length(accSum) > 1e-6 ? glm::normalize(accSum) : dvec3(0, -1, 0);
    // R_W←rig: rig-"oben" (gemessen) soll auf W-oben (0,−1,0) fallen, Heading 0
    dmat3 R = rotBetween(upRig, dvec3(0, -1, 0));
    {
        // Heading so drehen, dass die Rig-Achse, die am ehesten waagerecht ist (z oder −y), nach vorne zeigt
        dvec3 fw = R * dvec3(0, 0, 1);
        if (std::abs(fw.y) > 0.7) fw = R * dvec3(0, -1, 0);
        double h = std::atan2(fw.x, fw.z);
        R = rotY(-h) * R;
    }
    const double tau = 2.0; // s Zeitkonstante der Schwerkraftkorrektur
    for (size_t i = 0; i + 1 < samples.size(); ++i) {
        const auto& s = samples[i];
        const auto& nx = samples[i + 1];
        double dt = double(nx.tUs - s.tUs) * 1e-6;
        if (dt <= 0 || dt > 0.1) {
            t.push(double(s.tUs), matToQuat(R));
            continue;
        }
        dvec3 w = rawToRig * (s.gyro * D2R);  // rad/s im Rig
        R = R * expRot(w * dt);               // Drehung im Rig-System rechts anmultiplizieren
        dvec3 a = rawToRig * nx.acc;
        double mag = glm::length(a);
        if (std::abs(mag - 1.0) < 0.15) {
            dvec3 measUp = R * (a / mag);          // gemessenes "oben" in W
            dvec3 trueUp(0, -1, 0);
            double ang = std::acos(std::clamp(glm::dot(measUp, trueUp), -1.0, 1.0));
            if (ang < 20 * D2R) {
                double alpha = dt / tau;
                dvec3 axis = glm::cross(measUp, trueUp);
                if (glm::length(axis) > 1e-9) R = expRot(glm::normalize(axis) * (ang * alpha)) * R;
            }
        }
        // Re-Orthonormalisieren über Quaternion
        dquat q = matToQuat(R);
        R = quatToMat(q);
        t.push(double(nx.tUs), q);
    }
    return t;
}

} // namespace va
