#include "compositor.h"
#include <QFile>
#include <QOpenGLContext>
#include <algorithm>
#include <cmath>
#include <thread>

namespace va::engine {

/// Keyframe-Blickwinkel bezieht sich auf die lange Bildkante (Querformat: Breite, Hochformat: Höhe);
/// der Stitcher erwartet den horizontalen Winkel. Für Rundum-/Planet-Projektionen bleibt der Wert unverändert.
double hfovForLongEdge(double fovDeg, int w, int h)
{
    if (w >= h || fovDeg <= 0 || fovDeg >= 170) return fovDeg;
    double t = std::tan(fovDeg * 0.5 * D2R) * (double(w) / h);
    return 2.0 * std::atan(t) * R2D;
}

} // namespace va::engine

namespace va::engine {

// ------------------------------------------------------------ ClipPlayer

bool ClipPlayer::open(const std::shared_ptr<Source>& src, const QString& proxyPath, bool hwaccel)
{
    src_ = src;
    const MediaItem& m = src->item;
    bool dual = m.kind == MediaKind::DualFisheye;
    proxy_ = !proxyPath.isEmpty() && QFile::exists(proxyPath);
    if (proxy_) {
        dec_[0] = std::make_unique<media::VideoDecoder>();
        auto pr = media::probe(proxyPath.toStdString());
        if (pr.video.empty() || !dec_[0]->open(proxyPath.toStdString(), pr.video[0].index, false)) {
            proxy_ = false;
        } else {
            n_ = 1;
            sbs_ = dual;
            fps_ = dec_[0]->fps();
            return true;
        }
    }
    n_ = dual && !m.sideBySide ? 2 : 1;
    sbs_ = dual && m.sideBySide;
    for (int i = 0; i < n_; ++i) {
        dec_[i] = std::make_unique<media::VideoDecoder>();
        if (!dec_[i]->open(m.path.toStdString(), m.trackIndex[i], hwaccel)) {
            if (!hwaccel || !dec_[i]->open(m.path.toStdString(), m.trackIndex[i], false)) return false;
        }
    }
    fps_ = dec_[0]->fps();
    return true;
}

bool ClipPlayer::frameAt(double t, bool& changed)
{
    changed = false;
    double step = 1.0 / std::max(1.0, fps_);
    // am Dateiende das letzte Bild zeigen (Spulen genau ans Ende liefert sonst kein Bild)
    double last = src_ && src_->item.duration > 0 ? std::max(0.0, src_->item.duration - 0.75 * step) : t;
    t = std::clamp(t, 0.0, last);
    bool need = lastPts_ < 0 || t < lastPts_ - 0.25 * step || t > lastPts_ + 3.0 * step;
    if (!need && t < lastPts_ + step * 0.75) return true; // dasselbe Bild
    if (need) {
        for (int i = 0; i < n_; ++i)
            if (!dec_[i]->seek(t)) return false;
        lastPts_ = -1;
    }
    for (int guard = 0; guard < 400; ++guard) {
        media::Frame tmp[2];
        bool ok[2] = { true, true };
        if (n_ == 2) {
            // beide Objektivspuren parallel decodieren (eigene Decoder, kein gemeinsamer Zustand)
            std::thread th([&] { ok[1] = dec_[1]->next(tmp[1]); });
            ok[0] = dec_[0]->next(tmp[0]);
            th.join();
        } else {
            ok[0] = dec_[0]->next(tmp[0]);
        }
        for (int i = 0; i < n_; ++i) {
            if (!ok[i]) {
                if (lastPts_ >= 0) return true; // Ende: letztes Bild behalten
                return false;
            }
        }
        for (int i = 0; i < n_; ++i) frames_[i] = std::move(tmp[i]);
        lastPts_ = frames_[0].pts;
        changed = true;
        if (lastPts_ + step * 0.75 > t) return true;
    }
    return true;
}

// ------------------------------------------------------------ Compositor

static const char* BLEND_VERT = R"GLSL(#version 330 core
out vec2 vUv;
void main() { vec2 p = vec2(float((gl_VertexID << 1) & 2), float(gl_VertexID & 2)); vUv = p; gl_Position = vec4(p * 2.0 - 1.0, 0.0, 1.0); }
)GLSL";

