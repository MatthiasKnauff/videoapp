// Einstellungen: Zwischendateien (Ordner, Größe, leeren), Hardware-Decodierung, Vorschau-Auflösung.
#pragma once
#include <QDialog>

class QLabel;
class QCheckBox;
class QComboBox;

namespace va::app {

class SettingsDialog : public QDialog {
    Q_OBJECT
public:
    explicit SettingsDialog(const QString& cacheDir, QWidget* parent = nullptr);
    static bool hwaccel();
    static int proxyLensSize();

private:
    void refreshSize();
    QString cacheDir_;
    QLabel* size_ = nullptr;
    QCheckBox* hw_ = nullptr;
    QComboBox* proxy_ = nullptr;
};

} // namespace va::app
