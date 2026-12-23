// Export: Auflösung, Seitenverhältnis, Format (SDR/HLG/PQ/Dolby Vision 8.1/H.264), Qualität; läuft im Hintergrund.
#pragma once
#include <QDialog>
#include <QThread>
#include <atomic>
#include "core/project.h"
#include "engine/exporter.h"

class QComboBox;
class QSpinBox;
class QProgressBar;
class QLabel;
class QPushButton;
class QLineEdit;
class QCheckBox;

namespace va::app {

class ExportWorker : public QThread {
    Q_OBJECT
public:
    engine::ExportJob job;
    std::atomic<bool> cancel { false };
    QString error, info;
    bool ok = false;
signals:
    void progress(double fraction, const QString& text);
protected:
    void run() override;
};

class ExportDialog : public QDialog {
    Q_OBJECT
public:
    ExportDialog(const Project& project, const QString& cacheDir, QWidget* parent = nullptr);
    ~ExportDialog() override;
    ExportSettings settings() const;

private:
    void start();
    void finished();
    Project project_;
    QString cacheDir_;
    QComboBox *res_ = nullptr, *aspect_ = nullptr, *format_ = nullptr, *quality_ = nullptr;
    QCheckBox* stab_ = nullptr;
    QCheckBox* fast_ = nullptr;
    QLineEdit* path_ = nullptr;
    QProgressBar* bar_ = nullptr;
    QLabel *status_ = nullptr, *hint_ = nullptr;
    QPushButton *start_ = nullptr, *cancel_ = nullptr, *close_ = nullptr;
    ExportWorker* worker_ = nullptr;
};

} // namespace va::app