static const char* BLEND_FRAG = R"GLSL(#version 330 core
in vec2 vUv;
out vec4 fragColor;
uniform sampler2D uA, uB;
uniform float uP, uAspect, uSharp;
uniform vec2 uPx;          // 1 / Ausgabegröße
uniform int uType;
vec3 sharpen(sampler2D t, vec2 uv, float k) {
  vec3 c = texture(t, uv).rgb;
  if (k <= 0.0) return c;
  vec3 blur = (texture(t, uv + vec2(uPx.x, 0.0)).rgb + texture(t, uv - vec2(uPx.x, 0.0)).rgb
             + texture(t, uv + vec2(0.0, uPx.y)).rgb + texture(t, uv - vec2(0.0, uPx.y)).rgb) * 0.25;
  return clamp(c + k * (c - blur), 0.0, 1.0);
}
void main() {
  vec3 a = sharpen(uA, vUv, uSharp);
  vec3 b = sharpen(uB, vUv, uSharp);
  float p = clamp(uP, 0.0, 1.0);
  vec3 c = b;
  if (uType == 1) c = mix(a, b, p);
  else if (uType == 2) c = p < 0.5 ? a * (1.0 - 2.0 * p) : b * (2.0 * p - 1.0);
  else if (uType == 3) c = p < 0.5 ? mix(a, vec3(1.0), 2.0 * p) : mix(vec3(1.0), b, 2.0 * p - 1.0);
  else if (uType == 4) c = vUv.x < p ? b : a;
  else if (uType == 5) c = vUv.x > 1.0 - p ? b : a;
  else if (uType == 6) c = vUv.y > 1.0 - p ? b : a;
  else if (uType == 7) c = vUv.y < p ? b : a;
  else if (uType == 8) { vec2 uv = (vUv - 0.5) / (1.0 + 0.4 * p) + 0.5; vec3 az = texture(uA, uv).rgb; c = mix(az, b, smoothstep(0.3, 1.0, p)); }
  else if (uType == 9) { vec2 d = (vUv - 0.5) * vec2(uAspect, 1.0); float r = length(d) / length(vec2(0.5 * uAspect, 0.5)); c = r < p ? b : a; }
  else if (uType == 10) { float s = smoothstep(0.35, 0.65, p); c = mix(a, b, s); }
  fragColor = vec4(c, 1.0);
}
)GLSL";

static const char* POST_FRAG = R"GLSL(#version 330 core
in vec2 vUv;
out vec4 fragColor;
uniform sampler2D uCur, uPrev;
uniform float uStrength;   // 0 … 1
uniform int uHasPrev;
uniform vec2 uPx;
float luma(vec3 c) { return dot(c, vec3(0.2627, 0.6780, 0.0593)); }
void main() {
  vec3 c = texture(uCur, vUv).rgb;
  float sigma = mix(0.006, 0.05, uStrength);          // angenommene Rauschamplitude (codierte Werte 0..1)
  // räumlich: bilaterales 5×5-Filter (Kanten bleiben)
  vec3 acc = vec3(0.0); float ws = 0.0;
  float lc = luma(c);
  for (int j = -2; j <= 2; ++j)
    for (int i = -2; i <= 2; ++i) {
      vec3 s = texture(uCur, vUv + vec2(float(i), float(j)) * uPx).rgb;
      float d = (luma(s) - lc) / sigma;              // Helligkeitsabstand entscheidet (robust gegen Farbrauschen)
      float w = exp(-0.5 * d * d) * exp(-0.15 * float(i * i + j * j));
      acc += s * w; ws += w;
    }
  vec3 sp = acc / ws;
  vec3 o = mix(c, sp, 0.8 * uStrength);
  // zeitlich: mit dem Vorbild mitteln, wo sich nichts bewegt
  if (uHasPrev == 1) {
    vec3 p = texture(uPrev, vUv).rgb;
    float d = (luma(p) - luma(o)) / (2.0 * sigma);
    float w = exp(-d * d);
    o = mix(o, p, 0.6 * w * uStrength);
  }
  fragColor = vec4(o, 1.0);
}
)GLSL";

