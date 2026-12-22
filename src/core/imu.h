// Lagedaten: Orientierung des Rigs über die Zeit, aus DJI-Quaternionen oder
// aus Insta360-Roh-IMU (Komplementärfilter aus Drehrate + Schwerkraft).
//
// Welt-System W (eben): x rechts/Ost, y unten (Schwerkraft), z vorne/Nord.
// Gespeichert wird R_W←rig(t): Richtung im Rig → Richtung in der Welt.
#pragma once
#include "geom.h"
#include "dji.h"
#include "insta.h"
#include <vector>

namespace va {

struct Pose {
    double tUs = 0;   // Kamerauhr (µs)
    dquat q;          // Rig → Welt
};

class AttitudeTrack {
public:
    bool empty() const { return poses_.empty(); }
    size_t size() const { return poses_.size(); }
    double startUs() const { return poses_.empty() ? 0 : poses_.front().tUs; }
    double endUs() const { return poses_.empty() ? 0 : poses_.back().tUs; }
    const std::vector<Pose>& poses() const { return poses_; }

    /// Orientierung zur Zeit t (µs, Kamerauhr), zwischen Abtastungen interpoliert, außerhalb festgehalten.
    dquat at(double tUs) const;
    dmat3 matAt(double tUs) const { return quatToMat(at(tUs)); }

    void push(double tUs, const dquat& q) { poses_.push_back({ tUs, q }); }
    void clear() { poses_.clear(); }

    /// Aus DJI-Bildmetadaten: je Bild quatTsUs + i·(1e6/rate) für die i-te Abtastung.
    /// bodyToRig: Drehung IMU-Körper → Rig (Standard: Körper x = optische Achse des Masters).
    static AttitudeTrack fromDji(const std::vector<dji::Frame>& frames, double rateHz, const dmat3& bodyToRig = djiBodyToRig());
    /// Aus Insta360-Roh-IMU: Komplementärfilter; rawToRig ordnet die IMU-Achsen dem Rig zu.
    static AttitudeTrack fromInsta(const std::vector<insta::ImuSample>& samples, const dmat3& rawToRig = instaRawToRig());

    /// Standard-Zuordnungen (an echten Aufnahmen bestimmt; siehe Tests)
    static dmat3 djiBodyToRig();
    static dmat3 instaRawToRig();
    /// NED (x Nord, y Ost, z unten) → W (x Ost, y unten, z Nord)
    static dmat3 nedToWorld();

private:
    std::vector<Pose> poses_;
};

} // namespace va
