#include "viewer.h"
#include <QImage>
#include <QMouseEvent>
#include <QPainter>
#include <QWheelEvent>
#include <cmath>
#include "settingsdialog.h"
#include "theme.h"
#include "core/geom.h"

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

std::vector<uint8_t> Viewer::renderClipGray(int clipIndex, double clipTime, int w, int h)
{
    std::vector<uint8_t> gray;
    if (!ready_ || !project_) return gray;
    makeCurrent();
    if (!thumbComp_) {
        thumbComp_ = std::make_unique<engine::Compositor>();
        std::string err;
        if (!thumbComp_->init(&err)) {
            thumbComp_.reset();
            doneCurrent();
            return gray;
        }
        thumbComp_->setProject(project_, cacheDir_, true, SettingsDialog::proxyLensSize(), false);
    }
    if (thumbComp_->outputWidth() != w || thumbComp_->outputHeight() != h) thumbComp_->setOutput(w, h, color::Output::SDR);
    ViewState v;
    v.kind = ViewKind::Equirect;
    v.fov = 360;
    std::string err;
    if (thumbComp_->renderClipView(size_t(clipIndex), clipTime, v, &err)) {
        std::vector<uint8_t> rgb;
        if (thumbComp_->readPixels8(rgb)) {
            gray.resize(size_t(w) * h);
            for (size_t i = 0; i < gray.size(); ++i) gray[i] = uint8_t((rgb[i * 3] * 77 + rgb[i * 3 + 1] * 150 + rgb[i * 3 + 2] * 29) >> 8);
        }
    }
    doneCurrent();
    return gray;
}

bool Viewer::directionAt(const QPoint& pos, const ViewState& view, dvec3& dirOut) const
{
    QRect r = imageRect();
    if (!r.contains(pos)) return false;
    double nx = (pos.x() - r.left()) / double(r.width()) * 2.0 - 1.0;
    double ny = (pos.y() - r.top()) / double(r.height()) * 2.0 - 1.0; // nach unten positiv (wie im Shader)
    double aspect = double(r.width()) / std::max(1, r.height());
    ViewKind rk = resolveViewKind(view.kind, view.fov);
    double hf = (rk == ViewKind::Flat || rk == ViewKind::Panini || rk == ViewKind::Cylindrical) ? engine::hfovForLongEdge(view.fov, r.width(), r.height()) : view.fov;
    hf = std::clamp(hf, 1.0, rk == ViewKind::Flat ? 160.0 : 360.0) * D2R;
    dvec3 d;
    switch (rk) {
    case ViewKind::Equirect: {
        double lon = nx * PI, lat = -ny * PI / 2;
        d = dvec3(std::sin(lon) * std::cos(lat), -std::sin(lat), std::cos(lon) * std::cos(lat));
        break;
    }
    case ViewKind::Fisheye:
    case ViewKind::Stereographic: {
        double qx = nx, qy = ny / aspect;
        double rr = std::hypot(qx, qy);
        double th = rk == ViewKind::Fisheye ? rr * hf * 0.5 : 2.0 * std::atan(rr * std::tan(hf * 0.25));
        if (th > PI) return false;
        double dx = rr > 1e-6 ? qx / rr : 0, dy = rr > 1e-6 ? qy / rr : 0;
        d = dvec3(std::sin(th) * dx, std::sin(th) * dy, std::cos(th));
        break;
    }
    case ViewKind::Panini: {
        double sc = 2.0 * std::tan(hf * 0.25);
        double x = nx * sc, y = ny / aspect * sc;
        double phi = 2.0 * std::atan(x * 0.5);
        double S = 2.0 / (1.0 + std::cos(phi));
        double th = std::atan(y / S);
        d = dvec3(std::cos(th) * std::sin(phi), std::sin(th), std::cos(th) * std::cos(phi));
        break;
    }
    case ViewKind::Cylindrical: {
        double phi = nx * hf * 0.5, th = std::atan(ny / aspect * hf * 0.5);
        d = dvec3(std::cos(th) * std::sin(phi), std::sin(th), std::cos(th) * std::cos(phi));
        break;
    }
    default: {
        double th = std::tan(hf / 2);
        d = glm::normalize(dvec3(nx * th, ny * th * r.height() / std::max(1, r.width()), 1.0));
    }
    }
    dirOut = v360(view.yaw, view.pitch, view.roll) * d;
    return true;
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
    glClearColor(theme::kBack.redF(), theme::kBack.greenF(), theme::kBack.blueF(), 1.f);
    glClear(GL_COLOR_BUFFER_BIT);
    if (mode_ == Mode::Empty) {
        QPainter p(this);
        p.setPen(theme::kText);
        QFont f = font();
        f.setPointSizeF(f.pointSizeF() * 1.5);
        p.setFont(f);
        p.drawText(rect().adjusted(0, -28, 0, -28), Qt::AlignCenter, "Videos hierher ziehen");
        p.setPen(theme::kMuted);
        p.setFont(font());
        p.drawText(rect().adjusted(0, 28, 0, 28), Qt::AlignCenter, "Insta360 (.insv), DJI (.osv), iPhone und andere (.mp4, .mov)");
        return;
    }
    glDisable(GL_BLEND); // QPainter (Leerzustand) lässt Mischen eingeschaltet
    if (!comp_ || !ready_ || !project_) return;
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
        if (!moved_) {
            emit clicked();
            emit clickedAt(e->pos());
        }
    }
}

void Viewer::wheelEvent(QWheelEvent* e)
{
    double steps = e->angleDelta().y() / 120.0;
    if (steps != 0) emit wheelFov(std::pow(1.1, -steps));
}

} // namespace va::app
