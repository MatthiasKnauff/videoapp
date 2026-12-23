// Tests des Kerns: Protobuf, Geometrie, Linsenmodelle, DJI- und Insta360-Parser.
#include <cmath>
#include <QtTest>
#include <QJsonDocument>
#include "core/beats.h"
#include "core/project.h"
#include <QFile>
#include "core/pb.h"
#include "core/geom.h"
#include "core/lens.h"
#include "core/dji.h"
#include "core/insta.h"
#include "core/imu.h"
#include "core/stabilize.h"

using namespace va;

static std::vector<uint8_t> fixture(const char* name)
{
    QFile f(QString(VA_FIXTURES) + "/" + name);
    if (!f.open(QIODevice::ReadOnly)) return {};
    QByteArray b = f.readAll();
    return std::vector<uint8_t>(b.begin(), b.end());
}

class TestCore : public QObject {
    Q_OBJECT
private slots:
    void pbMixed()
    {
        std::vector<uint8_t> b { 0x08, 0xAC, 0x02, 0x12, 0x02, 'a', 'b', 0x1D };
        float f = 1.5f;
        uint8_t fb[4];
        memcpy(fb, &f, 4);
        b.insert(b.end(), fb, fb + 4);
        pb::Msg m(b.data(), b.size());
        QCOMPARE(m.u64(1).value(), 300ull);
        QCOMPARE(m.str(2).value(), std::string("ab"));
        QCOMPARE(m.f64(3).value(), 1.5);
    }

    void geomV360Roundtrip()
    {
        dmat3 r = v360(33, -12, 7.5);
        auto [y, p, ro] = toV360(r);
        QVERIFY(std::abs(y - 33) < 1e-9 && std::abs(p + 12) < 1e-9 && std::abs(ro - 7.5) < 1e-9);
        dvec3 v = rotY(90 * D2R) * dvec3(0, 0, 1);
        QVERIFY(glm::length(v - dvec3(1, 0, 0)) < 1e-12);
        v = rotX(90 * D2R) * dvec3(0, 1, 0);
        QVERIFY(glm::length(v - dvec3(0, 0, 1)) < 1e-12);
        dvec3 w(0.3, -0.2, 0.5);
        QVERIFY(glm::length(logRot(expRot(w)) - w) < 1e-9);
    }

    void lensIdeal()
    {
        Lens l = Lens::ideal(3840, 200);
        auto c = l.project(dvec3(0, 0, 1));
        QVERIFY(c && std::abs(c->u - 1919.5) < 1e-9 && std::abs(c->v - 1919.5) < 1e-9);
        auto e = l.project(dvec3(std::sin(100 * D2R), 0, std::cos(100 * D2R)));
        QVERIFY(e && std::abs(e->u - 1919.5 - 1920) < 1e-6);
        QVERIFY(!l.project(dvec3(1, 0, -0.3)));
    }

    void lensThetaPolyMonotone()
    {
        Lens l;
        l.model = LensModel::ThetaPoly;
        l.fx = 1041.74; l.fy = 1042.02; l.cx = 1926.89; l.cy = 1918.68;
        l.k = { 0.077189, -0.028238, 0.018519, -0.008384, 0.001066 };
        l.p = { 0.000425, -0.000588 };
        l.w = l.h = 3840;
        l.maxTheta = 110 * D2R;
        double prev = 0;
        for (int i = 1; i <= 200; ++i) {
            double r = l.radiusAt(i * 0.5 * D2R).value();
            QVERIFY2(r > prev, qPrintable(QString("nicht monoton bei %1°").arg(i * 0.5)));
            prev = r;
        }
        double v = l.validity(110) / D2R;
        QVERIFY2(v > 98 && v < 101, qPrintable(QString::number(v)));
        QString g = QString::fromStdString(l.glsl("lens0"));
        QVERIFY(g.contains("vec3 lens0(vec3 d)"));
    }

