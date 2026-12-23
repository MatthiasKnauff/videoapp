// GPU-Renderer (OpenGL 3.3 Core): aus den beiden Objektivbildern eines 360°-Rigs
// direkt die Ansicht rechnen – flach (Rectilinear) oder Rundumbild (Equirect),
// mit Linsenmodell, Überblendung, Verdeckungsmaske, Helligkeitsabgleich,
// Farbpipeline (Quelle → szenenlinear → Ziel) und optionaler 3D-LUT.
#pragma once
#include <QOpenGLFunctions_3_3_Core>
#include <memory>
#include <string>
#include <vector>
#include "core/color.h"
#include "core/geom.h"
#include "core/rig.h"
#include "media/decoder.h"

class QOpenGLContext;
class QOffscreenSurface;

namespace va::render {

/// Eigener Offscreen-Kontext (für Export/CLI/Tests). In der Oberfläche nutzt der Stitcher den Kontext des Widgets.
class OffscreenGl {
public:
    OffscreenGl();
    ~OffscreenGl();
    bool create(std::string* error = nullptr);
    bool makeCurrent();
    void doneCurrent();
    QOpenGLContext* context() const { return ctx_.get(); }
    std::string renderer() const { return renderer_; }

private:
    std::unique_ptr<QOpenGLContext> ctx_;
    std::unique_ptr<QOffscreenSurface> surf_;
    std::string renderer_;
};

enum class Projection { Flat, Equirect, Fisheye, Stereographic, Panini, Cylindrical };
/// Quellen mit einer Spur: fertiges Rundumbild (Equirect) oder flaches Video.
enum class SingleKind { Equirect, Flat };

struct View {
    Projection projection = Projection::Flat;
    int width = 1920, height = 1080;
    double hfovDeg = 90;            // horizontales Sichtfeld (flach bis ~150°, Fisheye/Planet bis 360°)
    dmat3 rigFromView = dmat3(1.0); // Ansicht → Rig (aus Stabilizer bzw. Blickrichtung)
    bool mirror = false;
    // Rolling Shutter: Ansicht → Rig zur Auslesezeit der obersten bzw. untersten Sensorzeile (nur mit Lagedaten)
    bool rolling = false;
    dmat3 rigFromViewTop = dmat3(1.0), rigFromViewBottom = dmat3(1.0);
};

struct ColorSettings {
    color::Input input = color::Input::SDR709;
    color::Output output = color::Output::SDR;
    double exposure = 1.0;
    bool useLut = false;            // 3D-LUT statt eingebauter Umrechnung (Quelle → Ziel direkt)
    double brightness = 0, contrast = 1, saturation = 1; // Regler auf dem Ausgabebild
};

/// Ein Objektivbild (planar YUV) wie vom Decoder.
struct LensInput {
    const media::Frame* frame = nullptr;
};

class Stitcher : protected QOpenGLFunctions_3_3_Core {
public:
    Stitcher();
    ~Stitcher();

