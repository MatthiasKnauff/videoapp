#include "settingsdialog.h"
#include <QCheckBox>
#include <QComboBox>
#include <QDesktopServices>
#include <QDir>
#include <QDirIterator>
#include <QFormLayout>
#include <QHBoxLayout>
#include <QLabel>
#include <QMessageBox>
#include <QPushButton>
#include <QSettings>
#include <QUrl>
#include <QVBoxLayout>

namespace va::app {

bool SettingsDialog::hwaccel()
{
    return QSettings().value("settings/hwaccel", true).toBool();
}

int SettingsDialog::proxyLensSize()
{
    return QSettings().value("settings/proxyLens", 1280).toInt();
}

SettingsDialog::SettingsDialog(const QString& cacheDir, QWidget* parent)
    : QDialog(parent), cacheDir_(cacheDir)
{
    setWindowTitle("Einstellungen");
    setMinimumWidth(520);
    auto* lay = new QVBoxLayout(this);
    auto* form = new QFormLayout;
    hw_ = new QCheckBox("Hardware-Decodierung nutzen (Nvidia/Intel/AMD), wenn verfügbar");
    hw_->setChecked(hwaccel());
    form->addRow("Decodieren", hw_);
    proxy_ = new QComboBox;
    proxy_->addItem("Klein (960 px je Objektiv – schnell)", 960);
    proxy_->addItem("Mittel (1280 px je Objektiv – Standard)", 1280);
    proxy_->addItem("Groß (1920 px je Objektiv – schärfer, langsamer)", 1920);
    proxy_->setCurrentIndex(std::max(0, proxy_->findData(proxyLensSize())));
    form->addRow("Vorschau-Dateien", proxy_);
    auto* dirRow = new QHBoxLayout;
    auto* dirLabel = new QLabel(cacheDir_);
    dirLabel->setTextInteractionFlags(Qt::TextSelectableByMouse);
    dirRow->addWidget(dirLabel, 1);
    auto* openBtn = new QPushButton("Ordner öffnen");
    dirRow->addWidget(openBtn);
    form->addRow("Zwischendateien", dirRow);
    size_ = new QLabel;
    auto* sizeRow = new QHBoxLayout;
    sizeRow->addWidget(size_, 1);
    auto* clearBtn = new QPushButton("Vorschau-Dateien löschen");
    sizeRow->addWidget(clearBtn);
    form->addRow("Belegt", sizeRow);
    lay->addLayout(form);
    auto* note = new QLabel("Vorschau-Dateien werden beim nächsten Öffnen einer Datei automatisch neu erzeugt. "
                            "Neue Einstellungen für Vorschau-Größe und Hardware-Decodierung gelten für neu importierte Dateien.");
    note->setWordWrap(true);
    note->setStyleSheet("color:#666;");
    lay->addWidget(note);
    auto* buttons = new QHBoxLayout;
    buttons->addStretch(1);
    auto* ok = new QPushButton("OK");
    ok->setDefault(true);
    buttons->addWidget(ok);
    lay->addLayout(buttons);
    refreshSize();

    connect(openBtn, &QPushButton::clicked, this, [this] { QDesktopServices::openUrl(QUrl::fromLocalFile(cacheDir_)); });
    connect(clearBtn, &QPushButton::clicked, this, [this] {
        if (QMessageBox::question(this, "Vorschau-Dateien", "Alle Vorschau-Dateien löschen? Sie werden bei Bedarf neu erzeugt.") != QMessageBox::Yes) return;
        QDir(cacheDir_ + "/vorschau").removeRecursively();
        refreshSize();
    });
    connect(ok, &QPushButton::clicked, this, [this] {
        QSettings st;
        st.setValue("settings/hwaccel", hw_->isChecked());
        st.setValue("settings/proxyLens", proxy_->currentData().toInt());
        accept();
    });
}

void SettingsDialog::refreshSize()
{
    qint64 total = 0;
    QDirIterator it(cacheDir_, QDir::Files, QDirIterator::Subdirectories);
    while (it.hasNext()) {
        it.next();
        total += it.fileInfo().size();
    }
    size_->setText(QString("%1 MB").arg(total / (1024.0 * 1024.0), 0, 'f', 0));
}

} // namespace va::app
