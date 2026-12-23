#include "track.h"
#include <algorithm>
#include <cmath>

namespace va::track {

static inline float px(const std::vector<uint8_t>& img, int w, int h, int x, int y)
{
    x = ((x % w) + w) % w;
    if (y < 0) y = -y;
    if (y >= h) y = 2 * h - 2 - y;
    y = std::clamp(y, 0, h - 1);
    return float(img[size_t(y) * size_t(w) + size_t(x)]);
}

// bilinear
static inline float pxf(const std::vector<uint8_t>& img, int w, int h, double x, double y)
{
    int x0 = int(std::floor(x)), y0 = int(std::floor(y));
    float fx = float(x - x0), fy = float(y - y0);
    float a = px(img, w, h, x0, y0), b = px(img, w, h, x0 + 1, y0), c = px(img, w, h, x0, y0 + 1), d = px(img, w, h, x0 + 1, y0 + 1);
    return (a * (1 - fx) + b * fx) * (1 - fy) + (c * (1 - fx) + d * fx) * fy;
}

Patch takePatch(const std::vector<uint8_t>& img, int w, int h, double x, double y, int size)
{
    Patch p;
    p.size = size;
    p.data.resize(size_t(size) * size);
    double mean = 0;
    for (int j = 0; j < size; ++j)
        for (int i = 0; i < size; ++i) {
            float v = pxf(img, w, h, x + i - size / 2.0 + 0.5, y + j - size / 2.0 + 0.5);
            p.data[size_t(j) * size + i] = v;
            mean += v;
        }
    mean /= double(p.data.size());
    for (float& v : p.data) v -= float(mean);
    return p;
}

bool match(const std::vector<uint8_t>& img, int w, int h, const Patch& p, double x0, double y0, int radius, double& x, double& y, double& score)
{
    int n = p.size;
    double pn = 0;
    for (float v : p.data) pn += double(v) * v;
    if (pn < 1e-6) return false;
    double best = -2;
    int bx = 0, by = 0;
    std::vector<float> win(size_t(n) * n);
    int cx = int(std::lround(x0)), cy = int(std::lround(y0));
    for (int dy = -radius; dy <= radius; ++dy)
        for (int dx = -radius; dx <= radius; ++dx) {
            // Fenster um (cx+dx, cy+dy), mittelwertfrei
            double mean = 0;
            for (int j = 0; j < n; ++j)
                for (int i = 0; i < n; ++i) {
                    float v = px(img, w, h, cx + dx + i - n / 2, cy + dy + j - n / 2);
                    win[size_t(j) * n + i] = v;
                    mean += v;
                }
            mean /= double(win.size());
            double num = 0, wn = 0;
            for (size_t k = 0; k < win.size(); ++k) {
                double v = win[k] - mean;
                num += v * p.data[k];
                wn += v * v;
            }
            double ncc = wn > 1e-6 ? num / std::sqrt(wn * pn) : -1;
            // leichte Bevorzugung kleiner Bewegungen
            ncc -= 0.0008 * (std::abs(dx) + std::abs(dy));
            if (ncc > best) {
                best = ncc;
                bx = dx;
                by = dy;
            }
        }
    x = cx + bx;
    y = cy + by;
    score = std::clamp(best, 0.0, 1.0);
    return best > 0.3;
}

void adapt(Patch& p, const std::vector<uint8_t>& img, int w, int h, double x, double y, double alpha)
{
    Patch q = takePatch(img, w, h, x, y, p.size);
    for (size_t k = 0; k < p.data.size(); ++k) p.data[k] = float(p.data[k] * (1 - alpha) + q.data[k] * alpha);
}

} // namespace va::track
