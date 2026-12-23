// Kamera-Rig: zwei Objektive mit Linsenmodell und Lage im Rig-System
// (x rechts, y unten, z vorne = Master-Objektiv).
#pragma once
#include "geom.h"
#include "lens.h"
#include <optional>
#include <string>
#include <vector>

namespace va {

enum class RigSource { Dji, Insta, Ideal };

struct RigLens {
    int track = 0;                      // Videospur dieses Objektivs
    Lens lens;
    dmat3 rot = dmat3(1.0);             // Rig → Objektiv
    std::vector<dvec2> occlusion;       // Verdeckung (Gehäuse) in Spur-Pixeln
    std::optional<dquat> camImuQ;       // Extrinsik Kamera↔IMU wie gespeichert
};

/// Vom Nutzer einstellbare Feinkorrektur und Ausrichtung (im Projekt gespeichert).
struct Adjust {
    std::array<double, 3> rot2 { 0, 0, 0 };   // Restdrehung Objektiv 2 (Grad yaw/pitch/roll)
    std::array<double, 2> fscale { 1, 1 };    // Brennweitenfaktor je Objektiv
    std::array<double, 2> gain { 1, 1 };      // Helligkeitsfaktor je Objektiv
    bool flat = false;                         // Kamera lag flach (Objektive oben/unten), ohne Lagedaten
    double heading = 0, levelPitch = 0, levelRoll = 0; // "vorne" und Horizont ohne Lagedaten
    double blendDeg = 2;                       // halbe Breite der Überblendung an der Naht (Feinstruktur)
    double blendWideDeg = 15;                  // halbe Breite der Überblendung der Grobstruktur (Zwei-Band)
    bool seamGain = true;                      // Belichtungsangleich an der Naht (je Azimut, aus der Überlappung gemessen)
    bool seamCut = true;                       // Naht je Bild dorthin legen, wo beide Objektive übereinstimmen (Parallaxe)
    bool seamFlow = true;                      // Parallaxe-Ausgleich: beide Objektive an der Naht aufeinander zu verschieben
    int rollingDir = 1;                        // Rolling-Shutter-Ausgleich: +1 oberste Zeile zuerst, −1 unterste zuerst, 0 aus
    bool rollingFlip2 = false;                 // zweiter Sensor gegenläufig (um 180° gedreht verbaut)
    double stickConeDeg = 0;                   // Selfie-Stick ausblenden: Kegel (halber Öffnungswinkel) um stickDir, 0 = aus
    std::array<double, 3> stickDir { 0, 1, 0 }; // Richtung des Sticks im Rig-System (Insta360: Kameraunterseite = +y im Bild von Objektiv 0)
};

struct Rig {
    RigSource source = RigSource::Ideal;
    std::string model;
    std::string note;
    std::vector<RigLens> lenses;   // 0 = Master (vorne/oben), 1 = zweites Objektiv

    static Rig ideal(double size, double fovDeg);

    /// Welt → Rig für die Ausrichtung ohne Lagedaten.
    static dmat3 worldToRig(const Adjust& a);
    /// Welt → Objektiv i inkl. Feinkorrektur.
    dmat3 worldToLens(int i, const Adjust& a, const dmat3& worldToRig) const;
    /// Linsenmodell i mit Brennweitenfaktor.
    Lens lens(int i, const Adjust& a) const;
    /// Optische Achse des Objektivs i im Rig.
    dvec3 axis(int i) const;
    /// Winkel zwischen den optischen Achsen (Grad), bei zwei Objektiven ≈ 180.
    double axisAngleDeg() const;
};

} // namespace va
