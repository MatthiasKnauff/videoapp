// Farbe: Quellkodierungen (SDR Rec.709, HLG, PQ, DJI D-Log M) → szenenlineares
// Rec.2020 → Zielkodierung (SDR, HLG, PQ). CPU-Versionen für Tests/LUTs und
// GLSL-Text für den Renderer.
//
// D-Log M: Kurve und Matrix aus OpenOSV (Apache-2.0, Copyright 2026 The OpenOSV
// Contributors), include/osv/color/DlogM.h und Matrices.h.
#pragma once
#include "geom.h"
#include <array>
#include <string>
#include <vector>

namespace va::color {

enum class Input { SDR709, HLG, PQ, DLogMAvata, DLogMOsmo, Linear2020 };
enum class Output { SDR, HLG, PQ, Linear };

struct DLogM {
    double xShift, yShift, scale, slope, slope2, intercept, mid, cut;
};
const DLogM& dlogm(Input in);          // Avata/Osmo-Konstanten
dmat3 nativeTo2020(Input in);          // Kamera-Farbraum → Rec.2020 (linear)
extern const dmat3 BT2020_TO_709;
extern const dmat3 BT709_TO_2020;

double dlogmToLinear(double code, const DLogM& c);
double hlgOetf(double e);
double hlgInverse(double v);           // HLG-Signal → relatives Szenenlicht (0..1)
double pqOetf(double nits);
double pqEotf(double v);               // → nits
double bt709Oetf(double l);
double bt709Eotf(double v);
double filmic(double x);
double softClip(double x, double knee, double max);

/// Quellcode (0..1 je Kanal, RGB nach YUV-Wandlung) → szenenlinear Rec.2020 (18 % Grau = 0,18).
dvec3 decodeInput(const dvec3& rgb, Input in);
/// Szenenlinear Rec.2020 → Zielkodierung (0..1), exposure = Faktor (1 = Standard).
/// sdrIn: Quelle ist ein fertiges SDR-Bild → bei SDR-Ausgabe 1:1 (ohne Tonwertkurve).
dvec3 encodeOutput(const dvec3& lin2020, Output out, double exposure = 1.0, bool sdrIn = false);

/// GLSL-Code mit `vec3 decodeInput(vec3 rgb, int mode)` und `vec3 encodeOutput(vec3 lin, int mode, float exposure, bool sdrIn)`.
std::string glsl();
int inputCode(Input in);
int outputCode(Output out);

/// .cube-Datei lesen (3D-LUT); liefert Größe N und N³·3 Floats (Rot läuft am schnellsten).
bool readCube(const std::string& path, int& size, std::vector<float>& data, std::string* error = nullptr);
/// Quellprofil aus Datei-Informationen bestimmen.
Input guessInput(const std::string& colorTrc, const std::string& sourceHint, const std::string& modelName, const std::string& colorHint);

} // namespace va::color
