// Tests der FFmpeg-Anbindung gegen die Beispieldateien (werden übersprungen, wenn sie fehlen).
#include <cmath>
#include "core/geom.h"
#include <QtTest>
#include <QFile>
#include "media/probe.h"
#include "media/decoder.h"
#include "media/encoder.h"
#include "core/dji.h"

using namespace va;

static QString sample(const char* rel)
{
    QString p = QString(VA_SAMPLES) + "/" + rel;
    return QFile::exists(p) ? p : QString();
}

class TestMedia : public QObject {
    Q_OBJECT
private slots:
    void probeDji()
    {
        QString f = sample("osv2/DJI_20260618203248_0078_D.OSV");
        if (f.isEmpty()) QSKIP("Beispiel fehlt");
        auto r = media::probe(f.toStdString());
        QVERIFY2(r.ok(), r.error.c_str());
        QVERIFY(r.kind == media::FileKind::DualFisheye);
        QCOMPARE(r.video.size(), size_t(2));
        QCOMPARE(r.video[0].width, 3840);
        QVERIFY(std::abs(r.video[0].fps - 50) < 0.01);
        QCOMPARE(r.video[0].bitDepth, 10);
        QVERIFY(!r.data.empty());
        QCOMPARE(QString::fromStdString(r.sourceHint), QString("DJI"));
        QVERIFY(r.duration > 37 && r.duration < 39);
        // djmd-Pakete lesen → Kalibrierung
        auto pk = media::DataReader::readAll(f.toStdString(), r.data[0].index, 3);
        QCOMPARE(pk.size(), size_t(3));
        auto clip = dji::Clip::parse(pk[0].second.data(), pk[0].second.size());
        QVERIFY(clip && clip->product == "DJI Avata360");
    }

    void probeInsta()
    {
        QString f = sample("insta/VID_20250316_111625_00_023.insv");
        if (f.isEmpty()) QSKIP("Beispiel fehlt");
        auto r = media::probe(f.toStdString());
        QVERIFY2(r.ok(), r.error.c_str());
        QVERIFY(r.kind == media::FileKind::DualFisheye);
        QCOMPARE(r.video.size(), size_t(2));
        QCOMPARE(r.video[0].bitDepth, 8);
        QVERIFY(!r.audio.empty());
        QCOMPARE(QString::fromStdString(r.sourceHint), QString("Insta360"));
    }

    void decodeFrames()
    {
        QString f = sample("insta/VID_20250316_111625_00_023.insv");
        if (f.isEmpty()) QSKIP("Beispiel fehlt");
        auto r = media::probe(f.toStdString());
        media::VideoDecoder d;
        QVERIFY2(d.open(f.toStdString(), r.video[1].index), d.error().c_str());
        QCOMPARE(d.width(), 3840);
        QVERIFY(d.seek(3.0));
        media::Frame fr;
        QVERIFY(d.next(fr));
        QVERIFY(std::abs(fr.pts - 3.0) < 0.05);
        QCOMPARE(fr.width, 3840);
        QCOMPARE(fr.bitDepth, 8);
        QCOMPARE(fr.y.size(), size_t(3840 * 3840));
        // Himmel in der Mitte von Spur 1 (hell)
        size_t c = size_t(1920) * 3840 + 1920;
        QVERIFY(fr.y[c] > 100);
        QVERIFY(d.next(fr));
        QVERIFY(std::abs(fr.pts - 3.0333) < 0.02);
        // Ton
        media::AudioBuffer ab;
        std::string err;
        QVERIFY2(media::decodeAudio(f.toStdString(), -1, 48000, 2, ab, 1.0, 0.5, &err), err.c_str());
        QVERIFY(std::abs(ab.duration() - 0.5) < 0.05);
    }

    void decodeDji10bit()
    {
        QString f = sample("osv/DJI_20260618202259_0075_D.OSV");
        if (f.isEmpty()) QSKIP("Beispiel fehlt");
        auto r = media::probe(f.toStdString());
        media::VideoDecoder d;
        QVERIFY2(d.open(f.toStdString(), r.video[0].index), d.error().c_str());
        media::Frame fr;
        QVERIFY(d.next(fr));
        QCOMPARE(fr.bitDepth, 10);
        QCOMPARE(fr.y.size(), size_t(3840 * 3840 * 2));
        const uint16_t* y = reinterpret_cast<const uint16_t*>(fr.y.data());
        QVERIFY(y[1920 * 3840 + 1920] < 1024);
    }

    void encodeRoundtrip()
    {
        auto encs = media::probeEncoders();
        bool any = false;
        for (auto& e : encs) if (e.works) any = true;
        QVERIFY2(any, "kein Encoder");
        media::EncodeSettings s;
        s.path = (QDir::tempPath() + "/va_test_enc.mp4").toStdString();
        s.width = 320; s.height = 180; s.fpsNum = 25; s.fpsDen = 1;
        s.tenBit = true; s.transfer = media::Transfer::HLG; s.quality = 24;
        media::Encoder e;
        QVERIFY2(e.open(s), e.error().c_str());
        std::vector<uint16_t> rgb(size_t(320) * 180 * 3);
        for (int i = 0; i < 25; ++i) {
            for (int y = 0; y < 180; ++y)
                for (int x = 0; x < 320; ++x) {
                    size_t k = (size_t(y) * 320 + x) * 3;
                    rgb[k] = uint16_t(x * 65535 / 319);
                    rgb[k + 1] = uint16_t(y * 65535 / 179);
                    rgb[k + 2] = uint16_t(i * 65535 / 24);
                }
            QVERIFY2(e.pushVideoRgb16(rgb.data(), 320 * 6, false), e.error().c_str());
            std::vector<float> audio(size_t(48000 / 25) * 2);
            for (size_t n = 0; n < audio.size() / 2; ++n) audio[2 * n] = audio[2 * n + 1] = 0.3f * std::sin(2 * va::PI * 440 * (i * 1920 + n) / 48000.0);
            QVERIFY(e.pushAudio(audio.data(), audio.size() / 2));
        }
        QVERIFY2(e.finish(), e.error().c_str());
        auto r = media::probe(s.path);
        QVERIFY2(r.ok(), r.error.c_str());
        QCOMPARE(r.video.size(), size_t(1));
        QCOMPARE(r.video[0].bitDepth, 10);
        QCOMPARE(QString::fromStdString(r.video[0].colorTrc), QString("arib-std-b67"));
        QVERIFY(!r.audio.empty());
        QVERIFY(r.duration > 0.9 && r.duration < 1.2);
    }
};

QTEST_GUILESS_MAIN(TestMedia)
#include "test_media.moc"
