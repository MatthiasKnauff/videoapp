// Vorschau: zeigt ein Medium (freier Blick), einen Clip oder den Film zu einer Zeit.
// Rendert mit dem Compositor im GL-Kontext des Widgets; Ziehen = Blickrichtung, Mausrad = Sichtfeld.
#pragma once
#include <QOpenGLFunctions_3_3_Core>
#include <QOpenGLWidget>
#include <memory>
#include "core/project.h"
#include "engine/compositor.h"

namespace va::app {

class Viewer : public QOpenGLWidget, protected QOpenGLFunctions_3_3_Core {
    Q_OBJECT
public:
    enum class Mode { Empty, Media, Clip, Film };
    explicit Viewer(QWidget* parent = nullptr);
    ~Viewer() override;

    void setProject(Project* p, const QString& cacheDir);
    /// Seitenverhältnis der Ausgabe (Breite/Höhe); bestimmt die Rendergröße im Widget.
    void setAspect(double ar);
    void showMedia(const QString& mediaId, double srcTime, const ViewState& view, bool stab);
    void showClip(int clipIndex, double clipTime);
    void showFilm(double filmTime);
    void showNothing();
    /// Nach Änderungen am Projekt (Clips, Blick, Einstellungen) neu zeichnen.
    void refresh() { update(); }
    Mode mode() const { return mode_; }
    bool ready() const { return ready_; }
    QString lastError() const { return error_; }
    /// Rechteck des Bildes im Widget (Letterbox)
    QRect imageRect() const;
    /// Kleines gestitchtes Vorschaubild (eigener Compositor, stört die Wiedergabe nicht); leer bei Fehler.
    QImage renderThumbnail(const QString& mediaId, double srcTime, int w, int h);
    /// Rundumbild eines Clips (Graustufen, w × h, Blick yaw/pitch 0 im stabilisierten Bezugssystem des Clips)
    std::vector<uint8_t> renderClipGray(int clipIndex, double clipTime, int w, int h);
    /// Blickrichtung (im Bezugssystem vor Schwenk/Neigung des Blicks, d. h. „Welt“ des Clips) zu einer Widget-Position
    bool directionAt(const QPoint& pos, const ViewState& view, dvec3& dirOut) const;

signals:
    /// Benutzer hat im Bild gezogen: Änderung von Schwenk/Neigung in Grad
    void dragged(double dYawDeg, double dPitchDeg);
    void wheelFov(double factor);
    void clicked();
    void clickedAt(const QPoint& pos);

protected:
    void initializeGL() override;
    void paintGL() override;
    void resizeGL(int w, int h) override;
    void mousePressEvent(QMouseEvent* e) override;
    void mouseMoveEvent(QMouseEvent* e) override;
    void mouseReleaseEvent(QMouseEvent* e) override;
    void wheelEvent(QWheelEvent* e) override;

private:
    void updateOutputSize();
    std::unique_ptr<engine::Compositor> comp_, thumbComp_;
    Project* project_ = nullptr;
    QString cacheDir_;
    double aspect_ = 9.0 / 16.0;
    Mode mode_ = Mode::Empty;
    QString mediaId_;
    double time_ = 0;
    ViewState view_;
    bool stab_ = true;
    int clipIndex_ = -1;
    QString error_;
    QPoint lastPos_;
    bool dragging_ = false, moved_ = false;
    double curFov_ = 90;
    bool ready_ = false;
};

} // namespace va::app
