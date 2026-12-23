// Motivverfolgung auf dem Rundumbild (Graustufen, Breite W × Höhe H = W/2): normierte Kreuzkorrelation
// eines kleinen Ausschnitts, Suche in einem Fenster um die letzte Position, waagerecht zyklisch.
#pragma once
#include <cstdint>
#include <vector>

namespace va::track {

struct Patch {
    int size = 24;                  // Kantenlänge des Ausschnitts (Pixel)
    std::vector<float> data;        // size·size, mittelwertfrei
};

/// Ausschnitt um (x, y) aus dem Bild nehmen (zyklisch in x, gespiegelt in y)
Patch takePatch(const std::vector<uint8_t>& img, int w, int h, double x, double y, int size);

/// Beste Übereinstimmung des Ausschnitts im Fenster ±radius um (x0, y0); liefert Position (Subpixel) und Güte 0..1.
bool match(const std::vector<uint8_t>& img, int w, int h, const Patch& p, double x0, double y0, int radius, double& x, double& y, double& score);

/// Ausschnitt langsam an das aktuelle Bild anpassen (gegen Drehen/Beleuchtung); alpha 0..1
void adapt(Patch& p, const std::vector<uint8_t>& img, int w, int h, double x, double y, double alpha);

/// Pixel → Länge/Breite (Grad) auf dem Rundumbild
inline double lonDeg(double x, int w) { return (x + 0.5) / w * 360.0 - 180.0; }
inline double latDeg(double y, int h) { return 90.0 - (y + 0.5) / h * 180.0; }
inline double xOfLon(double lon, int w) { return (lon + 180.0) / 360.0 * w - 0.5; }
inline double yOfLat(double lat, int h) { return (90.0 - lat) / 180.0 * h - 0.5; }

} // namespace va::track
