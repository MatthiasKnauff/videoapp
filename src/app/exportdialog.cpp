#include "exportdialog.h"
#include <QCheckBox>
#include <QComboBox>
#include <QCoreApplication>
#include <QDesktopServices>
#include <QDir>
#include <QFileDialog>
#include <QFileInfo>
#include <QFormLayout>
#include <QHBoxLayout>
#include <QLabel>
#include <QLineEdit>
#include <QProgressBar>
#include <QPushButton>
#include <QSettings>
#include <QStandardPaths>
#include <QUrl>
#include <QVBoxLayout>
#include "render/stitcher.h"
#include "settingsdialog.h"

namespace va::app {

void ExportWorker::run()
{
    render::OffscreenGl gl;
    std::string err;
    if (!gl.create(&err)) {
        error = "OpenGL: " + QString::fromStdString(err);
        return;
    }
    gl.makeCurrent();
    engine::Exporter ex;
    ok = ex.run(job, [this](double f, const QString& t) { emit progress(f, t); }, [this] { return cancel.load(); });
    error = ex.error();
    info = ex.info();
    gl.doneCurrent();
}

ExportDialog::ExportDialog(const Project& project, const QString& cacheDir, QWidget* parent)
    : QDialog(parent), project_(project), cacheDir_(cacheDir)
{
    setWindowTitle("Film exportieren");
    setMinimumWidth(520);
    auto* lay = new QVBoxLayout(this);
    auto* form = new QFormLayout;
    res_ = new QComboBox;
    res_->addItem("4K (3840)", 3840);
    res_->addItem("2,7K (2704)", 2704);
    res_->addItem("Full HD (1920)", 1920);
    res_->addItem("HD (1280)", 1280);
    form->addRow("Auflösung (lange Kante)", res_);
    aspect_ = new QComboBox;
    aspect_->addItem("Hochformat 9:16", "9:16");
    aspect_->addItem("Hochformat 4:5", "4:5");
    aspect_->addItem("Quadrat 1:1", "1:1");
    aspect_->addItem("Querformat 16:9", "16:9");
    aspect_->addItem("Kino 2,35:1", "2.35:1");
    form->addRow("Seitenverhältnis", aspect_);
    format_ = new QComboBox;
    format_->addItem("HDR – HLG (HEVC 10 Bit, für Handy/TV/YouTube)", "hlg");
    format_->addItem("HDR – PQ/HDR10 (HEVC 10 Bit)", "pq");
    format_->addItem("Dolby Vision 8.1 (HDR10-Basis, benötigt dovi_tool)", "dovi81");
    format_->addItem("SDR (HEVC 8 Bit, überall abspielbar)", "sdr");
    format_->addItem("SDR H.264 (größte Verträglichkeit)", "h264");
    form->addRow("Format", format_);
    quality_ = new QComboBox;
    quality_->addItem("Sehr hoch", 16);
    quality_->addItem("Hoch (Standard)", 20);
    quality_->addItem("Mittel", 24);
    quality_->addItem("Klein", 28);
    form->addRow("Qualität", quality_);
    stab_ = new QCheckBox("Stabilisierung anwenden");
    stab_->setChecked(true);
    form->addRow("", stab_);
    fast_ = new QCheckBox("Schnelle Vorschau (aus den Vorschau-Dateien, geringere Qualität)");
    form->addRow("", fast_);
    auto* pathRow = new QHBoxLayout;
    path_ = new QLineEdit;
    auto* browse = new QPushButton("…");
    browse->setFixedWidth(32);
    pathRow->addWidget(path_, 1);
    pathRow->addWidget(browse);
    form->addRow("Ausgabedatei", pathRow);
    lay->addLayout(form);
    hint_ = new QLabel;
    hint_->setWordWrap(true);
    hint_->setStyleSheet("color:#666;");
    lay->addWidget(hint_);
    bar_ = new QProgressBar;
    bar_->setRange(0, 1000);
    lay->addWidget(bar_);
    status_ = new QLabel;
    status_->setWordWrap(true);
    lay->addWidget(status_);
    auto* buttons = new QHBoxLayout;
    start_ = new QPushButton("Exportieren");
    start_->setDefault(true);
    cancel_ = new QPushButton("Abbrechen");
    cancel_->setEnabled(false);
    close_ = new QPushButton("Schließen");
    buttons->addStretch(1);
    buttons->addWidget(start_);
    buttons->addWidget(cancel_);
    buttons->addWidget(close_);
    lay->addLayout(buttons);

    // Vorgaben aus Projekt / zuletzt
    QSettings st;
    const ExportSettings& es = project_.exportSettings;
    res_->setCurrentIndex(std::max(0, res_->findData(es.longEdge)));
    aspect_->setCurrentIndex(std::max(0, aspect_->findData(es.aspect)));
    format_->setCurrentIndex(std::max(0, format_->findData(es.format)));
    quality_->setCurrentIndex(std::max(0, quality_->findData(es.quality)));
    stab_->setChecked(es.stabilize);
    QString dir = st.value("export/dir", QStandardPaths::writableLocation(QStandardPaths::MoviesLocation)).toString();
    QString base = project_.path.isEmpty() ? "Film" : QFileInfo(project_.path).completeBaseName();
    path_->setText(QDir(dir).filePath(base + ".mp4"));

    auto updateHint = [this] {
        ExportSettings s = settings();
        auto [w, h] = engine::outputSize(s);
        double dur = project_.filmDuration();
        QString f = s.format;
        QString extra = f == "dovi81" ? "  –  Dolby-Vision-Metadaten werden nach dem Encodieren eingefügt (dovi_tool muss neben der App liegen)." : "";
        hint_->setText(QString("%1 × %2 Pixel, %3 Clips, %4 s%5").arg(w).arg(h).arg(project_.clips.size()).arg(dur, 0, 'f', 1).arg(extra));
    };
    connect(res_, &QComboBox::currentIndexChanged, this, updateHint);
    connect(aspect_, &QComboBox::currentIndexChanged, this, updateHint);
    connect(format_, &QComboBox::currentIndexChanged, this, updateHint);
    updateHint();
    connect(browse, &QPushButton::clicked, this, [this] {
        QString f = QFileDialog::getSaveFileName(this, "Ausgabedatei", path_->text(), "MP4-Video (*.mp4)");
        if (!f.isEmpty()) path_->setText(f);
    });
    connect(start_, &QPushButton::clicked, this, &ExportDialog::start);
    connect(cancel_, &QPushButton::clicked, this, [this] {
        if (worker_) worker_->cancel = true;
    });
    connect(close_, &QPushButton::clicked, this, [this] {
        if (worker_ && worker_->isRunning()) {
            worker_->cancel = true;
            worker_->wait();
        }
        accept();
    });
}

ExportDialog::~ExportDialog()
{
    if (worker_) {
        worker_->cancel = true;
        worker_->wait();
        delete worker_;
    }
}

ExportSettings ExportDialog::settings() const
{
    ExportSettings s = project_.exportSettings;
    s.longEdge = res_->currentData().toInt();
    s.aspect = aspect_->currentData().toString();
    s.format = format_->currentData().toString();
    s.quality = quality_->currentData().toInt();
    s.stabilize = stab_->isChecked();
    return s;
}

void ExportDialog::start()
{
    if (project_.clips.empty()) {
        status_->setText("Keine Clips im Film.");
        return;
    }
    QString out = path_->text().trimmed();
    if (out.isEmpty()) return;
    if (!out.endsWith(".mp4", Qt::CaseInsensitive)) out += ".mp4";
    QSettings st;
    st.setValue("export/dir", QFileInfo(out).absolutePath());
    project_.exportSettings = settings();
    worker_ = new ExportWorker;
    worker_->job.project = project_;
    worker_->job.outPath = out;
    worker_->job.cacheDir = cacheDir_;
    worker_->job.hwaccel = SettingsDialog::hwaccel();
    worker_->job.proxy = fast_->isChecked();
    QString dovi = QDir(QCoreApplication::applicationDirPath()).filePath("dovi_tool.exe");
    if (!QFileInfo::exists(dovi)) dovi = QDir(QCoreApplication::applicationDirPath()).filePath("dovi_tool");
    if (QFileInfo::exists(dovi)) worker_->job.doviTool = dovi;
    connect(worker_, &ExportWorker::progress, this, [this](double f, const QString& t) {
        bar_->setValue(int(f * 1000));
        status_->setText(t);
    });
    connect(worker_, &QThread::finished, this, &ExportDialog::finished);
    start_->setEnabled(false);
    cancel_->setEnabled(true);
    res_->setEnabled(false);
    aspect_->setEnabled(false);
    format_->setEnabled(false);
    quality_->setEnabled(false);
    path_->setEnabled(false);
    status_->setText("Export läuft …");
    worker_->start();
}

void ExportDialog::finished()
{
    cancel_->setEnabled(false);
    start_->setEnabled(true);
    res_->setEnabled(true);
    aspect_->setEnabled(true);
    format_->setEnabled(true);
    quality_->setEnabled(true);
    path_->setEnabled(true);
    if (!worker_) return;
    if (worker_->ok) {
        bar_->setValue(1000);
        status_->setText("Fertig: " + worker_->job.outPath + (worker_->info.isEmpty() ? "" : "\n" + worker_->info));
        QDesktopServices::openUrl(QUrl::fromLocalFile(QFileInfo(worker_->job.outPath).absolutePath()));
    } else {
        status_->setText(worker_->cancel ? "Abgebrochen." : "Fehler: " + worker_->error);
    }
    worker_->deleteLater();
    worker_ = nullptr;
}

} // namespace va::app