    void djiClip()
    {
        auto b = fixture("avata360_djmd_0.bin");
        QVERIFY(!b.empty());
        auto c = dji::Clip::parse(b.data(), b.size());
        QVERIFY(c);
        QCOMPARE(QString::fromStdString(c->product), QString("DJI Avata360"));
        QCOMPARE(c->imuRateHz.value(), 4000u);
        QCOMPARE(c->lroNs.value(), 4220ull);
        QCOMPARE(c->calibSlots.size(), size_t(1));
        const auto& s = c->calibSlots[0];
        QVERIFY(s.family == dji::Family::RefineFar);
        QVERIFY(std::abs(s.master.yaw + 0.588) < 0.01 && std::abs(s.slave.yaw - 179.59) < 0.01);
        QVERIFY2(std::abs(s.master.k[4] - 0.001066) < 1e-5, "k5 fehlt");
        QVERIFY2(std::abs(s.master.p[0] - 0.000425) < 1e-5, "p1 fehlt");
        QCOMPARE(c->masterTrack(), 0);
        auto rig = c->rig(3840);
        QVERIFY(rig);
        QCOMPARE(rig->lenses[0].track, 0);
        dvec3 z0 = rig->axis(0), z1 = rig->axis(1);
        QVERIFY2(z0.z > 0.999 && z1.z < -0.999, "Master +z, Slave -z erwartet");
        QVERIFY(rig->axisAngleDeg() > 179.5);
        double v = rig->lenses[0].lens.maxTheta / D2R;
        QVERIFY2(v > 99 && v < 100.5, qPrintable(QString::number(v)));
        QVERIFY(rig->lenses[0].camImuQ.has_value());
    }

    void djiFrames()
    {
        auto b = fixture("avata360_djmd_0.bin");
        auto f = dji::Frame::parse(b.data(), b.size());
        QVERIFY(f);
        QCOMPARE(f->quats.size(), size_t(80));
        QCOMPARE(f->tsUs, 280631100ull);
        QCOMPARE(f->quatTsUs.value(), 280630276ull);
        QCOMPARE(f->iso.value(), 400.0);
        QVERIFY(f->exposure && f->exposure->first == 1 && f->exposure->second == 391);
        // 60 Pakete der langen Aufnahme
        auto all = fixture("avata360_0078_djmd_60.bin");
        QFile sf(QString(VA_FIXTURES) + "/avata360_0078_djmd_60.sizes");
        QVERIFY(sf.open(QIODevice::ReadOnly));
        QStringList sizes = QString(sf.readAll()).split(',', Qt::SkipEmptyParts);
        size_t off = 0;
        int n = 0;
        uint64_t lastTs = 0;
        for (const QString& s : sizes) {
            size_t sz = s.toULongLong();
            auto fr = dji::Frame::parse(all.data() + off, sz);
            QVERIFY(fr);
            if (n > 0) QVERIFY(std::abs(double(fr->tsUs - lastTs) - 20000) < 200);
            lastTs = fr->tsUs;
            QCOMPARE(fr->quats.size(), size_t(80));
            off += sz;
            ++n;
        }
        QCOMPARE(n, 60);
        // Körper-x zeigt in der Welt nach unten (NED −z = oben … Achse konstant über alle Bilder)
        auto fr = dji::Frame::parse(all.data(), sizes[0].toULongLong());
        dmat3 R = quatToMat(fr->quats[0]);
        dvec3 bx = R * dvec3(1, 0, 0);
        QVERIFY2(bx.z < -0.99, "Körper-x soll vertikal sein");
    }

