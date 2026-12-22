// Stabilisierung: aus der Lage des Rigs über die Zeit (AttitudeTrack) die
// Drehung Rig ← Ansicht je Bild bestimmen.
//
//   R_rig←Ansicht(t) = R_rig←W(t) · Ry(h(t)) · v360(Blick yaw, pitch, roll)
//   h(t): Kurs des Rigs in der ebenen Welt – geglättet ("Richtung folgt"),
//         festgehalten ("Richtung fest"), ungeglättet ("nur Horizont").
#pragma once
#include "geom.h"
#include "imu.h"
#include "rig.h"
#include <vector>

namespace va {

enum class StabMode { Off, HorizonFollow, DirectionLock, HorizonOnly };

struct StabSettings {
    StabMode mode = StabMode::HorizonFollow;
    double smoothSec = 1.0;   // Glättung des Kurses (Sigma) bei HorizonFollow
};

/// Zuordnung Videozeit (s) → Kamerauhr (µs) als Stützstellen, linear interpoliert.
class FrameClock {
public:
    void add(double videoSec, double cameraUs) { pts_.emplace_back(videoSec, cameraUs); }
    bool empty() const { return pts_.empty(); }
    double toCamera(double videoSec) const;
    const std::vector<std::pair<double, double>>& points() const { return pts_; }

private:
    std::vector<std::pair<double, double>> pts_;
};

class Stabilizer {
public:
    Stabilizer(const AttitudeTrack* track, const FrameClock* clock, const Adjust& adj, StabSettings s);

    bool active() const { return s_.mode != StabMode::Off && track_ && !track_->empty() && clock_ && !clock_->empty(); }

    /// Kurs für die Bildzeiten (Videosekunden) vorbereiten (Glättung/Festhalten).
    void prepare(const std::vector<double>& frameTimesSec);

    /// Drehung Rig ← Ansicht für Bild i (nach prepare) bzw. ohne Stabilisierung.
    dmat3 rigFromView(size_t i, double yawDeg, double pitchDeg, double rollDeg) const;
    /// Dasselbe für eine beliebige Videozeit (ohne Glättung des Kurses: Kurs wird aus prepare interpoliert).
    dmat3 rigFromViewAt(double videoSec, double yawDeg, double pitchDeg, double rollDeg) const;

    double heading(size_t i) const { return i < headings_.size() ? headings_[i] : 0; }
    const std::vector<double>& headings() const { return headings_; }
    /// Rohkurs (rad) des Rigs zur Videozeit
    double rawHeading(double videoSec) const;

private:
    dvec3 forwardRig() const;
    const AttitudeTrack* track_;
    const FrameClock* clock_;
    Adjust adj_;
    StabSettings s_;
    std::vector<double> times_;
    std::vector<double> headings_;
};

/// Winkelfolge (rad) entfalten, sodass keine Sprünge > π bleiben.
void unwrapAngles(std::vector<double>& a);
/// Gauß-Glättung einer Folge mit Zeitstempeln (Sigma in Sekunden), Ränder gewichtet.
std::vector<double> gaussianSmooth(const std::vector<double>& t, const std::vector<double>& v, double sigma);

} // namespace va