Compositor::Compositor() = default;
Compositor::~Compositor()
{
    if (QOpenGLContext::currentContext() && vao_) {
        glDeleteVertexArrays(1, &vao_);
        if (blendProg_) glDeleteProgram(blendProg_);
        for (Target* t : { &a_, &b_ }) {
            if (t->fbo) glDeleteFramebuffers(1, &t->fbo);
            if (t->tex) glDeleteTextures(1, &t->tex);
        }
        if (outFbo_) glDeleteFramebuffers(1, &outFbo_);
        if (outTex_) glDeleteTextures(1, &outTex_);
        if (finalFbo_) glDeleteFramebuffers(1, &finalFbo_);
        if (finalTex_) glDeleteTextures(1, &finalTex_);
        if (histTex_) glDeleteTextures(1, &histTex_);
        if (postProg_) glDeleteProgram(postProg_);
    }
    stitchers_.clear();
}

static GLuint compileProg(QOpenGLFunctions_3_3_Core* gl, const char* vs, const char* fs, std::string& err)
{
    auto sh = [&](GLenum t, const char* src) {
        GLuint s = gl->glCreateShader(t);
        gl->glShaderSource(s, 1, &src, nullptr);
        gl->glCompileShader(s);
        GLint ok = 0;
        gl->glGetShaderiv(s, GL_COMPILE_STATUS, &ok);
        if (!ok) {
            char buf[2048];
            GLsizei n = 0;
            gl->glGetShaderInfoLog(s, sizeof buf, &n, buf);
            err.assign(buf, size_t(n));
            gl->glDeleteShader(s);
            return GLuint(0);
        }
        return s;
    };
    GLuint v = sh(GL_VERTEX_SHADER, vs);
    if (!v) return 0;
    GLuint f = sh(GL_FRAGMENT_SHADER, fs);
    if (!f) return 0;
    GLuint p = gl->glCreateProgram();
    gl->glAttachShader(p, v);
    gl->glAttachShader(p, f);
    gl->glLinkProgram(p);
    gl->glDeleteShader(v);
    gl->glDeleteShader(f);
    return p;
}

bool Compositor::init(std::string* error)
{
    if (!initializeOpenGLFunctions()) {
        if (error) *error = "OpenGL 3.3 nicht verfügbar";
        return false;
    }
    glGenVertexArrays(1, &vao_);
    std::string err;
    blendProg_ = compileProg(this, BLEND_VERT, BLEND_FRAG, err);
    if (!blendProg_) {
        if (error) *error = "Übergangs-Shader: " + err;
        return false;
    }
    postProg_ = compileProg(this, BLEND_VERT, POST_FRAG, err);
    if (!postProg_) {
        if (error) *error = "Entrausch-Shader: " + err;
        return false;
    }
    glGenFramebuffers(1, &outFbo_);
    glGenTextures(1, &outTex_);
    glGenFramebuffers(1, &finalFbo_);
    glGenTextures(1, &finalTex_);
    glGenTextures(1, &histTex_);
    resultFbo_ = outFbo_;
    resultTex_ = outTex_;
    return true;
}

