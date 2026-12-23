// Musik wählen: Suche in freien Bibliotheken (Openverse, Jamendo) mit Vorhören und Übernahme (Lizenz wird gespeichert),
// oder eigene Datei aus dem Musikordner.
#pragma once
#include <QDialog>
#include <QNetworkAccessManager>
#include <QVector>
#include "core/project.h"

class QLineEdit;
class QComboBox;
class QTableWidget;
class QPushButton;
class QLabel;
class QTabWidget;

namespace va::app {

class AudioPlayer;

struct MusicHit {
    QString id, title, artist, license, licenseUrl, pageUrl, fileUrl, attribution, source;
    double duration = 0;
};

class MusicDialog : public QDialog {
    Q_OBJECT
public:
    MusicDialog(const QString& cacheDir, QWidget* parent = nullptr);
    ~MusicDialog() override;
    /// Gewählte Musik (leerer Pfad = keine)
    MusicTrack result() const { return result_; }

private:
    void search();
    void showHits();
    void preview();
    void takeHit();
    void download(const MusicHit& hit, std::function<void(const QString& localPath)> done);
    void chooseFile();
    QString jamendoClientId() const;

    QString cacheDir_;
    QNetworkAccessManager net_;
    QVector<MusicHit> hits_;
    MusicTrack result_;
    AudioPlayer* player_ = nullptr;
    QTabWidget* tabs_ = nullptr;
    QComboBox* source_ = nullptr;
    QLineEdit* query_ = nullptr;
    QLineEdit* jamendoId_ = nullptr;
    QTableWidget* table_ = nullptr;
    QPushButton *searchBtn_ = nullptr, *previewBtn_ = nullptr, *takeBtn_ = nullptr;
    QLabel* status_ = nullptr;
    QLabel* fileLabel_ = nullptr;
};

} // namespace va::app
