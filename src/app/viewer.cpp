#include "viewer.h"
#include <QImage>
#include <QMouseEvent>
#include <QPainter>
#include <QWheelEvent>
#include <cmath>
#include "settingsdialog.h"

namespace va::app {

Viewer::Viewer(QWidget* parent)
    : QOpenGLWidget(parent)
{
    setMinimumSize(240, 320);
    setMouseTracking(false);
    setFocusPolicy(Qt::StrongFocus);
}

Viewer::~Viewer()
{
    makeCurrent();
    comp_.reset();
    thumbComp_.reset();
    doneCurrent();
}

QImage Viewer::renderThumbnail(const QString& mediaId, double srcTime, int w, int h)
{
    if (!ready_ || !project_) return QImage();
    makeCurrent();
    if (!thumbComp_) {
        thumbComp_ = std::make_unique<engine::Compositor>();
        std::string err;
        if (!thumbComp_->init(&err)) {
            thumbComp_.reset();
            doneCurrent();
            return QImage();
        }
        thumbComp_->setProject(project_, cacheDir_, true, SettingsDialog::proxyLensSize(), false);
        thumbComp_->setOutput(w, h, color::Output::SDR);
    }
    if (thumbComp_->outputWidth() != w || thumbComp_->outputHeight() != h) thumbComp_->setOutput(w, h, color::Output::SDR);
    ViewState v;
    v.kind = ViewKind::Auto;
    v.fov = 120;
    std::string err;
    QImage img;
    if (thumbComp_->renderMedia(mediaId, srcTime, v, project_->stabDefault != StabMode::Off, &err)) {
        std::vector<uint8_t> rgb;
        if (thumbComp_->readPixels8(rgb)) img = QImage(rgb.data(), w, h, w * 3, QImage::Format_RGB888).copy();
    }
    doneCurrent();
    return img;
}

void Viewer::setProject(Project* p, const QString& cacheDir)
{
    project_ = p;
    cacheDir_ = cacheDir;
    if (comp_ && ready_) {
        makeCurrent();
        comp_->setProject(p, cacheDir, true, SettingsDialog::proxyLensSize(), SettingsDialog::hwaccel());
        if (thumbComp_) thumbComp_->setProject(p, cacheDir, true, SettingsDialog::proxyLensSize(), false);
        doneCurrent();
    }
    update();
}

void Viewer::setAspect(double ar)
{
    aspect_ = ar > 0 ? ar : 9.0 / 16.0;
    updateOutputSize();
    update();
}

void Viewer::showMedia(const QString& mediaId, double srcTime, const ViewState& view, bool stab)
{
    mode_ = Mode::Media;
    mediaId_ = mediaId;
    time_ = srcTime;
    view_ = view;
    stab_ = stab;
    curFov_ = view.fov;
    update();
}

void Viewer::showClip(int clipIndex, double clipTime)
{
    mode_ = Mode::Clip;
    clipIndex_ = clipIndex;
    time_ = clipTime;
    update();
}

void Viewer::showFilm(double filmTime)
{
    mode_ = Mode::Film;
    time_ = filmTime;
    update();
}

void Viewer::showNothing()
{
    mode_ = Mode::Empty;
    update();
}

QRect Viewer::imageRect() const
{
    int w = width(), h = height();
    int iw = w, ih = int(std::lround(w / aspect_));
    if (ih > h) {
        ih = h;
        iw = int(std::lround(h * aspect_));
    }
    return QRect((w - iw) / 2, (h - ih) / 2, iw, ih);
}

void Viewer::updateOutputSize()
{
    if (!comp_ || !ready_) return;
    // Rendergröße: Widgetgröße (in Gerätepixeln), lange Kante höchstens 1440
    QRect r = imageRect();
    double dpr = devicePixelRatioF();
    int w = std::max(16, int(r.width() * dpr)), h = std::max(16, int(r.height() * dpr));
    int longEdge = std::max(w, h);
    if (longEdge > 1440) {
        double f = 1440.0 / longEdge;
        w = int(w * f);
        h = int(h * f);
    }
    w = w / 2 * 2;
    h = h / 2 * 2;
    comp_->setOutput(w, h, color::Output::SDR);
}

void Viewer::initializeGL()
{
    initializeOpenGLFunctions();
    comp_ = std::make_unique<engine::Compositor>();
    std::string err;
    if (!comp_->init(&err)) {
        error_ = QString::fromStdString(err);
        comp_.reset();
        return;
    }
    ready_ = true;
    if (project_) comp_->setProject(project_, cacheDir_, true, SettingsDialog::proxyLensSize(), SettingsDialog::hwaccel());
    updateOutputSize();
}

void Viewer::resizeGL(int, int)
{
    updateOutputSize();
}

void Viewer::paintGL()
{
    glBindFramebuffer(GL_FRAMEBUFFER, defaultFramebufferObject());
    glViewport(0, 0, int(width() * devicePixelRatioF()), int(height() * devicePixelRatioF()));
    glClearColor(0.11f, 0.11f, 0.12f, 1.f);
    glClear(GL_COLOR_BUFFER_BIT);
    if (!comp_ || !ready_ || !project_ || mode_ == Mode::Empty) return;
    std::string err;
    bool ok = false;
    switch (mode_) {
    case Mode::Media: ok = comp_->renderMedia(mediaId_, time_, view_, stab_, &err); break;
    case Mode::Clip: ok = clipIndex_ >= 0 && size_t(clipIndex_) < project_->clips.size() && comp_->renderClip(size_t(clipIndex_), time_, &err); break;
    case Mode::Film: ok = comp_->renderFilm(time_, &err); break;
    default: break;
    }
    error_ = ok ? QString() : QString::fromStdString(err);
    if (!ok) return;
    // Ergebnis in das Fenster kopieren (Letterbox)
    QRect r = imageRect();
    double dpr = devicePixelRatioF();
    int x0 = int(r.left() * dpr), y0 = int((height() - r.bottom() - 1) * dpr);
    int x1 = int((r.right() + 1) * dpr), y1 = int((height() - r.top()) * dpr);
    glBindFramebuffer(GL_READ_FRAMEBUFFER, comp_->outputFbo());
    glBindFramebuffer(GL_DRAW_FRAMEBUFFER, defaultFramebufferObject());
    glBlitFramebuffer(0, 0, comp_->outputWidth(), comp_->outputHeight(), x0, y0, x1, y1, GL_COLOR_BUFFER_BIT, GL_LINEAR);
    glBindFramebuffer(GL_FRAMEBUFFER, defaultFramebufferObject());
}

void Viewer::mousePressEvent(QMouseEvent* e)
{
    if (e->button() == Qt::LeftButton) {
        dragging_ = true;
        moved_ = false;
        lastPos_ = e->pos();
    }
}

void Viewer::mouseMoveEvent(QMouseEvent* e)
{
    if (!dragging_) return;
    QPoint d = e->pos() - lastPos_;
    lastPos_ = e->pos();
    if (d.manhattanLength() > 0) moved_ = true;
    // Grad je Pixel: Sichtfeld über die Bildbreite
    QRect r = imageRect();
    double degPerPx = curFov_ / std::max(1, std::max(r.width(), r.height()));
    emit dragged(-d.x() * degPerPx, d.y() * degPerPx);
}

void Viewer::mouseReleaseEvent(QMouseEvent* e)
{
    if (e->button() == Qt::LeftButton) {
        dragging_ = false;
        if (!moved_) emit clicked();
    }
}

void Viewer::wheelEvent(QWheelEvent* e)
{
    double steps = e->angleDelta().y() / 120.0;
    if (steps != 0) emit wheelFov(std::pow(1.1, -steps));
}

} // namespace va::app
