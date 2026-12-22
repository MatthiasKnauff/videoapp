// Diagnose: Stabilizer-Ausgabe für die Insta-Datei
#include <cstdio>
#include <QCoreApplication>
#include "engine/source.h"
#include "core/stabilize.h"
using namespace va;
int main(int argc, char** argv)
{
    QCoreApplication app(argc, argv);
    QString err;
    MediaItem m = engine::inspectFile(argv[1], &err);
    auto src = engine::loadSource(m, &err);
    std::printf("attitude %zu, clock %zu, flat %d, err %s\n", src->attitude.size(), src->clock.points().size(), int(m.adjust.flat), qPrintable(err));
    for (size_t i = 0; i < src->clock.points().size(); i += 60) std::printf("clock: video %.3f → cam %.0f\n", src->clock.points()[i].first, src->clock.points()[i].second);
    std::printf("track: %.0f … %.0f\n", src->attitude.startUs(), src->attitude.endUs());
    StabSettings ss; ss.mode = StabMode::HorizonFollow; ss.smoothSec = 1.0;
    Stabilizer st(&src->attitude, &src->clock, m.adjust, ss);
    std::vector<double> times; for (double t = 0.3; t <= 4.5; t += 1.0 / 30) times.push_back(t);
    st.prepare(times);
    for (size_t i = 0; i < times.size(); i += 15) {
        double t = times[i];
        dmat3 R = src->attitude.matAt(src->clock.toCamera(t));
        dvec3 upRig = glm::transpose(R) * dvec3(0, -1, 0);
        dmat3 M = st.rigFromViewAt(t, 0, 0, 0);
        dvec3 centerRig = M * dvec3(0, 0, 1);
        dvec3 centerW = R * centerRig;
        std::printf("t=%.2f cam=%.0f heading=%.1f° up_rig=(%+.2f %+.2f %+.2f) center_rig=(%+.2f %+.2f %+.2f) center_W=(%+.2f %+.2f %+.2f)\n", t, src->clock.toCamera(t), st.heading(i) * R2D, upRig.x, upRig.y, upRig.z, centerRig.x, centerRig.y, centerRig.z, centerW.x, centerW.y, centerW.z);
    }
    return 0;
}