    void instaOffsets()
    {
        const std::string v3 = "2_1.948170_4614.620_4611.480_4002.440_3007.490_-1.618_0.062_88.951_0.000000_0.000000_0.000000_0.38889217_1.29842639_-3.98277211_-0.00021660_-0.00273522_16000_6000_71_1.948170_4621.950_4620.520_11998.250_3016.950_1.505_-0.029_89.283_-0.000784_-0.000238_-0.031945_0.38576096_1.36168790_-4.10799646_-0.00039618_-0.00118505_16000_6000_71_197632";
        auto o = insta::parseOffset(v3);
        QVERIFY(o);
        QCOMPARE(o->version, 3);
        QCOMPARE(o->x, 4);
        QCOMPARE(o->lenses.size(), size_t(2));
        QVERIFY(std::abs(o->lenses[0].xi - 1.948170) < 1e-9);
        QVERIFY(std::abs(o->lenses[1].centre[0] - 11998.25) < 1e-9);
        QCOMPARE(o->lenses[0].coeffs.size(), size_t(5));
        QCOMPARE(o->lenses[1].lensType, 71);
        auto v1 = insta::parseOffset("2_2897.220_3988.260_3009.800_-1.476_0.315_89.013_2905.070_11990.850_3018.600_1.458_0.167_89.200_16000_6000_1095");
        QVERIFY(v1 && v1->version == 0 && std::abs(v1->lenses[0].radius - 2897.22) < 1e-9);
    }

    void instaMetaAndRig()
    {
        auto mb = fixture("x4_meta.bin");
        QVERIFY(!mb.empty());
        insta::Meta m = insta::Meta::parse(mb.data(), mb.size());
        QCOMPARE(QString::fromStdString(m.camera), QString("Insta360 X4"));
        QVERIFY(m.offsetV3);
        QVERIFY(m.windowCrop && m.windowCrop->srcW == 8000 && m.windowCrop->dstW == 5632);
        QCOMPARE(m.multiTrackOrder.value(), 1u);
        QVERIFY(m.isRawGyro);
        QCOMPARE(m.accRangeG.value(), 32.0);
        QCOMPARE(m.gyroRangeDps.value(), 2000.0);
        QCOMPARE(m.firstFrameTimestampUs.value(), 2497470ll);
        QVERIFY(std::abs(m.gyroTimestampMs.value() - 1.6) < 1e-9);
        QVERIFY(std::abs(m.rollingShutterMs.value() - 30.76) < 0.01);

        insta::File f;
        f.meta = m;
        auto rig = f.rig(3840);
        QVERIFY(rig);
        QCOMPARE(rig->lenses[0].track, 1);
        dvec3 a0 = rig->axis(0), a1 = rig->axis(1);
        QVERIFY2(a0.z > 0.999, "Objektiv 0 schaut nicht nach vorne");
        QVERIFY2(a1.z < -0.999, "Objektiv 1 schaut nicht nach hinten");
        const Lens& l0 = rig->lenses[0].lens;
        QVERIFY2(std::abs(l0.cx - 1921.5) < 1.5, qPrintable(QString::number(l0.cx)));
        double cyExp = (3007.49 - 184.0 + 0.5) * 3840.0 / 5632.0 - 0.5;
        QVERIFY2(std::abs(l0.cy - cyExp) < 1.5, qPrintable(QString::number(l0.cy)));
        QVERIFY(l0.maxTheta > 95 * D2R && l0.maxTheta <= 100 * D2R);
        auto p = l0.project(dvec3(1, 0, 0));
        QVERIFY(p && p->u - l0.cx > 1600 && p->u - l0.cx < 1950);

        auto gb = fixture("x4_gyro_2000.bin");
        auto imu = insta::parseGyro(gb.data(), gb.size(), m);
        QCOMPARE(imu.size(), size_t(2000));
        QCOMPARE(imu[0].tUs, 2279857ull);
        QVERIFY(std::abs(double(imu[1].tUs - imu[0].tUs) - 1000) < 50);
        // Beschleunigung in g: Betrag um 1 beim Laufen (0.5 … 2)
        double mag = glm::length(imu[0].acc);
        QVERIFY2(mag > 0.5 && mag < 2.5, qPrintable(QString::number(mag)));
        auto ex = insta::parseExposure(fixture("x4_exposure.bin").data(), fixture("x4_exposure.bin").size());
        QCOMPARE(ex.size(), size_t(271));
        QCOMPARE(ex[0].first, 2263899ull);
    }


