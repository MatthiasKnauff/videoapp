// Compositor: liefert das fertige Bild des Films (oder eines Clips) zu einer
// Zeit – Decodieren, Stitchen, Stabilisieren, Blickführung (Keyframes),
// Übergänge zwischen Clips. Für Vorschau (Proxy-Dateien) und Export (Originale).
#pragma once
#include <QOpenGLFunctions_3_3_Core>
#include <QString>
#include <map>
#include <memory>
#include "core/project.h"
#include "core/stabilize.h"
#include "media/decoder.h"
#include "render/stitcher.h"
#include "source.h"

namespace va::engine {

double hfovForLongEdge(double fovDeg, int w, int h);


/// Bilder eines Mediums nach Quellzeit, fortlaufend decodiert (Spulen nur bei Sprüngen).
class ClipPlayer {
public:
    bool open(const std::shared_ptr<Source>& src, const QString& proxyPath, bool hwaccel);
    /// Bild(er) zur Quellzeit (s). Bei DualFisheye zwei Bilder (bzw. eines side-by-side).
    bool frameAt(double srcTime, bool& changed);
    const media::Frame& frame(int i) const { return frames_[i]; }
    bool sideBySide() const { return sbs_; }
    bool usingProxy() const { return proxy_; }
    double fps() const { return fps_; }
    int lensWidth() const { return sbs_ ? frames_[0].width / 2 : frames_[0].width; }
    int lensHeight() const { return frames_[0].height; }
    const std::shared_ptr<Source>& source() const { return src_; }

private:
    std::shared_ptr<Source> src_;
    std::unique_ptr<media::VideoDecoder> dec_[2];
    media::Frame frames_[2];
    int n_ = 1;
    bool sbs_ = false, proxy_ = false;
    double fps_ = 30;
    double lastPts_ = -1;
};

struct FilmPosition {
    int clipIndex = -1;        // Clip A
    double clipTime = 0;       // Ausgabezeit innerhalb von Clip A
    int nextIndex = -1;        // Clip B während eines Übergangs
    double nextTime = 0;
    double transition = 0;     // 0..1 Fortschritt des Übergangs
    QString transitionType;
};

class Compositor : protected QOpenGLFunctions_3_3_Core {
public:
    Compositor();
    ~Compositor();
    /// GL-Kontext muss aktiv sein.
    bool init(std::string* error = nullptr);
    void setProject(const Project* p, const QString& cacheDir, bool proxyMode, int proxyLensSize, bool hwaccel);
    void setOutput(int w, int h, color::Output out);
    void setStabilize(bool on) { stabilize_ = on; }

    /// Position im Film für eine Filmzeit.
    FilmPosition locate(double filmTime) const;
    /// Film zur Zeit t rendern (in den internen Framebuffer). Danach readPixels().
    bool renderFilm(double filmTime, std::string* error = nullptr);
    /// Einen Clip zur Clipzeit (Ausgabezeit innerhalb des Clips) rendern.
    bool renderClip(size_t clipIndex, double clipTime, std::string* error = nullptr);
    /// Clip mit vorgegebenem Blick rendern (z. B. Rundumbild für die Motivverfolgung) – gleiche Stabilisierung wie der Clip.
    bool renderClipView(size_t clipIndex, double clipTime, const ViewState& view, std::string* error = nullptr);
    /// Direkt eine Quelle mit freiem Blick rendern (für Datei-Ansicht/Stichbild).
    bool renderMedia(const QString& mediaId, double srcTime, const ViewState& view, bool stabilizeClip, std::string* error = nullptr);

    bool readPixels16(std::vector<uint16_t>& rgb);
    bool readPixels8(std::vector<uint8_t>& rgb);
    GLuint outputTexture() const { return resultTex_; }
    GLuint outputFbo() const { return resultFbo_; }
    int outputWidth() const { return outW_; }
    int outputHeight() const { return outH_; }
    /// Quelle (geladen) zu einem Medium
    std::shared_ptr<Source> source(const QString& mediaId);
    std::shared_ptr<ClipPlayer> player(const QString& mediaId);
    const std::string& error() const { return error_; }

private:
    struct Target {
        GLuint fbo = 0, tex = 0;
        int w = 0, h = 0;
    };
    bool ensureTarget(Target& t, int w, int h);
    bool renderInto(Target& t, const Clip& clip, double clipTime, std::string* error, double yawOffsetDeg = 0, const ViewState* viewOverride = nullptr);
    bool renderSourceInto(Target& t, const std::shared_ptr<Source>& src, double srcTime, const ViewState& view, const Stabilizer* stab, const ColorAdjust& ca, bool mirror, std::string* error);
    bool blend(const Target& a, const Target& b, double progress, const QString& type);
    /// Stabilisierer (vorbereitet über [t0, t1]) aus dem Cache; nullptr, wenn nicht stabilisierbar/aus.
    const Stabilizer* stabFor(const QString& key, const std::shared_ptr<Source>& src, StabMode mode, double smooth, double t0, double t1);
    render::Stitcher& stitcherFor(const std::shared_ptr<Source>& src, const ClipPlayer& pl);

    const Project* project_ = nullptr;
    QString cacheDir_;
    bool proxyMode_ = false;
    int proxyLens_ = 1280;
    bool hwaccel_ = false;
    bool stabilize_ = true;
    int outW_ = 1920, outH_ = 1080;
    color::Output output_ = color::Output::SDR;
    std::map<QString, std::shared_ptr<Source>> sources_;
    std::map<QString, std::shared_ptr<ClipPlayer>> players_;
    std::map<QString, std::unique_ptr<render::Stitcher>> stitchers_;
    std::map<QString, QString> stitcherKey_;
    std::map<QString, std::unique_ptr<Stabilizer>> stabs_;
    std::map<QString, QString> stabKey_;
    Target a_, b_;
    GLuint outFbo_ = 0, outTex_ = 0;
    int outTexW_ = 0, outTexH_ = 0;
    GLuint blendProg_ = 0, postProg_ = 0, vao_ = 0;
    double sharp_ = 0, denoise_ = 0;
    // Entrauschen: Ergebnis des Übergangs-Passes (outTex_) → finales Bild (finalTex_), Vorbild (histTex_) für die
    // zeitliche Mittelung; resultFbo_/resultTex_ zeigen auf das jeweils gültige Endbild
    GLuint finalFbo_ = 0, finalTex_ = 0, histTex_ = 0;
    GLuint resultFbo_ = 0, resultTex_ = 0;
    int finalW_ = 0, finalH_ = 0;
    bool histValid_ = false;
    QString histKey_;
    double histTime_ = -1;
    bool denoisePass(const QString& key, double time, double fps);
    double fpsOf(const Clip& c) const;
    std::string error_;
};

} // namespace va::engine