    /// Im aktuellen GL-Kontext einrichten. maskSize: Auflösung der Verdeckungs-/Randmasken.
    bool init(std::string* error = nullptr);
    /// Rig (Linsenmodelle, Lagen) festlegen; kompiliert den Shader neu. lensW/lensH: Größe eines Objektivbilds in Pixeln
    /// (bei side-by-side die halbe Spurbreite).
    bool setRig(const Rig& rig, const Adjust& adj, int lensW, int lensH, std::string* error = nullptr);
    /// Quelle mit einer Spur (Rundumbild oder flaches Video) statt Rig.
    bool setSingle(SingleKind kind, int w, int h, std::string* error = nullptr);
    /// Objektivbilder hochladen: lens0/lens1 = Bild von Kalibrier-Objektiv 0/1 (MediaItem::trackIndex ist schon in dieser
    /// Reihenfolge). Side-by-side: eine Textur; sbsLensOrder = links Objektiv 0 (Proxy) statt Spur-Reihenfolge (Original).
    bool upload(const media::Frame& lens0, const media::Frame& lens1, bool sideBySide = false, bool sbsLensOrder = false);
    /// 3D-LUT laden (.cube) für ColorSettings::useLut.
    bool loadLut(const std::string& path, std::string* error = nullptr);
    /// Rendern in den eigenen Framebuffer (RGBA16) bzw. in den aktuell gebundenen (fbo < 0).
    bool render(const View& view, const ColorSettings& color, int targetFbo = -1);
    /// Ergebnis des letzten render() in den eigenen Framebuffer lesen: RGB(A) 16 Bit, Zeilen von oben.
    bool readPixels(std::vector<uint16_t>& rgba, bool withAlpha = false);
    bool readPixels8(std::vector<uint8_t>& rgba, bool withAlpha = false);
    GLuint outputTexture() const { return outTex_; }
    int outputWidth() const { return outW_; }
    int outputHeight() const { return outH_; }
    const std::string& error() const { return error_; }
    const std::string& shaderSource() const { return fragSrc_; }

private:
    bool ensureOutput(int w, int h);
    GLuint makeTexture();
    void uploadPlane(GLuint tex, const uint8_t* data, int w, int h, int bytesPerSample, int stride);
    void buildMask(int which, const Rig& rig, const Adjust& adj);
    bool compile(const Rig& rig, const Adjust& adj);
    bool compileSingle();
    int single_ = -1;               // -1 = Rig, 0 = Equirect, 1 = Flat

    GLuint prog_ = 0, vao_ = 0, fbo_ = 0, outTex_ = 0, lut_ = 0;
    GLuint tex_[2][3] { { 0, 0, 0 }, { 0, 0, 0 } };
    GLuint mask_[2] { 0, 0 };
    // Belichtungsangleich an der Naht: Messpass (Überlappring, N Azimute × R Zeilen) → log2-Verhältnis je Azimut
    static constexpr int kSeamN = 64, kSeamRows = 6;
    GLuint probeFbo_ = 0, probeTex_ = 0, seamTex_ = 0;
    std::vector<float> seamLog_;    // zeitlich geglättet
    bool seamValid_ = false;
    // Nahtverlauf gegen Parallaxe: Kostenbild (Azimut × Verschiebung) → je Azimut die Verschiebung der Naht (rad)
    static constexpr int kCutPhi = 256, kCutDel = 33;
    static constexpr double kCutMaxDeg = 8;
    GLuint cutFbo_ = 0, cutTex_ = 0, shiftTex_ = 0;
    std::vector<float> shift_;
    bool shiftValid_ = false;
    // Parallaxe-Ausgleich: Disparität je Azimut (rad) – nahe Dinge liegen in beiden Objektiven "hinter" der Naht
    static constexpr int kFlowN = 33;
    static constexpr double kFlowMinDeg = -2, kFlowMaxDeg = 14;
    GLuint flowFbo_ = 0, flowTex_ = 0, dispTex_ = 0;
    std::vector<float> disp_;
    bool dispValid_ = false;
    void analyzeSeam(GLint uProbeLoc);
    void findSeam(GLint uProbeLoc);
    void findFlow(GLint uProbeLoc);
    std::vector<int> dpPath(const std::vector<float>& cost, int P, int D, float lambda) const;
    void resetSeam() { seamValid_ = false; shiftValid_ = false; dispValid_ = false; }
    int outW_ = 0, outH_ = 0;
    int trackW_ = 0, trackH_ = 0;   // Objektivbild
    int texW_ = 0, texH_ = 0;       // hochgeladene Textur (side-by-side: doppelt so breit)
    int bitDepth_ = 8;
    bool fullRange_ = false;
    bool sbs_ = false, sbsLensOrder_ = false;
    std::string frameSpace_;
    Rig rig_;
    Adjust adj_;
    std::array<double, 2> gain_ { 1, 1 };
    std::string fragSrc_, error_;
    bool ready_ = false;
};

} // namespace va::render