    void attitudeDji()
    {
        auto all = fixture("avata360_0078_djmd_60.bin");
        QFile sf(QString(VA_FIXTURES) + "/avata360_0078_djmd_60.sizes");
        QVERIFY(sf.open(QIODevice::ReadOnly));
        QStringList sizes = QString(sf.readAll()).split(',', Qt::SkipEmptyParts);
        std::vector<dji::Frame> frames;
        size_t off = 0;
        for (const QString& s : sizes) {
            size_t sz = s.toULongLong();
            frames.push_back(*dji::Frame::parse(all.data() + off, sz));
            off += sz;
        }
        AttitudeTrack t = AttitudeTrack::fromDji(frames, 4000);
        QCOMPARE(t.size(), size_t(60 * 80));
        QVERIFY(t.endUs() - t.startUs() > 1.15e6 && t.endUs() - t.startUs() < 1.25e6);
        // Master-Objektiv (rig z) schaut im Schwebeflug nach oben: W-oben = (0,−1,0)
        dvec3 up = t.matAt(t.startUs() + 500000) * dvec3(0, 0, 1);
        QVERIFY2(up.y < -0.99, qPrintable(QString("%1 %2 %3").arg(up.x).arg(up.y).arg(up.z)));
        // Stabilisierung: Kurs über 1 s nahezu konstant (Drohne hält die Richtung)
        FrameClock clock;
        for (size_t i = 0; i < frames.size(); ++i) clock.add(i / 50.0, double(frames[i].tsUs));
        Adjust adj;
        adj.flat = true;
        Stabilizer st(&t, &clock, adj, StabSettings { StabMode::HorizonFollow, 0.5 });
        std::vector<double> times;
        for (size_t i = 0; i < frames.size(); ++i) times.push_back(i / 50.0);
        st.prepare(times);
        QVERIFY(st.active());
        double h0 = st.heading(0), h1 = st.heading(59);
        QVERIFY2(std::abs(h1 - h0) < 2 * D2R, qPrintable(QString::number((h1 - h0) / D2R)));
        // Mit Stabilisierung zeigt die Ansicht (Blick geradeaus) waagerecht: Richtung in W hat y ≈ 0
        dmat3 M = st.rigFromView(10, 0, 0, 0);
        dvec3 dRig = M * dvec3(0, 0, 1);
        dvec3 dW = t.matAt(clock.toCamera(times[10])) * dRig;
        QVERIFY2(std::abs(dW.y) < 0.02, qPrintable(QString::number(dW.y)));
    }

    void attitudeInsta()
    {
        auto mb = fixture("x4_meta.bin");
        insta::Meta m = insta::Meta::parse(mb.data(), mb.size());
        auto gb = fixture("x4_gyro_2000.bin");
        auto imu = insta::parseGyro(gb.data(), gb.size(), m);
        AttitudeTrack t = AttitudeTrack::fromInsta(imu);
        QVERIFY(t.size() > 1900);
        // Beschleunigung im Mittel entgegen der Schwerkraft: gemessenes "oben" in W nahe (0,−1,0)
        dvec3 acc(0.0);
        dmat3 raw2rig = AttitudeTrack::instaRawToRig();
        for (size_t i = 0; i < imu.size(); ++i) acc += t.matAt(double(imu[i].tUs)) * (raw2rig * imu[i].acc);
        acc = glm::normalize(acc);
        QVERIFY2(acc.y < -0.9, qPrintable(QString("%1 %2 %3").arg(acc.x).arg(acc.y).arg(acc.z)));
        // Am Ende der 2 s kippt die Kamera in die Senkrechte: Objektiv 0 (Spur 1, Himmel) schaut nach oben
        dvec3 z0 = t.matAt(double(imu[1990].tUs)) * dvec3(0, 0, 1);
        QVERIFY2(z0.y < -0.5, qPrintable(QString::number(z0.y)));
    }

    void smoothing()
    {
        std::vector<double> a { 3.0, -3.0, 3.1, -3.1 };
        unwrapAngles(a);
        for (size_t i = 1; i < a.size(); ++i) QVERIFY(std::abs(a[i] - a[i - 1]) < PI);
        std::vector<double> t, v;
        for (int i = 0; i < 100; ++i) { t.push_back(i * 0.02); v.push_back(i % 2 ? 1.0 : 0.0); }
        auto s = gaussianSmooth(t, v, 0.2);
        QVERIFY(std::abs(s[50] - 0.5) < 0.05);
        FrameClock c;
        c.add(0, 1000);
        c.add(1, 1001000);
        QVERIFY(std::abs(c.toCamera(0.5) - 501000) < 1e-6);
    }

