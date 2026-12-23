// Zeitleiste: Clip-Ansicht (Filmstreifen eines Mediums mit Klick-Schnitt und ziehbaren Clipgrenzen)
// und Film-Ansicht (alle Clips nacheinander mit Übergängen und Musikspur).
#pragma once
#include <QMap>
#include <QWidget>
#include "core/project.h"
#include "importer.h"

namespace va::app {

class Timeline : public QWidget {
    Q_OBJECT
public:
    enum class Mode { Clip, Film };
    explicit Timeline(QWidget* parent = nullptr);

    void setProject(Project* p);
    void setMode(Mode m);
    Mode mode() const { return mode_; }
    void setMedia(const QString& mediaId);
    QString mediaId() const { return mediaId_; }
    void setTime(double t);
    double time() const { return time_; }
    void setThumbnails(const Thumbnails& th);
    void clearThumbnails(const QString& mediaId) { thumbs_.remove(mediaId); update(); }
    void setSelectedClip(const QString& id);
    QString selectedClip() const { return selected_; }
    void setZoom(double z);
    double zoom() const { return zoom_; }
    /// Gesamtdauer der aktuellen Ansicht (Medium bzw. Film)
    double duration() const;
    QSize sizeHint() const override { return QSize(800, 150); }
    QSize minimumSizeHint() const override { return QSize(300, 120); }

signals:
    void seekRequested(double t);
    void clickCut(double t);                 // Klick-Schnitt an Quellzeit t (Clip-Ansicht)
    void clipSelected(const QString& id);
    void clipEdgesChanged(const QString& id, double start, double end, bool done);
    void zoomChanged(double z);

protected:
    void paintEvent(QPaintEvent*) override;
    void mousePressEvent(QMouseEvent* e) override;
    void mouseMoveEvent(QMouseEvent* e) override;
    void mouseReleaseEvent(QMouseEvent* e) override;
    void wheelEvent(QWheelEvent* e) override;
    void resizeEvent(QResizeEvent*) override;
    void leaveEvent(QEvent*) override;

private:
    struct Band {                           // Clip auf der Leiste
        QString id;
        double t0 = 0, t1 = 0;              // Zeiten in der Ansicht
        QRectF rect;
    };
    void rebuildBands();
    double xToTime(double x) const;
    double timeToX(double t) const;
    double pxPerSec() const;
    void clampScroll();
    QRect rulerRect() const;
    QRect stripRect() const;
    QRect musicRect() const;
    const Band* bandAt(const QPointF& p, int* edge) const; // edge: -1 links, 1 rechts, 0 innen

    Project* project_ = nullptr;
    Mode mode_ = Mode::Clip;
    QString mediaId_;
    double time_ = 0;
    QMap<QString, Thumbnails> thumbs_;
    QString selected_;
    double zoom_ = 1;
    double scroll_ = 0;                     // sichtbarer Anfang (s)
    std::vector<Band> bands_;
    // Maus
    enum class Drag { None, Seek, EdgeLeft, EdgeRight, Scroll };
    Drag drag_ = Drag::None;
    QString dragClip_;
    double dragStart_ = 0, dragEnd_ = 0;
    QPointF pressPos_;
    double pressScroll_ = 0;
    bool moved_ = false;
    QPointF hover_;
    bool hovering_ = false;
};

} // namespace va::app
