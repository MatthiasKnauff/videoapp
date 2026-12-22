// Renderer-Tests: echte Dateien → Rundumbild/flache Ansicht über OpenGL (Offscreen).
#include <QtTest>
#include <QGuiApplication>
#include <QImage>
#include <QFile>
#include <QDir>
#include "core/dji.h"
#include "core/insta.h"
#include "core/stabilize.h"
#include "media/probe.h"
#include "media/decoder.h"
#include "render/stitcher.h"

using namespace va;

static QString sample(const char* rel)
{
    QString p = QString(VA_SAMPLES) + "/" + rel;
    return QFile::exists(p) ? p : QString();
}

static QImage toImage(const std::vector<uint8_t>& rgb, int w, int h)
{
    QImage img(w, h, QImage::Format_RGB888);
    for (int y = 0; y < h; ++y) memcpy(img.scanLine(y), rgb.data() + size_t(y) * w * 3, size_t(w) * 3);
    return img;
}

static double meanLuma(const QImage& img, int x0, int y0, int x1, int y1)
{
    double s = 0;
    int n = 0;
    for (int y = y0; y < y1; ++y)
        for (int x = x0; x < x1; ++x) {
            QRgb c = img.pixel(x, y);
            s += 0.299 * qRed(c) + 0.587 * qGreen(c) + 0.114 * qBlue(c);
            ++n;
        }
    return n ? s / n : 0;
}

static double blackFraction(const QImage& img)
{
    int n = 0, b = 0;
    for (int y = 0; y < img.height(); y += 2)
        for (int x = 0; x < img.width(); x += 2) {
            QRgb c = img.pixel(x, y);
            if (qRed(c) + qGreen(c) + qBlue(c) < 12) ++b;
            ++n;
        }
    return double(b) / n;
}

class TestRender : public QObject {
    Q_OBJECT
    render::OffscreenGl gl_;
    QString outDir_;
private slots:
    void initTestCase()
    {
        std::string err;
        QVERIFY2(gl_.create(&err), err.c_str());
        qInfo("OpenGL: %s", gl_.renderer().c_str());
        outDir_ = QDir::tempPath() + "/va_render";
        QDir().mkpath(outDir_);
    }

    void instaEquirect()
    {
        QString f = sample("insta/VID_20250316_111625_00_023.insv");
        if (f.isEmpty()) QSKIP("Beispiel fehlt");
        auto pr = media::probe(f.toStdString());
        insta::File file = insta::File::read(f.toStdString());
        auto rig = file.rig(pr.video[0].width);
        QVERIFY(rig);
        media::VideoDecoder d0, d1;
        QVERIFY(d0.open(f.toStdString(), pr.video[rig->lenses[0].track].index));
        QVERIFY(d1.open(f.toStdString(), pr.video[rig->lenses[1].track].index));
        media::Frame a, b;
        QVERIFY(d0.seek(3.0) && d0.next(a));
        QVERIFY(d1.seek(3.0) && d1.next(b));
        QVERIFY(gl_.makeCurrent());
        render::Stitcher st;
        std::string err;
        QVERIFY2(st.init(&err), err.c_str());
        Adjust adj;
        adj.flat = true;
        QVERIFY2(st.setRig(*rig, adj, a.width, a.height, &err), (err + "\n" + st.shaderSource()).c_str());
        QVERIFY(st.upload(a, b));
        render::View v;
        v.projection = render::Projection::Equirect;
        v.width = 2048;
        v.height = 1024;
        v.rigFromView = Rig::worldToRig(adj);
        render::ColorSettings cs;
        cs.input = color::Input::SDR709;
        cs.output = color::Output::SDR;
        QVERIFY2(st.render(v, cs), st.error().c_str());
        std::vector<uint8_t> rgb;
        QVERIFY(st.readPixels8(rgb));
        QImage img = toImage(rgb, v.width, v.height);
        img.save(outDir_ + "/insta_equirect.png");
        QVERIFY2(blackFraction(img) < 0.03, qPrintable(QString::number(blackFraction(img))));
        // Himmel oben heller als Boden unten
        double top = meanLuma(img, 0, 0, img.width(), 200), bottom = meanLuma(img, 0, 824, img.width(), 1024);
        QVERIFY2(top > bottom, qPrintable(QString("oben %1 unten %2").arg(top).arg(bottom)));
        // flache Ansicht
        render::View fv;
        fv.width = 1280;
        fv.height = 720;
        fv.hfovDeg = 100;
        fv.rigFromView = Rig::worldToRig(adj) * v360(0, 0, 0);
        QVERIFY(st.render(fv, cs));
        QVERIFY(st.readPixels8(rgb));
        toImage(rgb, fv.width, fv.height).save(outDir_ + "/insta_flat.png");
    }

    void djiEquirect()
    {
        QString f = sample("osv2/DJI_20260618203248_0078_D.OSV");
        if (f.isEmpty()) QSKIP("Beispiel fehlt");
        auto pr = media::probe(f.toStdString());
        auto pk = media::DataReader::readAll(f.toStdString(), pr.data[0].index, 1);
        auto clip = dji::Clip::parse(pk[0].second.data(), pk[0].second.size());
        QVERIFY(clip);
        auto rig = clip->rig(pr.video[0].width);
        QVERIFY(rig);
        media::VideoDecoder d0, d1;
        QVERIFY(d0.open(f.toStdString(), pr.video[rig->lenses[0].track].index));
        QVERIFY(d1.open(f.toStdString(), pr.video[rig->lenses[1].track].index));
        media::Frame a, b;
        QVERIFY(d0.seek(10.0) && d0.next(a));
        QVERIFY(d1.seek(10.0) && d1.next(b));
        QVERIFY(gl_.makeCurrent());
        render::Stitcher st;
        std::string err;
        QVERIFY2(st.init(&err), err.c_str());
        Adjust adj;
        adj.flat = true;
        QVERIFY2(st.setRig(*rig, adj, a.width, a.height, &err), err.c_str());
        QVERIFY(st.upload(a, b));
        render::View v;
        v.projection = render::Projection::Equirect;
        v.width = 2048;
        v.height = 1024;
        v.rigFromView = Rig::worldToRig(adj);
        render::ColorSettings cs;
        cs.input = color::Input::DLogMAvata;
        cs.output = color::Output::SDR;
        QVERIFY2(st.render(v, cs), st.error().c_str());
        std::vector<uint8_t> rgb;
        QVERIFY(st.readPixels8(rgb));
        QImage img = toImage(rgb, v.width, v.height);
        img.save(outDir_ + "/dji_equirect.png");
        QVERIFY2(blackFraction(img) < 0.03, qPrintable(QString::number(blackFraction(img))));
        // HLG-Ausgabe 16 Bit
        cs.output = color::Output::HLG;
        QVERIFY(st.render(v, cs));
        std::vector<uint16_t> rgb16;
        QVERIFY(st.readPixels(rgb16));
        QCOMPARE(rgb16.size(), size_t(2048) * 1024 * 3);
    }
};

int main(int argc, char** argv)
{
    QGuiApplication app(argc, argv);
    TestRender t;
    return QTest::qExec(&t, argc, argv);
}
#include "test_render.moc"
