// Beat-Erkennung: Onset-Stärke aus dem Spektrum, Tempo per Autokorrelation, Beat-Folge per dynamischer
// Programmierung (nach Ellis 2007). Eingabe: Mono-Audio (float) mit Abtastrate.
#pragma once
#include <vector>

namespace va::beats {

struct Result {
    double bpm = 0;
    std::vector<double> beats;      // Beat-Zeiten (s)
    std::vector<float> onset;       // Onset-Stärke je Rahmen (zur Anzeige)
    double frameRate = 0;           // Rahmen je Sekunde der Onset-Kurve
};

/// mono: Abtastwerte, rate: Abtastrate (ideal 22050). Liefert Tempo und Beats.
Result analyze(const std::vector<float>& mono, int rate);

/// Onset-Stärke (Spektralfluss) – Hilfsfunktion, auch für Tests.
std::vector<float> onsetStrength(const std::vector<float>& mono, int rate, int hop, double* frameRate);

} // namespace va::beats