    void instaRealFile()
    {
        QString sample = QString(VA_SAMPLES) + "/insta/VID_20250316_111625_00_023.insv";
        if (!QFile::exists(sample)) QSKIP("Beispieldatei nicht vorhanden");
        insta::File f = insta::File::read(sample.toStdString());
        QCOMPARE(f.imu.size(), size_t(9040));
        QCOMPARE(f.exposure.size(), size_t(271));
        QVERIFY(f.rig(3840));
        // Bei Videozeit 3 s lag die Kamera flach, Objektiv 0 (Spur 1) zeigte zum Himmel
        AttitudeTrack t = AttitudeTrack::fromInsta(f.imu);
        double cam3 = double(*f.meta.firstFrameTimestampUs) + 3e6;
        dvec3 z0 = t.matAt(cam3) * dvec3(0, 0, 1);
        QVERIFY2(z0.y < -0.9, qPrintable(QString::number(z0.y)));
        // Bei 0,5 s wurde die Kamera seitlich gehalten (Objektive waagerecht); im Bild von Objektiv 0 (Spur 1) ist der Himmel oben,
        // die Bäume lehnen leicht nach links: Welt-oben ≈ Bild-oben, etwas nach links (−x, −y)
        dvec3 upRig = glm::transpose(t.matAt(double(*f.meta.firstFrameTimestampUs) + 0.5e6)) * dvec3(0, -1, 0);
        QVERIFY2(upRig.x < -0.2 && upRig.y < -0.7, qPrintable(QString("%1 %2 %3").arg(upRig.x).arg(upRig.y).arg(upRig.z)));
    }

    void beatsSynthetic()
    {
        // 20 s Klicks bei 128 BPM (0,46875 s) plus Rauschen, 22050 Hz
        const int rate = 22050;
        std::vector<float> mono(size_t(rate) * 20, 0.f);
        double period = 60.0 / 128.0;
        for (double t = 0.3; t < 20; t += period) {
            size_t i0 = size_t(t * rate);
            for (size_t k = 0; k < 400 && i0 + k < mono.size(); ++k) mono[i0 + k] += float(0.8 * std::exp(-double(k) / 80.0) * std::sin(0.3 * k));
        }
        for (size_t i = 0; i < mono.size(); ++i) mono[i] += 0.01f * float((i * 7919) % 1000) / 1000.f;
        auto r = beats::analyze(mono, rate);
        QVERIFY2(std::abs(r.bpm - 128) < 2.0, qPrintable(QString::number(r.bpm)));
        QVERIFY(r.beats.size() > 35);
        // Beats liegen auf den Klicks (±25 ms)
        int hit = 0;
        for (double b : r.beats) {
            double k = std::round((b - 0.3) / period);
            if (std::abs(b - (0.3 + k * period)) < 0.025) ++hit;
        }
        QVERIFY2(hit >= int(r.beats.size()) * 9 / 10, qPrintable(QString("%1 von %2").arg(hit).arg(r.beats.size())));
    }

    void speedRamp()
    {
        va::Clip c;
        c.start = 10;
        c.end = 14;
        QCOMPARE(c.outLength(), 4.0);
        c.speed = 2.0;
        QCOMPARE(c.outLength(), 2.0);
        QVERIFY(std::abs(c.srcAtOut(0.5) - 1.0) < 1e-9);
        c.speedRamp = { { 0.0, 1.0 }, { 4.0, 4.0 } }; // 1× → 4× linear
        double expect = std::log(4.0) / 0.75;
        QVERIFY2(std::abs(c.outLength() - expect) < 0.003, qPrintable(QString::number(c.outLength())));
        double o = c.outAtSrc(2.0);
        QVERIFY2(std::abs(c.srcAtOut(o) - 2.0) < 0.003, qPrintable(QString::number(c.srcAtOut(o))));
        QVERIFY(std::abs(c.speedAtSrc(2.0) - 2.5) < 1e-9);
    }