bool Compositor::denoisePass(const QString& key, double time, double fps)
{
    if (denoise_ <= 0.001) {
        resultFbo_ = outFbo_;
        resultTex_ = outTex_;
        histValid_ = false;
        return true;
    }
    // Texturen für das Endbild und das Vorbild
    if (finalW_ != outW_ || finalH_ != outH_) {
        for (GLuint t : { finalTex_, histTex_ }) {
            glBindTexture(GL_TEXTURE_2D, t);
            glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
            glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
            glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
            glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
            glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA16, outW_, outH_, 0, GL_RGBA, GL_UNSIGNED_SHORT, nullptr);
        }
        finalW_ = outW_;
        finalH_ = outH_;
        histValid_ = false;
    }
    // Vorbild nur, wenn dieses Bild unmittelbar auf das vorige folgt (gleicher Clip/Film, ein bis zwei Bildabstände)
    double dt = time - histTime_;
    bool usePrev = histValid_ && histKey_ == key && dt > 0 && dt < 2.5 / std::max(1.0, fps);
    glBindFramebuffer(GL_FRAMEBUFFER, finalFbo_);
    glFramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, finalTex_, 0);
    glViewport(0, 0, outW_, outH_);
    glUseProgram(postProg_);
    glActiveTexture(GL_TEXTURE0);
    glBindTexture(GL_TEXTURE_2D, outTex_);
    glUniform1i(glGetUniformLocation(postProg_, "uCur"), 0);
    glActiveTexture(GL_TEXTURE1);
    glBindTexture(GL_TEXTURE_2D, histTex_);
    glUniform1i(glGetUniformLocation(postProg_, "uPrev"), 1);
    glUniform1f(glGetUniformLocation(postProg_, "uStrength"), float(std::clamp(denoise_, 0.0, 1.0)));
    glUniform1i(glGetUniformLocation(postProg_, "uHasPrev"), usePrev ? 1 : 0);
    glUniform2f(glGetUniformLocation(postProg_, "uPx"), 1.0f / std::max(1, outW_), 1.0f / std::max(1, outH_));
    glBindVertexArray(vao_);
    glDrawArrays(GL_TRIANGLES, 0, 3);
    glBindVertexArray(0);
    // Endbild wird zum Vorbild des nächsten Bildes (Texturen tauschen)
    std::swap(finalTex_, histTex_);
    glFramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, histTex_, 0); // histTex_ hält jetzt das Endbild
    glBindFramebuffer(GL_FRAMEBUFFER, 0);
    resultFbo_ = finalFbo_;
    resultTex_ = histTex_;
    histValid_ = true;
    histKey_ = key;
    histTime_ = time;
    return true;
}

void Compositor::setProject(const Project* p, const QString& cacheDir, bool proxyMode, int proxyLensSize, bool hwaccel)
{
    project_ = p;
    cacheDir_ = cacheDir;
    proxyMode_ = proxyMode;
    proxyLens_ = proxyLensSize;
    hwaccel_ = hwaccel;
}

void Compositor::setOutput(int w, int h, color::Output out)
{
    outW_ = w;
    outH_ = h;
    output_ = out;
}

bool Compositor::ensureTarget(Target& t, int w, int h)
{
    if (t.fbo && t.w == w && t.h == h) return true;
    if (!t.fbo) glGenFramebuffers(1, &t.fbo);
    if (!t.tex) glGenTextures(1, &t.tex);
    glBindTexture(GL_TEXTURE_2D, t.tex);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
    glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA16, w, h, 0, GL_RGBA, GL_UNSIGNED_SHORT, nullptr);
    glBindFramebuffer(GL_FRAMEBUFFER, t.fbo);
    glFramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, t.tex, 0);
    bool ok = glCheckFramebufferStatus(GL_FRAMEBUFFER) == GL_FRAMEBUFFER_COMPLETE;
    glBindFramebuffer(GL_FRAMEBUFFER, 0);
    t.w = w;
    t.h = h;
    return ok;
}

std::shared_ptr<Source> Compositor::source(const QString& mediaId)
{
    auto it = sources_.find(mediaId);
    if (it != sources_.end()) return it->second;
    if (!project_) return nullptr;
    const MediaItem* m = project_->mediaById(mediaId);
    if (!m) return nullptr;
    QString err;
    auto s = loadSource(*m, &err);
    if (!s) {
        error_ = err.toStdString();
        return nullptr;
    }
    sources_[mediaId] = s;
    return s;
}

std::shared_ptr<ClipPlayer> Compositor::player(const QString& mediaId)
{
    auto it = players_.find(mediaId);
    if (it != players_.end()) return it->second;
    auto src = source(mediaId);
    if (!src) return nullptr;
    auto p = std::make_shared<ClipPlayer>();
    QString proxy = proxyMode_ ? (src->item.proxyPath.isEmpty() ? proxyPathFor(src->item, cacheDir_, proxyLens_) : src->item.proxyPath) : QString();
    if (!p->open(src, proxy, hwaccel_)) {
        error_ = "Datei konnte nicht decodiert werden: " + src->item.name.toStdString();
        return nullptr;
    }
    players_[mediaId] = p;
    return p;
}

