#include "timeline.h"
#include "theme.h"
#include <QMouseEvent>
#include <QPainter>
#include <QPainterPath>
#include <QWheelEvent>
#include <QFileInfo>
#include <cmath>

namespace va::app {

static const int kRuler = 20, kMusic = 26, kHandle = 7;

static QString fmtTime(double s)
{
    int m = int(s / 60);
    double r = s - m * 60;
    return QString("%1:%2").arg(m, 2, 10, QChar('0')).arg(r, 4, 'f', 1, QChar('0'));
}

Timeline::Timeline(QWidget* parent)
    : QWidget(parent)
{
    setMouseTracking(true);
    setMinimumHeight(120);
    setCursor(Qt::PointingHandCursor);
}

void Timeline::setProject(Project* p)
{
    project_ = p;
    rebuildBands();
    update();
}

void Timeline::setMode(Mode m)
{
    if (mode_ == m) return;
    mode_ = m;
    scroll_ = 0;
    rebuildBands();
    update();
}

void Timeline::setMedia(const QString& mediaId)
{
    if (mediaId_ == mediaId) return;
    mediaId_ = mediaId;
    scroll_ = 0;
    rebuildBands();
    update();
}

void Timeline::setTime(double t)
{
    time_ = t;
    // Abspielkopf im Sichtbereich halten
    double vis = width() / pxPerSec();
    if (t < scroll_ || t > scroll_ + vis) {
        scroll_ = std::max(0.0, t - vis * 0.2);
        clampScroll();
    }
    update();
}

void Timeline::setThumbnails(const Thumbnails& th)
{
    thumbs_[th.mediaId] = th;
    update();
}

void Timeline::setSelectedClip(const QString& id)
{
    selected_ = id;
    update();
}

void Timeline::setZoom(double z)
{
    z = std::clamp(z, 1.0, 60.0);
    if (std::abs(z - zoom_) < 1e-9) return;
    // um den Abspielkopf zoomen
    double anchorX = timeToX(time_);
    zoom_ = z;
    scroll_ = time_ - anchorX / pxPerSec();
    clampScroll();
    rebuildBands();
    update();
    emit zoomChanged(zoom_);
}

double Timeline::duration() const
{
    if (!project_) return 0;
    if (mode_ == Mode::Film) return std::max(project_->filmDuration(), 1.0);
    const MediaItem* m = project_->mediaById(mediaId_);
    return m ? std::max(m->duration, 0.1) : 0;
}

double Timeline::pxPerSec() const
{
    double d = duration();
    if (d <= 0) return 1;
    return std::max(1.0, width() - 2.0) / d * zoom_;
}

double Timeline::xToTime(double x) const { return scroll_ + (x - 1) / pxPerSec(); }
double Timeline::timeToX(double t) const { return 1 + (t - scroll_) * pxPerSec(); }

void Timeline::clampScroll()
{
    double vis = width() / pxPerSec();
    scroll_ = std::clamp(scroll_, 0.0, std::max(0.0, duration() - vis));
}

QRect Timeline::rulerRect() const { return QRect(0, 0, width(), kRuler); }
QRect Timeline::musicRect() const { return QRect(0, height() - kMusic, width(), kMusic); }
QRect Timeline::stripRect() const
{
    bool music = mode_ == Mode::Film && project_ && project_->music.has_value();
    return QRect(0, kRuler, width(), height() - kRuler - (music ? kMusic : 0));
}

void Timeline::rebuildBands()
{
    bands_.clear();
    if (!project_) return;
    if (mode_ == Mode::Clip) {
        for (const Clip& c : project_->clips) {
            if (c.mediaId != mediaId_) continue;
            Band b;
            b.id = c.id;
            b.t0 = c.start;
            b.t1 = c.end;
            bands_.push_back(b);
        }
    } else {
        for (size_t i = 0; i < project_->clips.size(); ++i) {
            Band b;
            b.id = project_->clips[i].id;
            b.t0 = project_->clipFilmStart(i);
            b.t1 = b.t0 + project_->clips[i].outLength();
            bands_.push_back(b);
        }
    }
    QRect sr = stripRect();
    for (Band& b : bands_) b.rect = QRectF(timeToX(b.t0), sr.top() + 2, (b.t1 - b.t0) * pxPerSec(), sr.height() - 4);
}

const Timeline::Band* Timeline::bandAt(const QPointF& p, int* edge) const
{
    for (const Band& b : bands_) {
        QRectF r = b.rect.adjusted(-kHandle, 0, kHandle, 0);
        if (!r.contains(p)) continue;
        if (edge) {
            if (p.x() < b.rect.left() + kHandle) *edge = -1;
            else if (p.x() > b.rect.right() - kHandle) *edge = 1;
            else *edge = 0;
        }
        return &b;
    }
    return nullptr;
}

void Timeline::resizeEvent(QResizeEvent*)
{
    clampScroll();
    rebuildBands();
}

void Timeline::leaveEvent(QEvent*)
{
    hovering_ = false;
    update();
}

void Timeline::paintEvent(QPaintEvent*)
{
    QPainter g(this);
    g.setRenderHint(QPainter::Antialiasing, true);
    g.fillRect(rect(), theme::kBack);
    rebuildBands();
    QRect sr = stripRect();
    double pps = pxPerSec();
    double dur = duration();

    // Lineal
    g.fillRect(rulerRect(), theme::kWindow);
    static const double steps[] = { 0.1, 0.2, 0.5, 1, 2, 5, 10, 15, 30, 60, 120, 300, 600 };
    double step = 600;
    for (double st : steps)
        if (st * pps >= 60) { step = st; break; }
    g.setPen(theme::kMuted);
    QFont f = g.font();
    f.setPointSizeF(8);
    g.setFont(f);
    for (double t = std::floor(scroll_ / step) * step; t <= scroll_ + width() / pps + step; t += step) {
        double x = timeToX(t);
        g.drawLine(QPointF(x, kRuler - 6), QPointF(x, kRuler));
        g.drawText(QPointF(x + 3, kRuler - 7), fmtTime(t));
    }

    // Streifen
    g.fillRect(sr, theme::kBack);
    if (!project_ || dur <= 0) {
        g.setPen(theme::kMuted);
        g.drawText(sr, Qt::AlignCenter, mode_ == Mode::Clip ? "Datei links auswählen – dann hier klicken, um Clips zu setzen" : "Noch keine Clips");
        return;
    }
    if (mode_ == Mode::Clip) {
        auto it = thumbs_.find(mediaId_);
        if (it != thumbs_.end() && !it->images.isEmpty()) {
            const Thumbnails& th = *it;
            int h = sr.height();
            for (int i = 0; i < th.images.size(); ++i) {
                double t0 = i * th.interval, t1 = (i + 1) * th.interval;
                double x0 = timeToX(t0), x1 = timeToX(t1);
                if (x1 < 0 || x0 > width()) continue;
                const QImage& im = th.images[i];
                double w = double(im.width()) * h / im.height();
                // Bilder nebeneinander, lückenlos: so viele wie in das Zeitfenster passen
                double x = x0;
                while (x < x1) {
                    g.drawImage(QRectF(x, sr.top(), std::min(w, x1 - x), h), im, QRectF(0, 0, std::min(w, x1 - x) / w * im.width(), im.height()));
                    x += w;
                }
            }
        }
        // Nicht verwendetes Material abdunkeln: hell bleibt, was im Film landet
        QPainterPath unused;
        unused.addRect(sr);
        for (const Band& b : bands_) {
            QPainterPath used;
            used.addRect(b.rect);
            unused -= used;
        }
        g.fillPath(unused, QColor(14, 16, 19, 165));
        // Clips als Rahmen mit Griffen
        for (const Band& b : bands_) {
            const QColor col = b.id == selected_ ? theme::kAccent : theme::kClip;
            g.setPen(QPen(col, 2));
            g.setBrush(Qt::NoBrush);
            g.drawRoundedRect(b.rect.adjusted(1, 1, -1, -1), 4, 4);
            for (double x : { b.rect.left(), b.rect.right() - kHandle }) {
                QPainterPath handle;
                handle.addRoundedRect(QRectF(x, b.rect.top(), kHandle, b.rect.height()), 3, 3);
                g.fillPath(handle, col);
                g.setPen(QPen(theme::kBack, 1));
                double cx = x + kHandle / 2.0, cy = b.rect.center().y();
                g.drawLine(QPointF(cx, cy - 8), QPointF(cx, cy + 8));
            }
            if (b.rect.width() > 60) {
                QRectF tag(b.rect.left() + kHandle + 4, b.rect.top() + 5, 40, 17);
                QPainterPath tp;
                tp.addRoundedRect(tag, 4, 4);
                g.fillPath(tp, QColor(14, 16, 19, 190));
                g.setPen(theme::kText);
                g.drawText(tag, Qt::AlignCenter, QString("%1 s").arg(b.t1 - b.t0, 0, 'f', 1));
            }
            // Keyframe-Marken (Blickführung) als kleine Dreiecke am unteren Rand
            if (const Clip* c = project_->clipById(b.id)) {
                if (c->keyframes.size() > 1 || (c->keyframes.size() == 1 && c->keyframes[0].t > 0.01)) {
                    for (const Keyframe& k : c->keyframes) {
                        double x = timeToX(b.t0 + c->srcAtOut(k.t));
                        QPainterPath tri;
                        tri.moveTo(x - 5, b.rect.bottom());
                        tri.lineTo(x + 5, b.rect.bottom());
                        tri.lineTo(x, b.rect.bottom() - 7);
                        g.fillPath(tri, QColor(255, 255, 255, 230));
                    }
                }
            }
        }
        // Vorschau der Klicklänge unter der Maus
        if (hovering_ && sr.contains(hover_.toPoint()) && !bandAt(hover_, nullptr)) {
            double len = project_->clipLength;
            double t = xToTime(hover_.x());
            double a = std::max(0.0, t - len / 2), b = std::min(dur, a + len);
            QRectF r(timeToX(a), sr.top() + 2, (b - a) * pps, sr.height() - 4);
            g.setPen(QPen(theme::kText, 1, Qt::DashLine));
            g.setBrush(Qt::NoBrush);
            g.drawRect(r);
        }
    } else {
        // Film: Clipblöcke mit Vorschaubild
        for (size_t i = 0; i < bands_.size(); ++i) {
            const Band& b = bands_[i];
            const Clip* c = project_->clipById(b.id);
            bool sel = b.id == selected_;
            QRectF r = b.rect;
            g.fillRect(r, theme::kField);
            if (c) {
                auto it = thumbs_.find(c->mediaId);
                if (it != thumbs_.end() && !it->images.isEmpty()) {
                    int idx = std::clamp(int(c->start / it->interval), 0, int(it->images.size()) - 1);
                    const QImage& im = it->images[idx];
                    double h = r.height() - 4;
                    double w = double(im.width()) * h / im.height();
                    double x = r.left() + 2;
                    while (x < r.right() - 2) {
                        double ww = std::min(w, r.right() - 2 - x);
                        g.drawImage(QRectF(x, r.top() + 2, ww, h), im, QRectF(0, 0, ww / w * im.width(), im.height()));
                        x += w;
                    }
                }
                const MediaItem* m = project_->mediaById(c->mediaId);
                g.setPen(Qt::white);
                g.fillRect(QRectF(r.left() + 2, r.top() + 2, std::min(r.width() - 4, 150.0), 16), QColor(0, 0, 0, 120));
                g.drawText(QRectF(r.left() + 5, r.top() + 2, std::min(r.width() - 6, 150.0), 16), Qt::AlignLeft | Qt::AlignVCenter, QString("%1 · %2 s").arg(m ? m->name.left(18) : "?").arg(c->outLength(), 0, 'f', 1));
            }
            g.setPen(QPen(sel ? theme::kAccent : theme::kLine, sel ? 2 : 1));
            g.setBrush(Qt::NoBrush);
            g.drawRect(r);
            // Übergang zum nächsten Clip
            if (c && i + 1 < bands_.size() && c->transition.type != "keiner") {
                double ov = std::min(c->transition.duration, std::min(c->outLength(), project_->clips[i + 1].outLength()) / 2);
                QRectF tr(timeToX(b.t1 - ov), r.top(), ov * pps, r.height());
                g.fillRect(tr, QColor(255, 255, 255, 60));
            }
        }
        if (project_->music) {
            QRect mr = musicRect();
            g.fillRect(mr, theme::kField);
            const MusicTrack& mt = *project_->music;
            g.setPen(theme::kMusic);
            g.drawText(mr.adjusted(6, 0, 0, 0), Qt::AlignLeft | Qt::AlignVCenter, QString("♪ %1%2").arg(mt.title.isEmpty() ? QFileInfo(mt.path).fileName() : mt.title).arg(mt.bpm > 0 ? QString("  %1 BPM").arg(mt.bpm, 0, 'f', 0) : ""));
            for (double bt : mt.beats) {
                double t = bt - mt.offset;
                if (t < scroll_ || t > scroll_ + width() / pps) continue;
                double x = timeToX(t);
                g.drawLine(QPointF(x, mr.bottom() - 6), QPointF(x, mr.bottom()));
            }
        }
    }
    // Abspielkopf
    double px = timeToX(time_);
    if (px >= 0 && px <= width()) {
        g.setPen(QPen(Qt::white, 2));
        g.drawLine(QPointF(px, 0), QPointF(px, height()));
        QPainterPath tri;
        tri.moveTo(px - 6, 0);
        tri.lineTo(px + 6, 0);
        tri.lineTo(px, 8);
        g.fillPath(tri, Qt::white);
    }
}

void Timeline::mousePressEvent(QMouseEvent* e)
{
    if (!project_) return;
    pressPos_ = e->position();
    moved_ = false;
    if (e->button() == Qt::MiddleButton || (e->button() == Qt::LeftButton && (e->modifiers() & Qt::ShiftModifier))) {
        drag_ = Drag::Scroll;
        pressScroll_ = scroll_;
        return;
    }
    if (e->button() != Qt::LeftButton) return;
    if (rulerRect().contains(e->position().toPoint())) {
        drag_ = Drag::Seek;
        emit seekRequested(std::clamp(xToTime(e->position().x()), 0.0, duration()));
        return;
    }
    int edge = 0;
    if (const Band* b = bandAt(e->position(), &edge)) {
        emit clipSelected(b->id);
        if (mode_ == Mode::Clip && edge != 0) {
            drag_ = edge < 0 ? Drag::EdgeLeft : Drag::EdgeRight;
            dragClip_ = b->id;
            dragStart_ = b->t0;
            dragEnd_ = b->t1;
            return;
        }
        drag_ = Drag::Seek;
        emit seekRequested(std::clamp(xToTime(e->position().x()), 0.0, duration()));
        return;
    }
    if (mode_ == Mode::Clip) {
        emit clickCut(std::clamp(xToTime(e->position().x()), 0.0, duration()));
    } else {
        drag_ = Drag::Seek;
        emit seekRequested(std::clamp(xToTime(e->position().x()), 0.0, duration()));
    }
}

void Timeline::mouseMoveEvent(QMouseEvent* e)
{
    hover_ = e->position();
    hovering_ = true;
    if ((e->position() - pressPos_).manhattanLength() > 3) moved_ = true;
    switch (drag_) {
    case Drag::Seek:
        emit seekRequested(std::clamp(xToTime(e->position().x()), 0.0, duration()));
        break;
    case Drag::Scroll:
        scroll_ = pressScroll_ - (e->position().x() - pressPos_.x()) / pxPerSec();
        clampScroll();
        break;
    case Drag::EdgeLeft:
    case Drag::EdgeRight: {
        double t = std::clamp(xToTime(e->position().x()), 0.0, duration());
        if (drag_ == Drag::EdgeLeft) dragStart_ = std::min(t, dragEnd_ - 0.2);
        else dragEnd_ = std::max(t, dragStart_ + 0.2);
        emit clipEdgesChanged(dragClip_, dragStart_, dragEnd_, false);
        break;
    }
    default: {
        int edge = 0;
        const Band* b = bandAt(e->position(), &edge);
        setCursor(b && edge != 0 && mode_ == Mode::Clip ? Qt::SizeHorCursor : Qt::PointingHandCursor);
    }
    }
    update();
}

void Timeline::mouseReleaseEvent(QMouseEvent*)
{
    if (drag_ == Drag::EdgeLeft || drag_ == Drag::EdgeRight) emit clipEdgesChanged(dragClip_, dragStart_, dragEnd_, true);
    drag_ = Drag::None;
    update();
}

void Timeline::wheelEvent(QWheelEvent* e)
{
    double steps = e->angleDelta().y() / 120.0;
    if (e->modifiers() & Qt::ControlModifier) {
        setZoom(zoom_ * std::pow(1.25, steps));
    } else {
        double d = (e->angleDelta().x() != 0 ? e->angleDelta().x() : e->angleDelta().y()) / 120.0;
        scroll_ -= d * (width() / pxPerSec()) * 0.15;
        clampScroll();
        update();
    }
}

} // namespace va::app