    void projectRoundtrip()
    {
        va::Project p;
        va::MediaItem m;
        m.id = "m1";
        m.path = "/tmp/x.insv";
        m.name = "x.insv";
        m.kind = va::MediaKind::DualFisheye;
        m.duration = 12.5;
        m.adjust.stickConeDeg = 25;
        m.adjust.seamFlow = false;
        p.media.push_back(m);
        va::Clip* c = va::addClick(p, "m1", 3.0, 2.0, 12.5);
        QVERIFY(c);
        c->keyframes[0].kind = va::ViewKind::Panini;
        c->keyframes[0].fov = 140;
        c->speedRamp = { { 0.0, 1.0 }, { 2.0, 3.0 } };
        c->color.sharpness = 0.4;
        c->transition.type = "schwenk";
        va::MusicTrack mt;
        mt.path = "/tmp/m.mp3";
        mt.bpm = 120;
        mt.beats = { 0.5, 1.0, 1.5 };
        mt.offset = 0.5;
        p.music = mt;
        p.exportSettings.aspect = "4:5";
        p.exportSettings.longEdge = 2160;
        va::Project q = va::Project::fromJson(p.toJson());
        QCOMPARE(q.media.size(), size_t(1));
        QCOMPARE(q.media[0].adjust.stickConeDeg, 25.0);
        QVERIFY(!q.media[0].adjust.seamFlow);
        QCOMPARE(q.clips.size(), size_t(1));
        QCOMPARE(q.clips[0].keyframes[0].kind, va::ViewKind::Panini);
        QCOMPARE(q.clips[0].speedRamp.size(), size_t(2));
        QCOMPARE(q.clips[0].color.sharpness, 0.4);
        QCOMPARE(q.clips[0].transition.type, QString("schwenk"));
        QVERIFY(q.music);
        QCOMPARE(q.music->beats.size(), size_t(3));
        QCOMPARE(q.exportSettings.aspect, QString("4:5"));
        QCOMPARE(q.exportSettings.longEdge, 2160);
        QVERIFY(std::abs(q.clips[0].outLength() - c->outLength()) < 1e-9);
    }

    void projectOldFormat()
    {
        // Projektdatei der ersten C++-Version: Export mit width/height statt longEdge, Clips ohne speedRamp/denoise
        const char* json = R"({"version":3,"media":[{"id":"m1","path":"/x.osv","name":"x.osv","kind":"dualfisheye","duration":30,"fps":50,"width":3840,"height":3840}],
            "clips":[{"id":"c1","mediaId":"m1","start":10,"end":13,"speed":1,"keyframes":[{"t":0,"yaw":0,"pitch":0,"roll":0,"fov":90,"kind":"normal","easing":"weich"}],
            "transition":{"type":"ueberblenden","duration":0.5},"color":{"brightness":0,"contrast":1,"saturation":1,"sharpness":0,"exposure":0},"stab":"horizont-folgt","stabDefault":true,"gain":1,"mirror":false}],
            "export":{"aspect":"16:9","bitrateMbps":0,"format":"sdr","fps":0,"height":720,"quality":20,"stabilize":true,"width":1280},"clipLength":3})";
        QJsonParseError pe;
        QJsonDocument doc = QJsonDocument::fromJson(json, &pe);
        QVERIFY2(pe.error == QJsonParseError::NoError, qPrintable(pe.errorString()));
        va::Project p = va::Project::fromJson(doc.object());
        QCOMPARE(p.clips.size(), size_t(1));
        QCOMPARE(p.exportSettings.longEdge, 1280);
        QCOMPARE(p.exportSettings.aspect, QString("16:9"));
        QVERIFY(p.clips[0].speedRamp.empty());
        QCOMPARE(p.clips[0].color.denoise, 0.0);
        QCOMPARE(p.clips[0].outLength(), 3.0);
        QCOMPARE(p.media[0].kind, va::MediaKind::DualFisheye);
    }
};

QTEST_GUILESS_MAIN(TestCore)
#include "test_core.moc"
