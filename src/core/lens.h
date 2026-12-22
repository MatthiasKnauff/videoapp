// Linsenmodelle: Richtung im Objektivsystem (x rechts, y unten, z = optische
// Achse) → Bildpunkt (Pixel der Videospur).
//
//   ThetaPoly – DJI: r = f·θ·(1 + k1θ² + … + k5θ¹⁰) plus tangentiale Terme p1/p2
//   Mei       – Insta360 (offset_v3): Einheitskugel-Modell (ξ) mit Brown-Verzeichnung
//   Poly      – Insta360 (offset_v2): r = p0θ + p1θ² + p2θ³ + p3θ⁴ (Pixel)
//   Ideal     – ideales Fischauge (Radius ∝ Winkel)
#pragma once
#include "geom.h"
#include <array>
#include <optional>
#include <string>

namespace va {

enum class LensModel { Ideal, ThetaPoly, Mei, Poly };

struct Projected {
    double u, v, theta;
};

struct Lens {
    LensModel model = LensModel::Ideal;
    double fx = 1, fy = 1, cx = 0, cy = 0;
    std::array<double, 5> k { 0, 0, 0, 0, 0 }; // ThetaPoly k1..k5; Mei k1 k2 k3; Poly p0..p4
    std::array<double, 2> p { 0, 0 };          // tangential (ThetaPoly, Mei)
    double xi = 0;
    double w = 1, h = 1;                       // Bildgröße der Spur
    double maxTheta = 100 * D2R;               // größter modellierter Winkel (rad)
    bool mirror = false;                       // Bild horizontal gespiegelt (Insta360-Flag)
    bool hasRim = false;                       // optionaler Bildkreis
    double rimCx = 0, rimCy = 0, rimR = 0;

    static Lens ideal(double size, double fovDeg);

    /// Richtung → (u, v, θ); nullopt außerhalb des modellierten Bereichs.
    std::optional<Projected> project(const dvec3& d) const;
    /// Radius (Pixel) eines Winkels θ entlang der x-Achse.
    std::optional<double> radiusAt(double th) const;
    /// Größter Winkel, bei dem in jeder Richtung ein Bildpunkt getroffen wird
    /// (Rand der Spur bzw. Umkehrpunkt der Verzeichnung), höchstens capDeg.
    double validity(double capDeg) const;
    /// Abstand zum Rand des nutzbaren Bereichs in Pixeln (> 0 = innen).
    double insideMargin(double u, double v) const;
    /// Modell auf eine um Faktor f skalierte Bildgröße (Pixelmitten bleiben).
    Lens scaled(double f) const;
    /// Ausschnitt: Ursprung um (dx, dy) verschoben, neue Größe (w, h).
    Lens cropped(double dx, double dy, double w, double h) const;
    /// GLSL-Funktion `vec3 NAME(vec3 d)` → (u, v, θ); θ < 0 = ungültig.
    std::string glsl(const std::string& name) const;
    std::string modelName() const;
};

} // namespace va