render::Stitcher& Compositor::stitcherFor(const std::shared_ptr<Source>& src, const ClipPlayer& pl)
{
    const MediaItem& m = src->item;
    QString key = QString("%1|%2|%3|%4|%5|%6|%7|%8|%9|%10|%11|%12").arg(m.adjust.rot2[0]).arg(m.adjust.rot2[1]).arg(m.adjust.rot2[2]).arg(m.adjust.fscale[0]).arg(m.adjust.fscale[1]).arg(m.adjust.gain[0]).arg(m.adjust.gain[1]).arg(m.adjust.blendDeg).arg(pl.lensWidth()).arg(pl.lensHeight()).arg(m.lutPath).arg(int(m.kind));
    auto it = stitchers_.find(m.id);
    if (it == stitchers_.end() || stitcherKey_[m.id] != key) {
        auto st = std::make_unique<render::Stitcher>();
        std::string err;
        st->init(&err);
        if (m.kind == MediaKind::DualFisheye) {
            Rig rig = src->rig ? *src->rig : Rig::ideal(pl.lensWidth(), 200);
            st->setRig(rig, m.adjust, pl.lensWidth(), pl.lensHeight(), &err);
        } else {
            st->setSingle(m.kind == MediaKind::Equirect ? render::SingleKind::Equirect : render::SingleKind::Flat, pl.lensWidth(), pl.lensHeight(), &err);
        }
        if (!m.lutPath.isEmpty()) st->loadLut(m.lutPath.toStdString());
        if (!err.empty()) error_ = err;
        stitchers_[m.id] = std::move(st);
        stitcherKey_[m.id] = key;
    }
    return *stitchers_[m.id];
}

const Stabilizer* Compositor::stabFor(const QString& key, const std::shared_ptr<Source>& src, StabMode mode, double smooth, double t0, double t1)
{
    if (mode == StabMode::Off || !src->stabilizable() || src->item.kind != MediaKind::DualFisheye) return nullptr;
    QString sig = QString("%1|%2|%3|%4|%5").arg(t0).arg(t1).arg(int(mode)).arg(smooth).arg(src->item.adjust.heading);
    auto it = stabs_.find(key);
    if (it != stabs_.end() && stabKey_[key] == sig) return it->second.get();
    StabSettings ss;
    ss.mode = mode;
    ss.smoothSec = smooth;
    auto st = std::make_unique<Stabilizer>(&src->attitude, &src->clock, src->item.adjust, ss);
    std::vector<double> times;
    // Kurs mit höchstens 30 Stützstellen je Sekunde (zwischen den Stützstellen wird interpoliert)
    double fps = std::min(30.0, src->item.fps > 0 ? src->item.fps : 30.0);
    for (double t = t0; t <= t1 + 1e-6; t += 1.0 / fps) times.push_back(t);
    st->prepare(times);
    const Stabilizer* res = st.get();
    stabs_[key] = std::move(st);
    stabKey_[key] = sig;
    return res;
}

