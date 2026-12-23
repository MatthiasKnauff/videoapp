#include <cmath>
#include "stabilize.h"
#include <algorithm>

namespace va {

double FrameClock::toCamera(double v) const
{
    if (pts_.empty()) return v * 1e6;
    if (pts_.size() == 1 || v <= pts_.front().first) {
        // lineare Fortsetzung mit 1:1-Takt
        return pts_.front().second + (v - pts_.front().first) * 1e6;
    }
    if (v >= pts_.back().first) return pts_.back().second + (v - pts_.back().first) * 1e6;
    auto it = std::lower_bound(pts_.begin(), pts_.end(), v, [](const std::pair<double, double>& p, double x) { return p.first < x; });
    const auto& b = *it;
    const auto& a = *(it - 1);
    double f = (b.first - a.first) > 0 ? (v - a.first) / (b.first - a.first) : 0;
    return a.second + (b.second - a.second) * f;
}

void unwrapAngles(std::vector<double>& a)
{
    for (size_t i = 1; i < a.size(); ++i) {
        double d = a[i] - a[i - 1];
        while (d > PI) { a[i] -= 2 * PI; d -= 2 * PI; }
        while (d < -PI) { a[i] += 2 * PI; d += 2 * PI; }
    }
}

std::vector<double> gaussianSmooth(const std::vector<double>& t, const std::vector<double>& v, double sigma)
{
    std::vector<double> out(v.size());
    if (sigma <= 0) return v;
    double w3 = 3 * sigma;
    for (size_t i = 0; i < v.size(); ++i) {
        double acc = 0, wsum = 0;
        for (size_t j = 0; j < v.size(); ++j) {
            double d = t[j] - t[i];
            if (std::abs(d) > w3) continue;
            double w = std::exp(-0.5 * d * d / (sigma * sigma));
            acc += w * v[j];
            wsum += w;
        }
        out[i] = wsum > 0 ? acc / wsum : v[i];
    }
    return out;
}

Stabilizer::Stabilizer(const AttitudeTrack* track, const FrameClock* clock, const Adjust& adj, StabSettings s)
    : track_(track), clock_(clock), adj_(adj), s_(s)
{
}

dvec3 Stabilizer::forwardRig() const
{
    return glm::transpose(Rig::worldToRig(adj_)) * dvec3(0, 0, 1);
}

double Stabilizer::rawHeading(double videoSec) const
{
    if (!track_ || track_->empty() || !clock_) return 0;
    dmat3 R = track_->matAt(clock_->toCamera(videoSec));
    dvec3 f = R * forwardRig();
    if (std::hypot(f.x, f.z) < 1e-6) return 0;
    return std::atan2(f.x, f.z);
}

void Stabilizer::prepare(const std::vector<double>& frameTimesSec)
{
    times_ = frameTimesSec;
    headings_.assign(times_.size(), 0.0);
    if (!active()) return;
    for (size_t i = 0; i < times_.size(); ++i) headings_[i] = rawHeading(times_[i]);
    unwrapAngles(headings_);
    switch (s_.mode) {
    case StabMode::HorizonFollow: headings_ = gaussianSmooth(times_, headings_, s_.smoothSec); break;
    case StabMode::DirectionLock: {
        double h0 = headings_.empty() ? 0 : headings_.front();
        std::fill(headings_.begin(), headings_.end(), h0);
        break;
    }
    default: break; // HorizonOnly: Rohkurs
    }
}

dmat3 Stabilizer::rigFromView(size_t i, double yawDeg, double pitchDeg, double rollDeg) const
{
    if (!active() || i >= times_.size()) return Rig::worldToRig(adj_) * v360(yawDeg, pitchDeg, rollDeg);
    dmat3 R = track_->matAt(clock_->toCamera(times_[i]));
    return glm::transpose(R) * rotY(headings_[i]) * v360(yawDeg, pitchDeg, rollDeg);
}

dmat3 Stabilizer::rigFromViewAt(double videoSec, double yawDeg, double pitchDeg, double rollDeg) const
{
    if (!active()) return Rig::worldToRig(adj_) * v360(yawDeg, pitchDeg, rollDeg);
    double h;
    if (times_.empty()) {
        h = rawHeading(videoSec);
    } else if (videoSec <= times_.front()) {
        h = headings_.front();
    } else if (videoSec >= times_.back()) {
        h = headings_.back();
    } else {
        auto it = std::lower_bound(times_.begin(), times_.end(), videoSec);
        size_t k = size_t(it - times_.begin());
        double f = (times_[k] - times_[k - 1]) > 0 ? (videoSec - times_[k - 1]) / (times_[k] - times_[k - 1]) : 0;
        h = headings_[k - 1] + (headings_[k] - headings_[k - 1]) * f;
    }
    dmat3 R = track_->matAt(clock_->toCamera(videoSec));
    return glm::transpose(R) * rotY(h) * v360(yawDeg, pitchDeg, rollDeg);
}

} // namespace va
