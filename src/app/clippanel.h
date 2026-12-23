// Clip-Einstellungen: Blick (Art, Schwenk/Neigung/Horizont/Sichtfeld, Keyframes), Tempo, Spiegeln,
// Stabilisierung, Übergang, Farbe, Lautstärke.
#pragma once
#include <QWidget>
#include "core/project.h"

class QComboBox;
class QDoubleSpinBox;
class QSlider;
class QCheckBox;
class QLabel;
class QListWidget;
class QPushButton;
class QGroupBox;

namespace va::app {

class ClipPanel : public QWidget {
    Q_OBJECT
public:
    explicit ClipPanel(QWidget* parent = nullptr);
    /// Anzeige für diesen Clip (nullptr = keiner gewählt); clipTime = aktuelle Zeit im Clip (für Keyframes)
    void setClip(Project* p, Clip* c, double clipTime);
    void setClipTime(double t);
    /// Werte aus dem Clip in die Regler übernehmen (nach Änderung von außen, z. B. Ziehen im Bild)
    void syncFromClip();

signals:
    void changed(bool finished);        // Clip wurde geändert (finished: Bearbeitung abgeschlossen → Undo-Schritt)
    void deleteRequested();
    void keyframeSelected(double t);    // zu Keyframe springen
    void trackRequested();              // Motivverfolgung starten (nächster Klick ins Bild = Motiv)

private:
    void build();
    Keyframe* currentKeyframe();
    Keyframe* ensureKeyframeAt(double t);
    void applyView(bool finished);
    void applyTemplate(const QString& name);
    void refreshKeyframes();
    void setEnabledAll(bool on);

    Project* project_ = nullptr;
    Clip* clip_ = nullptr;
    double clipTime_ = 0;
    bool syncing_ = false;

    QLabel* title_ = nullptr;
    QComboBox* kind_ = nullptr;
    QComboBox* templates_ = nullptr;
    QSlider *yaw_ = nullptr, *pitch_ = nullptr, *roll_ = nullptr, *fov_ = nullptr;
    QLabel *yawL_ = nullptr, *pitchL_ = nullptr, *rollL_ = nullptr, *fovL_ = nullptr;
    QListWidget* keys_ = nullptr;
    QPushButton *addKey_ = nullptr, *delKey_ = nullptr;
    QComboBox* easing_ = nullptr;
    QComboBox* speed_ = nullptr;
    QListWidget* rampList_ = nullptr;
    QDoubleSpinBox* rampSpeed_ = nullptr;
    QPushButton *rampAdd_ = nullptr, *rampDel_ = nullptr, *rampClear_ = nullptr;
    void refreshRamp();
    QCheckBox* mirror_ = nullptr;
    QComboBox* stab_ = nullptr;
    QComboBox* transition_ = nullptr;
    QDoubleSpinBox* transDur_ = nullptr;
    QSlider *bright_ = nullptr, *contrast_ = nullptr, *sat_ = nullptr, *expo_ = nullptr, *gain_ = nullptr, *sharp_ = nullptr, *denoise_ = nullptr;
    QPushButton* del_ = nullptr;
    QWidget* body_ = nullptr;
};

} // namespace va::app