bool Compositor::renderSourceInto(Target& t, const std::shared_ptr<Source>& src, double srcTime, const ViewState& view, const Stabilizer* stab, const ColorAdjust& ca, bool mirror, std::string* error)
{
    auto pl = player(src->item.id);
    if (!pl) {
        if (error) *error = error_;
        return false;
    }
    bool changed = false;
    if (!pl->frameAt(srcTime, changed)) {
        if (error) *error = "Bild konnte nicht decodiert werden (" + src->item.name.toStdString() + ")";
        return false;
    }
    render::Stitcher& st = stitcherFor(src, *pl);
    st.upload(pl->frame(0), pl->frame(1), pl->sideBySide(), pl->usingProxy());
    if (!ensureTarget(t, outW_, outH_)) {
        if (error) *error = "Framebuffer";
        return false;
    }
    render::View v;
    v.width = outW_;
    v.height = outH_;
    ViewKind rk = resolveViewKind(view.kind, view.fov);
    v.hfovDeg = (rk == ViewKind::Flat || rk == ViewKind::Panini || rk == ViewKind::Cylindrical) ? hfovForLongEdge(view.fov, outW_, outH_) : view.fov;
    v.mirror = mirror;
    switch (resolveViewKind(view.kind, view.fov)) {
    case ViewKind::Fisheye: v.projection = render::Projection::Fisheye; break;
    case ViewKind::Stereographic: v.projection = render::Projection::Stereographic; break;
    case ViewKind::Equirect: v.projection = render::Projection::Equirect; break;
    case ViewKind::Panini: v.projection = render::Projection::Panini; break;
    case ViewKind::Cylindrical: v.projection = render::Projection::Cylindrical; break;
    default: v.projection = render::Projection::Flat;
    }
    const Adjust& adj = src->item.adjust;
    if (stab) {
        v.rigFromView = stab->rigFromViewAt(srcTime, view.yaw, view.pitch, view.roll);
        if (adj.rollingDir != 0 && src->readoutSec > 0) {
            // Rolling Shutter: Lage zur Auslesezeit der obersten und untersten Zeile (Bildzeit = mittlere Zeile)
            double half = 0.5 * src->readoutSec * adj.rollingDir;
            v.rolling = true;
            v.rigFromViewTop = stab->rigFromViewAt(srcTime - half, view.yaw, view.pitch, view.roll);
            v.rigFromViewBottom = stab->rigFromViewAt(srcTime + half, view.yaw, view.pitch, view.roll);
        }
    } else {
        v.rigFromView = Rig::worldToRig(adj) * v360(view.yaw, view.pitch, view.roll);
    }
    render::ColorSettings cs;
    cs.input = src->item.colorInput;
    cs.output = output_;
    cs.exposure = std::pow(2.0, ca.exposure);
    cs.useLut = !src->item.lutPath.isEmpty() && !src->item.colorAuto;
    cs.brightness = ca.brightness;
    cs.contrast = ca.contrast;
    cs.saturation = ca.saturation;
    if (!st.render(v, cs, int(t.fbo))) {
        if (error) *error = st.error();
        return false;
    }
    return true;
}

bool Compositor::renderInto(Target& t, const Clip& clip, double clipTime, std::string* error, double yawOffsetDeg, const ViewState* viewOverride)
{
    auto src = source(clip.mediaId);
    if (!src) {
        if (error) *error = error_;
        return false;
    }
    double srcTime = clip.start + clip.srcAtOut(clipTime);
    ViewState view = viewOverride ? *viewOverride : clip.viewAtClipTime(clipTime);
    view.yaw += yawOffsetDeg;
    StabMode mode = clip.stabDefault && project_ ? project_->stabDefault : clip.stab;
    double smooth = project_ ? project_->stabSmooth : 1.0;
    const Stabilizer* stab = stabilize_ ? stabFor("clip:" + clip.id, src, mode, smooth, clip.start, clip.end) : nullptr;
    return renderSourceInto(t, src, srcTime, view, stab, clip.color, clip.mirror, error);
}

FilmPosition Compositor::locate(double ft) const
{
    FilmPosition p;
    if (!project_ || project_->clips.empty()) return p;
    const auto& clips = project_->clips;
    double t = 0;
    for (size_t i = 0; i < clips.size(); ++i) {
        double len = clips[i].outLength();
        double overlapNext = 0;
        if (i + 1 < clips.size() && clips[i].transition.type != "keiner")
            overlapNext = std::min(clips[i].transition.duration, std::min(len, clips[i + 1].outLength()) / 2);
        double end = t + len;
        if (ft < end - overlapNext || i + 1 == clips.size()) {
            p.clipIndex = int(i);
            p.clipTime = std::clamp(ft - t, 0.0, len);
            return p;
        }
        if (ft < end) {
            // Übergang zu i+1
            p.clipIndex = int(i);
            p.clipTime = ft - t;
            p.nextIndex = int(i + 1);
            p.nextTime = ft - (end - overlapNext);
            p.transition = overlapNext > 0 ? (ft - (end - overlapNext)) / overlapNext : 1.0;
            p.transitionType = clips[i].transition.type;
            return p;
        }
        t = end - overlapNext;
    }
    p.clipIndex = int(clips.size() - 1);
    p.clipTime = clips.back().outLength();
    return p;
}

