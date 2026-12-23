#include "beats.h"
#include <algorithm>
#include <cmath>
#include <complex>
#include <numeric>

namespace va::beats {

static const double kPi = 3.14159265358979323846;

// Radix-2-FFT (in place), n Zweierpotenz
static void fft(std::vector<std::complex<float>>& a)
{
    size_t n = a.size();
    for (size_t i = 1, j = 0; i < n; ++i) {
        size_t bit = n >> 1;
        for (; j & bit; bit >>= 1) j ^= bit;
        j ^= bit;
        if (i < j) std::swap(a[i], a[j]);
    }
    for (size_t len = 2; len <= n; len <<= 1) {
        float ang = float(-2 * kPi / double(len));
        std::complex<float> wlen(std::cos(ang), std::sin(ang));
        for (size_t i = 0; i < n; i += len) {
            std::complex<float> w(1, 0);
            for (size_t j = 0; j < len / 2; ++j) {
                std::complex<float> u = a[i + j], v = a[i + j + len / 2] * w;
                a[i + j] = u + v;
                a[i + j + len / 2] = u - v;
                w *= wlen;
            }
        }
    }
}

std::vector<float> onsetStrength(const std::vector<float>& mono, int rate, int hop, double* frameRate)
{
    const int N = 1024;
    if (frameRate) *frameRate = double(rate) / hop;
    if (int(mono.size()) < N) return {};
    // 40 logarithmisch verteilte Bänder zwischen 30 Hz und rate/2
    const int B = 40;
    std::vector<int> edges(B + 1);
    double fLo = 30, fHi = rate / 2.0;
    for (int b = 0; b <= B; ++b) {
        double f = fLo * std::pow(fHi / fLo, double(b) / B);
        edges[size_t(b)] = std::clamp(int(f * N / rate), 1, N / 2 - 1);
    }
    std::vector<float> win(N);
    for (int i = 0; i < N; ++i) win[size_t(i)] = float(0.5 - 0.5 * std::cos(2 * kPi * i / (N - 1)));
    std::vector<float> prev(B, 0.f), flux;
    std::vector<std::complex<float>> buf(N);
    size_t frames = (mono.size() - N) / size_t(hop) + 1;
    flux.reserve(frames);
    for (size_t f = 0; f < frames; ++f) {
        size_t off = f * size_t(hop);
        for (int i = 0; i < N; ++i) buf[size_t(i)] = std::complex<float>(mono[off + size_t(i)] * win[size_t(i)], 0.f);
        fft(buf);
        float sum = 0;
        for (int b = 0; b < B; ++b) {
            float e = 0;
            for (int k = edges[size_t(b)]; k < std::max(edges[size_t(b)] + 1, edges[size_t(b) + 1]); ++k) e += std::norm(buf[size_t(k)]);
            float l = std::log1p(1000.f * e);
            float d = l - prev[size_t(b)];
            if (d > 0) sum += d;
            prev[size_t(b)] = l;
        }
        flux.push_back(sum);
    }
    // gleitenden Mittelwert abziehen (lokale Normierung) und glätten
    std::vector<float> out(flux.size());
    int w = int(0.5 * rate / hop); // ±0,5 s
    for (size_t i = 0; i < flux.size(); ++i) {
        size_t a = i > size_t(w) ? i - size_t(w) : 0, b = std::min(flux.size(), i + size_t(w) + 1);
        float m = std::accumulate(flux.begin() + long(a), flux.begin() + long(b), 0.f) / float(b - a);
        out[i] = std::max(0.f, flux[i] - m);
    }
    std::vector<float> sm(out.size());
    for (size_t i = 0; i < out.size(); ++i) {
        float acc = 0, ws = 0;
        for (int d = -2; d <= 2; ++d) {
            long j = long(i) + d;
            if (j < 0 || j >= long(out.size())) continue;
            float wt = std::exp(-0.5f * d * d);
            acc += wt * out[size_t(j)];
            ws += wt;
        }
        sm[i] = acc / ws;
    }
    return sm;
}

Result analyze(const std::vector<float>& mono, int rate)
{
    Result r;
    const int hop = rate / 86 > 0 ? rate / 86 : 256; // ≈ 86 Rahmen/s
    double fr = 0;
    std::vector<float> o = onsetStrength(mono, rate, hop, &fr);
    r.onset = o;
    r.frameRate = fr;
    if (o.size() < size_t(fr * 4)) return r;
    // Tempo: Autokorrelation über 60–200 BPM, Vorliebe um 120 BPM
    int lagMin = int(fr * 60 / 200), lagMax = int(fr * 60 / 60);
    double best = -1;
    int bestLag = int(fr * 0.5);
    for (int lag = lagMin; lag <= lagMax; ++lag) {
        double acc = 0;
        for (size_t i = size_t(lag); i < o.size(); ++i) acc += double(o[i]) * o[i - size_t(lag)];
        acc /= double(o.size() - size_t(lag));
        double bpm = 60.0 * fr / lag;
        double prior = std::exp(-0.5 * std::pow(std::log2(bpm / 120.0) / 0.9, 2));
        double v = acc * prior;
        if (v > best) {
            best = v;
            bestLag = lag;
        }
    }
    // Lag verfeinern (parabolisch) → Periode in Rahmen
    double period = bestLag;
    r.bpm = 60.0 * fr / period;
    // Beat-Folge: dynamische Programmierung (Ellis): Score(t) = O(t) + max_τ (Score(t−τ) − α·(log(τ/period))²)
    const double alpha = 400.0;
    size_t n = o.size();
    std::vector<double> score(n, 0.0);
    std::vector<long> back(n, -1);
    int tLo = int(std::lround(period * 0.5)), tHi = int(std::lround(period * 2.0));
    // Onset auf Mittelwert 1 normieren
    double mean = std::accumulate(o.begin(), o.end(), 0.0) / double(n);
    if (mean <= 1e-9) return r;
    for (size_t t = 0; t < n; ++t) {
        double bestS = 0;
        long bi = -1;
        for (int tau = tLo; tau <= tHi; ++tau) {
            long p = long(t) - tau;
            if (p < 0) break;
            double pen = std::log(double(tau) / period);
            double s = score[size_t(p)] - alpha * pen * pen;
            if (bi < 0 || s > bestS) {
                bestS = s;
                bi = p;
            }
        }
        score[t] = double(o[t]) / mean + (bi >= 0 ? bestS : 0.0);
        back[t] = bi;
    }
    // bester Endpunkt im letzten Takt
    size_t endT = n - 1;
    for (size_t t = n > size_t(tHi) ? n - size_t(tHi) : 0; t < n; ++t)
        if (score[t] > score[endT]) endT = t;
    std::vector<double> beats;
    // Rahmenzeit = Fenstermitte (Fenster 1024 Abtastwerte)
    const double center = 512.0 / (fr * hop);
    for (long t = long(endT); t >= 0; t = back[size_t(t)]) {
        beats.push_back(double(t) / fr + center);
        if (back[size_t(t)] < 0) break;
    }
    std::reverse(beats.begin(), beats.end());
    // Tempo aus den gefundenen Beats (Median der Abstände) – genauer als der Lag
    if (beats.size() > 4) {
        std::vector<double> d;
        for (size_t i = 1; i < beats.size(); ++i) d.push_back(beats[i] - beats[i - 1]);
        std::nth_element(d.begin(), d.begin() + long(d.size() / 2), d.end());
        double med = d[d.size() / 2];
        if (med > 0) r.bpm = 60.0 / med;
    }
    r.beats = beats;
    return r;
}

} // namespace va::beats
