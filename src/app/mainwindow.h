// Hauptfenster: Medien (links), Vorschau + Zeitleiste (Mitte), Clip-Einstellungen (rechts), obere Leiste
// mit Klick-Länge, Format (Hoch-/Querformat), Stabilisierung, Ansicht (Clip/Film) und Export.
#pragma once
#include <QMainWindow>
#include <QMap>
#include <QTimer>
#include <deque>
#include "core/project.h"
#include "importer.h"
#include "media/decoder.h"

class QListWidget;
class QListWidgetItem;
class QLabel;
class QComboBox;
class QDoubleSpinBox;
class QSlider;
class QToolButton;
class QAction;
class QButtonGroup;
class QMenu;
class QCheckBox;

namespace va::app {

class Viewer;
class Timeline;
class ClipPanel;

class MainWindow : public QMainWindow {
    Q_OBJECT
public:
    explicit MainWindow(QWidget* parent = nullptr);
    ~MainWindow() override;
    void openProject(const QString& path);
    void importFiles(const QStringList& paths);
    /// Selbsttest (ohne Bedienung): importiert, setzt zwei Clips, wechselt in die Film-Ansicht und speichert Bildschirmfotos
    void selfTest(const QString& outPrefix);

protected:
    void closeEvent(QCloseEvent* e) override;
    void dragEnterEvent(QDragEnterEvent* e) override;
    void dropEvent(QDropEvent* e) override;
    void keyPressEvent(QKeyEvent* e) override;

private:
    enum class Mode { Clip, Film };
    void buildUi();
    void buildToolbar();
    QWidget* buildFilmSettings();
    void showPlaying(bool on);
    void applyProjectToUi();
    void refreshMediaList();
    void selectMedia(const QString& id);
    void selectClip(const QString& id, bool seekToClip);
    void setMode(Mode m);
    void seek(double t);
    void render();
    void play(bool on);
    void tick();
    void clickCut(double t);
    void updateTimeLabel();
    void pushUndo();
    void undo();
    void redo();
    void restore(const QByteArray& json);
    void projectChanged(bool finished);
    void newProject();
    bool saveProject(bool saveAs);
    bool maybeSave();
    void removeClip(const QString& id);
    void removeMedia(const QString& id);
    void chooseMusic();
    void analyzeMusic();
    void startStitchedThumbnails(const QString& mediaId);
    void trackSubject(const QPoint& pos);
    void splitClip();
    void moveClip(int delta);
    void autoCut();
    void showKeys();
    void autosave();
    void addRecent(const QString& path);
    void rebuildRecentMenu();
    QMenu* recentMenu_ = nullptr;
    QTimer autosaveTimer_;
    bool trackMode_ = false;
    void stitchNextThumbnail();
    void showExport();
    Clip* currentClip();
    Keyframe* editableKeyframe(double& clipTime);
    int currentClipIndex() const;      // Film-Ansicht: Clip unter dem Abspielkopf; Clip-Ansicht: gewählter Clip
    int indexOfClip(const QString& id) const;
    ViewState& freeView(const QString& mediaId);
    double aspectRatio() const;

    Project project_;
    QString cacheDir_;
    Mode mode_ = Mode::Clip;
    QString mediaId_, clipId_;
    double time_ = 0;               // Zeit der aktuellen Ansicht (Medium bzw. Film)
    bool playing_ = false;
    QTimer timer_;
    qint64 playStartMs_ = 0;
    double playStartTime_ = 0;
    QMap<QString, ViewState> freeViews_;
    QMap<QString, double> importProgress_;
    std::deque<QByteArray> undo_, redo_;
    QByteArray lastSnapshot_;
    bool dirty_ = false;

    Viewer* viewer_ = nullptr;
    Timeline* timeline_ = nullptr;
    ClipPanel* clipPanel_ = nullptr;
    QListWidget* mediaList_ = nullptr;
    QLabel* timeLabel_ = nullptr;
    QLabel* status_ = nullptr;
    QToolButton *playBtn_ = nullptr, *clipBtn_ = nullptr;
    QDoubleSpinBox* clipLen_ = nullptr;
    QButtonGroup* lenGroup_ = nullptr;
    QComboBox* aspect_ = nullptr;
    QComboBox* stab_ = nullptr;
    QDoubleSpinBox* stabSmooth_ = nullptr;
    QComboBox* transition_ = nullptr;
    QAction *actClipView_ = nullptr, *actFilmView_ = nullptr, *actUndo_ = nullptr, *actRedo_ = nullptr, *actSave_ = nullptr;
    QSlider* zoom_ = nullptr;
    Importer* importer_ = nullptr;
    class AudioPlayer* audio_ = nullptr;
    media::AudioBuffer filmMix_;
    QByteArray filmMixKey_;
    QCheckBox* sound_ = nullptr;
    QCheckBox* beatSnap_ = nullptr;
    struct ThumbJob {
        QString mediaId;
        int next = 0, count = 0;
        double interval = 1;
        QVector<QImage> images;
    };
    std::deque<ThumbJob> thumbJobs_;
    QTimer thumbTimer_;
};

} // namespace va::app