static int blendType(const QString& t)
{
    if (t == "ueberblenden") return 1;
    if (t == "schwarz") return 2;
    if (t == "weiss") return 3;
    if (t == "wischen-rechts") return 4;
    if (t == "wischen-links") return 5;
    if (t == "wischen-hoch") return 6;
    if (t == "wischen-runter") return 7;
    if (t == "zoom") return 8;
    if (t == "kreis") return 9;
    if (t == "schwenk") return 10;
    return 0;
}

bool Compositor::blend(const Target& a, const Target& b, double progress, const QString& type)
{
    glBindTexture(GL_TEXTURE_2D, outTex_);
    if (outTexW_ != outW_ || outTexH_ != outH_) {
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
        glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA16, outW_, outH_, 0, GL_RGBA, GL_UNSIGNED_SHORT, nullptr);
        glBindFramebuffer(GL_FRAMEBUFFER, outFbo_);
        glFramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, outTex_, 0);
        outTexW_ = outW_;
        outTexH_ = outH_;
    }
    glBindFramebuffer(GL_FRAMEBUFFER, outFbo_);
    glViewport(0, 0, outW_, outH_);
    glUseProgram(blendProg_);
    glActiveTexture(GL_TEXTURE0);
    glBindTexture(GL_TEXTURE_2D, a.tex);
    glUniform1i(glGetUniformLocation(blendProg_, "uA"), 0);
    glActiveTexture(GL_TEXTURE1);
    glBindTexture(GL_TEXTURE_2D, b.tex);
    glUniform1i(glGetUniformLocation(blendProg_, "uB"), 1);
    glUniform1f(glGetUniformLocation(blendProg_, "uP"), float(progress));
    glUniform1f(glGetUniformLocation(blendProg_, "uAspect"), float(double(outW_) / std::max(1, outH_)));
    glUniform1i(glGetUniformLocation(blendProg_, "uType"), blendType(type));
    glUniform1f(glGetUniformLocation(blendProg_, "uSharp"), float(sharp_));
    glUniform2f(glGetUniformLocation(blendProg_, "uPx"), 1.0f / std::max(1, outW_), 1.0f / std::max(1, outH_));
    glBindVertexArray(vao_);
    glDrawArrays(GL_TRIANGLES, 0, 3);
    glBindVertexArray(0);
    glBindFramebuffer(GL_FRAMEBUFFER, 0);
    return true;
}

bool Compositor::renderFilm(double filmTime, std::string* error)
{
    FilmPosition p = locate(filmTime);
    if (p.clipIndex < 0) {
        if (error) *error = "keine Clips";
        return false;
    }
    const Clip& a = project_->clips[size_t(p.clipIndex)];
    sharp_ = a.color.sharpness;
    if (p.nextIndex >= 0) {
        const Clip& b = project_->clips[size_t(p.nextIndex)];
        double ya = 0, yb = 0;
        if (p.transitionType == "schwenk") {
            // 360°-Schwenk: Blick von A dreht nach rechts weg, Blick von B kommt von links herein
            double e = p.transition * p.transition * (3 - 2 * p.transition);
            ya = 120.0 * e;
            yb = -120.0 * (1.0 - e);
        }
        if (!renderInto(a_, a, p.clipTime, error, ya)) return false;
        if (!renderInto(b_, b, p.nextTime, error, yb)) return false;
        sharp_ = a.color.sharpness * (1 - p.transition) + b.color.sharpness * p.transition;
        denoise_ = a.color.denoise * (1 - p.transition) + b.color.denoise * p.transition;
        if (!blend(a_, b_, p.transition, p.transitionType)) return false;
        return denoisePass("film", filmTime, fpsOf(a));
    }
    denoise_ = a.color.denoise;
    if (!renderInto(a_, a, p.clipTime, error)) return false;
    if (!blend(a_, a_, 1.0, "keiner")) return false;
    return denoisePass("film", filmTime, fpsOf(a));
}

double Compositor::fpsOf(const Clip& c) const
{
    const MediaItem* m = project_ ? project_->mediaById(c.mediaId) : nullptr;
    return m && m->fps > 0 ? m->fps : 30.0;
}

bool Compositor::renderClip(size_t clipIndex, double clipTime, std::string* error)
{
    if (!project_ || clipIndex >= project_->clips.size()) return false;
    const Clip& c = project_->clips[clipIndex];
    sharp_ = c.color.sharpness;
    denoise_ = c.color.denoise;
    if (!renderInto(a_, c, clipTime, error)) return false;
    if (!blend(a_, a_, 1.0, "keiner")) return false;
    return denoisePass("clip:" + c.id, clipTime, fpsOf(c));
}

bool Compositor::renderClipView(size_t clipIndex, double clipTime, const ViewState& view, std::string* error)
{
    if (!project_ || clipIndex >= project_->clips.size()) return false;
    sharp_ = 0;
    denoise_ = 0;
    if (!renderInto(a_, project_->clips[clipIndex], clipTime, error, 0, &view)) return false;
    if (!blend(a_, a_, 1.0, "keiner")) return false;
    return denoisePass("view", clipTime, 30);
}

bool Compositor::renderMedia(const QString& mediaId, double srcTime, const ViewState& view, bool stab, std::string* error)
{
    auto src = source(mediaId);
    if (!src) {
        if (error) *error = error_;
        return false;
    }
    StabMode mode = project_ ? project_->stabDefault : StabMode::HorizonFollow;
    double smooth = project_ ? project_->stabSmooth : 1.0;
    ColorAdjust ca;
    // Stabilisierung über die ganze Datei (einmal vorbereitet, dann je Zeit interpoliert)
    const Stabilizer* st = stab && stabilize_ ? stabFor("media:" + mediaId, src, mode, smooth, 0.0, src->item.duration) : nullptr;
    sharp_ = 0;
    denoise_ = 0;
    if (!renderSourceInto(a_, src, srcTime, view, st, ca, false, error)) return false;
    if (!blend(a_, a_, 1.0, "keiner")) return false;
    return denoisePass("media:" + mediaId, srcTime, src->item.fps);
}

bool Compositor::readPixels16(std::vector<uint16_t>& out)
{
    glBindFramebuffer(GL_FRAMEBUFFER, resultFbo_);
    std::vector<uint16_t> tmp(size_t(outW_) * outH_ * 3);
    glPixelStorei(GL_PACK_ALIGNMENT, 1);
    glReadPixels(0, 0, outW_, outH_, GL_RGB, GL_UNSIGNED_SHORT, tmp.data());
    glBindFramebuffer(GL_FRAMEBUFFER, 0);
    out.resize(tmp.size());
    size_t row = size_t(outW_) * 3;
    for (int y = 0; y < outH_; ++y) std::memcpy(out.data() + size_t(y) * row, tmp.data() + size_t(outH_ - 1 - y) * row, row * 2);
    return true;
}

bool Compositor::readPixels8(std::vector<uint8_t>& out)
{
    glBindFramebuffer(GL_FRAMEBUFFER, resultFbo_);
    std::vector<uint8_t> tmp(size_t(outW_) * outH_ * 3);
    glPixelStorei(GL_PACK_ALIGNMENT, 1);
    glReadPixels(0, 0, outW_, outH_, GL_RGB, GL_UNSIGNED_BYTE, tmp.data());
    glBindFramebuffer(GL_FRAMEBUFFER, 0);
    out.resize(tmp.size());
    size_t row = size_t(outW_) * 3;
    for (int y = 0; y < outH_; ++y) std::memcpy(out.data() + size_t(y) * row, tmp.data() + size_t(outH_ - 1 - y) * row, row);
    return true;
}

} // namespace va::engine
