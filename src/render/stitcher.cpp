#include "stitcher.h"
#include <QOffscreenSurface>
#include <QOpenGLContext>
#include <QOpenGLFunctions>
#include <QSurfaceFormat>
#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <sstream>

namespace va::render {

// ------------------------------------------------------------ OffscreenGl

OffscreenGl::OffscreenGl() = default;
OffscreenGl::~OffscreenGl()
{
    if (ctx_) ctx_->doneCurrent();
    ctx_.reset();
    surf_.reset();
}

bool OffscreenGl::create(std::string* error)
{
    QSurfaceFormat f;
    f.setRenderableType(QSurfaceFormat::OpenGL);
    f.setProfile(QSurfaceFormat::CoreProfile);
    f.setVersion(3, 3);
    ctx_ = std::make_unique<QOpenGLContext>();
    ctx_->setFormat(f);
    if (!ctx_->create()) {
        if (error) *error = "OpenGL-Kontext (3.3 Core) konnte nicht erzeugt werden";
        ctx_.reset();
        return false;
    }
    surf_ = std::make_unique<QOffscreenSurface>();
    surf_->setFormat(ctx_->format());
    surf_->create();
    if (!ctx_->makeCurrent(surf_.get())) {
        if (error) *error = "OpenGL-Kontext konnte nicht aktiviert werden";
        return false;
    }
    auto* fn = ctx_->functions();
    const GLubyte* r = fn->glGetString(GL_RENDERER);
    const GLubyte* v = fn->glGetString(GL_VERSION);
    renderer_ = std::string(r ? reinterpret_cast<const char*>(r) : "?") + " (" + (v ? reinterpret_cast<const char*>(v) : "?") + ")";
    return true;
}

bool OffscreenGl::makeCurrent() { return ctx_ && surf_ && ctx_->makeCurrent(surf_.get()); }
void OffscreenGl::doneCurrent() { if (ctx_) ctx_->doneCurrent(); }

// ------------------------------------------------------------ Shader

static const char* VERT = R"GLSL(#version 330 core
out vec2 vUv;
void main() {
  vec2 p = vec2(float((gl_VertexID << 1) & 2), float(gl_VertexID & 2));
  vUv = p;
  gl_Position = vec4(p * 2.0 - 1.0, 0.0, 1.0);
}
)GLSL";

static const char* FRAG_HEAD = R"GLSL(#version 330 core
in vec2 vUv;
out vec4 fragColor;
uniform sampler2D uY0, uU0, uV0, uY1, uU1, uV1, uM0, uM1;
uniform sampler3D uLut;
uniform mat3 uRigFromView, uRot0, uRot1;
uniform mat3 uRollTop0, uRollBottom0, uRollTop1, uRollBottom1; // Rolling Shutter je Objektiv: Rig(Bildmitte-Zeit) → Rig(Zeit der obersten/untersten Zeile)
uniform int uRolling;
uniform int uProj;
uniform vec2 uTanHalf;
uniform vec2 uTexPx;       // Größe der Y-Textur in Pixeln
uniform vec2 uLensPx;      // Größe eines Objektivbilds in Pixeln
uniform vec2 uOff0, uOff1; // Pixelversatz des Objektivbilds in der Textur (side-by-side)
uniform float uYuvScale;
uniform int uRange, uMatrix;
uniform float uGain0, uGain1, uBlend, uMaxTheta0, uMaxTheta1, uExposure;
uniform int uIn, uOut, uUseLut, uMirror;
uniform float uFov, uAspect, uBright, uContrast, uSat;
uniform sampler2D uSeam;     // log2(L1/L0) je Azimut um die Naht (Rig-xy-Ebene)
uniform sampler2D uShift;    // Nahtverschiebung je Azimut (rad, + = zu Objektiv 0 hin)
uniform sampler2D uFlow;     // Disparität je Azimut (rad): Objektiv 0 wird um −s/2, Objektiv 1 um +s/2 zur z-Achse gekippt
uniform int uSeamOn, uShiftOn, uFlowOn, uProbe;
uniform float uCutMax;       // halbe Breite des Suchbereichs (rad)
uniform float uFlowMin, uFlowMax;

// Richtung um den Winkel a zur Rig-z-Achse hin kippen (nahe der Naht)
vec3 tiltZ(vec3 d, float a) {
  vec3 zp = vec3(0.0, 0.0, 1.0) - d.z * d;
  float n = length(zp);
  if (n < 1e-6) return d;
  return normalize(d * cos(a) + (zp / n) * sin(a));
}
vec3 seamDir(float phi, float del) { return vec3(cos(phi) * cos(del), sin(phi) * cos(del), sin(del)); }
uniform vec3 uStick;         // Stick-Richtung im Rig-System
uniform float uStickCos;     // cos(Kegel), 2.0 = aus

// Catmull-Rom über 4 bilineare Abtastungen (Stufe 0)
vec4 bicubic(sampler2D t, vec2 uv, vec2 texSize) {
  vec2 pos = uv * texSize - 0.5;
  vec2 f = fract(pos);
  vec2 tc = pos - f + 0.5;
  vec2 w0 = f * (-0.5 + f * (1.0 - 0.5 * f));
  vec2 w1 = 1.0 + f * f * (-2.5 + 1.5 * f);
  vec2 w2 = f * (0.5 + f * (2.0 - 1.5 * f));
  vec2 w3 = f * f * (-0.5 + 0.5 * f);
  vec2 w12 = w1 + w2;
  vec2 off12 = w2 / w12;
  vec2 tc0 = (tc - 1.0) / texSize;
  vec2 tc3 = (tc + 2.0) / texSize;
  vec2 tc12 = (tc + off12) / texSize;
  vec4 c = textureLod(t, vec2(tc0.x, tc0.y), 0.0) * w0.x * w0.y
         + textureLod(t, vec2(tc12.x, tc0.y), 0.0) * w12.x * w0.y
         + textureLod(t, vec2(tc3.x, tc0.y), 0.0) * w3.x * w0.y
         + textureLod(t, vec2(tc0.x, tc12.y), 0.0) * w0.x * w12.y
         + textureLod(t, vec2(tc12.x, tc12.y), 0.0) * w12.x * w12.y
         + textureLod(t, vec2(tc3.x, tc12.y), 0.0) * w3.x * w12.y
         + textureLod(t, vec2(tc0.x, tc3.y), 0.0) * w0.x * w3.y
         + textureLod(t, vec2(tc12.x, tc3.y), 0.0) * w12.x * w3.y
         + textureLod(t, vec2(tc3.x, tc3.y), 0.0) * w3.x * w3.y;
  return c;
}

vec3 yuvToRgb(float y, float u, float v) {
  if (uRange == 0) { y = (y - 16.0 / 255.0) * (255.0 / 219.0); u = (u - 128.0 / 255.0) * (255.0 / 224.0); v = (v - 128.0 / 255.0) * (255.0 / 224.0); }
  else { u -= 0.5; v -= 0.5; }
  vec3 rgb;
  if (uMatrix == 1) rgb = vec3(y + 1.4746 * v, y - 0.16455 * u - 0.57135 * v, y + 1.8814 * u);
  else rgb = vec3(y + 1.5748 * v, y - 0.1873 * u - 0.4681 * v, y + 1.8556 * u);
  return clamp(rgb, 0.0, 1.0);
}
)GLSL";

static const char* FRAG_MAIN = R"GLSL(
uniform float uLowLod;      // Mipmap-Stufe des Grobbands
uniform float uBlendWide;   // halbe Breite der Überblendung des Grobbands
vec3 fetchYuv(sampler2D Y, sampler2D U, sampler2D V, vec2 uv) {
  float y = bicubic(Y, uv, uTexPx).r * uYuvScale;
  float u = textureLod(U, uv, 0.0).r * uYuvScale;
  float v = textureLod(V, uv, 0.0).r * uYuvScale;
  return yuvToRgb(y, u, v);
}
vec3 fetchYuvAt(sampler2D Y, sampler2D U, sampler2D V, vec2 uv, float lod) {
  float y = textureLod(Y, uv, lod).r * uYuvScale;
  float u = textureLod(U, uv, max(lod - 1.0, 0.0)).r * uYuvScale;
  float v = textureLod(V, uv, max(lod - 1.0, 0.0)).r * uYuvScale;
  return yuvToRgb(y, u, v);
}
vec3 fetchYuvLow(sampler2D Y, sampler2D U, sampler2D V, vec2 uv) {
  float y = textureLod(Y, uv, uLowLod).r * uYuvScale;
  float u = textureLod(U, uv, max(uLowLod - 1.0, 0.0)).r * uYuvScale;
  float v = textureLod(V, uv, max(uLowLod - 1.0, 0.0)).r * uYuvScale;
  return yuvToRgb(y, u, v);
}

// Objektiv i: Texturkoordinate, Gewicht (Maske, Rand) und Winkel zur Achse
bool lensUv(int i, vec3 dRig, out vec2 uv, out float w, out float theta) {
  vec3 dl = (i == 0 ? uRot0 : uRot1) * dRig;
  vec3 p = (i == 0 ? lens0(dl) : lens1(dl));
  w = 0.0; theta = 1e9; uv = vec2(0.0);
  if (p.z < 0.0) return false;
  vec2 lp = p.xy;
  if (lp.x < 0.0 || lp.y < 0.0 || lp.x > uLensPx.x - 1.0 || lp.y > uLensPx.y - 1.0) return false;
  vec2 muv = (lp + 0.5) / uLensPx;
  float m = (i == 0) ? texture(uM0, muv).r : texture(uM1, muv).r;
  float mt = (i == 0 ? uMaxTheta0 : uMaxTheta1);
  m *= 1.0 - smoothstep(mt - 0.03, mt, p.z);
  if (m <= 0.0005) return false;
  uv = (lp + (i == 0 ? uOff0 : uOff1) + 0.5) / uTexPx;
  w = m; theta = p.z;
  return true;
}

// Rolling Shutter: Richtung (Rig, Bildmitte-Zeit) in die Lage zur Auslesezeit der getroffenen Sensorzeile von Objektiv i
// umrechnen (eine Iteration: Zeile aus der Mittel-Lage, dann Lage dieser Zeile)
vec3 rollRig(int i, vec3 dRig) {
  if (uRolling == 0) return dRig;
  vec2 uvT; float wT, tT;
  if (!lensUv(i, dRig, uvT, wT, tT)) return dRig;
  float f = clamp((uvT.y * uTexPx.y - (i == 0 ? uOff0.y : uOff1.y)) / uLensPx.y, 0.0, 1.0);
  if (i == 0) return (uRollTop0 * (1.0 - f) + uRollBottom0 * f) * dRig;
  return (uRollTop1 * (1.0 - f) + uRollBottom1 * f) * dRig;
}

void main() {
  vec2 ndc = vec2(vUv.x * 2.0 - 1.0, -(vUv.y * 2.0 - 1.0));
  if (uMirror == 1) ndc.x = -ndc.x;
  vec3 dView;
  if (uProj == 1) {
    float lon = ndc.x * 3.14159265;
    float lat = -ndc.y * 1.57079633;
    dView = vec3(sin(lon) * cos(lat), -sin(lat), cos(lon) * cos(lat));
  } else if (uProj == 2 || uProj == 3) {
    // Fisheye (Radius ∝ Winkel) bzw. stereografisch (Little Planet); Rand horizontal = uFov/2
    vec2 q = vec2(ndc.x, ndc.y / uAspect);
    float r = length(q);
    float th = (uProj == 2) ? r * uFov * 0.5 : 2.0 * atan(r * tan(uFov * 0.25));
    if (th > 3.14159265) { fragColor = vec4(0.0, 0.0, 0.0, 1.0); return; }
    vec2 dir = r > 1e-6 ? q / r : vec2(0.0);
    dView = vec3(sin(th) * dir.x, sin(th) * dir.y, cos(th));
  } else if (uProj == 4) {
    // Panini (d = 1): weit, senkrechte Linien bleiben gerade; Rand horizontal = uFov/2
    float sc = 2.0 * tan(uFov * 0.25);
    float x = ndc.x * sc, y = ndc.y / uAspect * sc;
    float phi = 2.0 * atan(x * 0.5);
    float S = 2.0 / (1.0 + cos(phi));
    float th = atan(y / S);
    dView = vec3(cos(th) * sin(phi), sin(th), cos(th) * cos(phi));
  } else if (uProj == 5) {
    // zylindrisch: waagerecht winkeltreu, senkrecht geradlinig
    float phi = ndc.x * uFov * 0.5;
    float th = atan(ndc.y / uAspect * uFov * 0.5);
    dView = vec3(cos(th) * sin(phi), sin(th), cos(th) * cos(phi));
  } else {
    dView = normalize(vec3(ndc.x * uTanHalf.x, ndc.y * uTanHalf.y, 1.0));
  }
  vec3 dRig = uRigFromView * dView;
  if (uProbe == 1) {
    // Messpass: Richtung aus dem Überlappring (Azimut über x, Neigung ±4° über y)
    float phi = vUv.x * 6.28318531;
    float del = (vUv.y - 0.5) * 0.1396;
    dRig = vec3(cos(phi) * cos(del), sin(phi) * cos(del), sin(del));
  } else if (uProbe == 2) {
    // Nahtsuche: Azimut über x, Verschiebung ±uCutMax über y
    float phi = vUv.x * 6.28318531;
    float del = (vUv.y - 0.5) * 2.0 * uCutMax;
    dRig = vec3(cos(phi) * cos(del), sin(phi) * cos(del), sin(del));
  } else if (uProbe == 3) {
    // Disparitätssuche: Azimut über x, Disparität s über y; Objektiv 0 bei δ−s/2, Objektiv 1 bei δ+s/2 über ein Band ±3°
    float phi = vUv.x * 6.28318531;
    float sdisp = mix(uFlowMin, uFlowMax, vUv.y);
    float cost = 0.0; float ok = 1.0;
    for (int k = -3; k <= 3; ++k) {
      float del = float(k) * 0.01745;
      vec2 pa, pb; float wa, wb, ta, tb;
      bool oa = lensUv(0, rollRig(0, seamDir(phi, del - 0.5 * sdisp)), pa, wa, ta);
      bool ob = lensUv(1, rollRig(1, seamDir(phi, del + 0.5 * sdisp)), pb, wb, tb);
      if (!oa || !ob || wa < 0.3 || wb < 0.3) { ok = 0.0; break; }
      vec3 a = decodeInput(fetchYuvAt(uY0, uU0, uV0, pa, 2.0), uIn) * uGain0;
      vec3 b = decodeInput(fetchYuvAt(uY1, uU1, uV1, pb, 2.0), uIn) * uGain1;
      if (uSeamOn == 1) { float lg = texture(uSeam, vec2(vUv.x, 0.5)).r; a *= exp2(lg * 0.5); b *= exp2(-lg * 0.5); }
      vec3 dd = abs(a - b) / (0.5 * (a + b) + 0.02);
      cost += dot(dd, vec3(0.2627, 0.6780, 0.0593)) + 0.5 * max(dd.r, max(dd.g, dd.b));
    }
    fragColor = vec4(cost / 7.0, ok, 0.0, 1.0);
    return;
  }
  vec2 uv0, uv1;
  float w0, w1, t0, t1;
  vec3 d0 = dRig, d1 = dRig;
  float phiN = atan(dRig.y, dRig.x) / 6.28318531 + 0.5;
  if (uFlowOn == 1 && uProbe == 0) {
    // nahe der Naht beide Objektive um die halbe Disparität aufeinander zu kippen (ausklingend bis 25° von der Naht)
    float sdisp = texture(uFlow, vec2(phiN, 0.5)).r;
    float r = 1.0 - smoothstep(0.105, 0.42, abs(dRig.z));
    float a = 0.5 * sdisp * r;
    d0 = tiltZ(dRig, -a);
    d1 = tiltZ(dRig, a);
  }
  if (uRolling == 1) {
    d0 = rollRig(0, d0);
    d1 = rollRig(1, d1);
  }
  bool ok0 = lensUv(0, d0, uv0, w0, t0);
  bool ok1 = lensUv(1, d1, uv1, w1, t1);
  if (uProbe == 0) {
    // Nahtentscheidung mit den unverschobenen Winkeln
    t0 = acos(clamp((uRot0 * dRig).z, -1.0, 1.0));
    t1 = acos(clamp((uRot1 * dRig).z, -1.0, 1.0));
  }
  vec3 c0 = ok0 ? fetchYuv(uY0, uU0, uV0, uv0) : vec3(0.0);
  vec3 c1 = ok1 ? fetchYuv(uY1, uU1, uV1, uv1) : vec3(0.0);
  if (uProbe == 1) {
    float l0 = dot(decodeInput(c0, uIn) * uGain0, vec3(0.2627, 0.6780, 0.0593));
    float l1 = dot(decodeInput(c1, uIn) * uGain1, vec3(0.2627, 0.6780, 0.0593));
    float ok = (w0 > 0.3 && w1 > 0.3 && max(c0.r, max(c0.g, c0.b)) < 0.97 && max(c1.r, max(c1.g, c1.b)) < 0.97) ? 1.0 : 0.0;
    fragColor = vec4(l0, l1, ok, 1.0);
    return;
  }
  if (uProbe == 2) {
    // Kosten: Unterschied beider Objektive (Helligkeit und Farbe, mit Belichtungsangleich an der Naht)
    if (uFlowOn == 1) {
      float sdisp = texture(uFlow, vec2(vUv.x, 0.5)).r;
      ok0 = lensUv(0, rollRig(0, tiltZ(dRig, -0.5 * sdisp)), uv0, w0, t0);
      ok1 = lensUv(1, rollRig(1, tiltZ(dRig, 0.5 * sdisp)), uv1, w1, t1);
      c0 = ok0 ? fetchYuv(uY0, uU0, uV0, uv0) : vec3(0.0);
      c1 = ok1 ? fetchYuv(uY1, uU1, uV1, uv1) : vec3(0.0);
    }
    float lg = uSeamOn == 1 ? texture(uSeam, vec2(vUv.x, 0.5)).r : 0.0;
    vec3 a = decodeInput(c0, uIn) * (uGain0 * exp2(lg * 0.5));
    vec3 b = decodeInput(c1, uIn) * (uGain1 * exp2(-lg * 0.5));
    // relativer Unterschied, damit helle und dunkle Bereiche gleich zählen
    vec3 dd = abs(a - b) / (0.5 * (a + b) + 0.02);
    float cost = dot(dd, vec3(0.2627, 0.6780, 0.0593)) + 0.5 * max(dd.r, max(dd.g, dd.b));
    float ok = (w0 > 0.3 && w1 > 0.3) ? 1.0 : 0.0;
    fragColor = vec4(cost, ok, 0.0, 1.0);
    return;
  }
  float blend = uBlend, blendWide = uBlendWide;
  if (uStickCos < 1.5) {
    // im Stick-Kegel: Naht genau auf gleichen Winkel, kaum Überblendung – der Stick liegt hinter beiden Objektiven
    float k = smoothstep(uStickCos - 0.08, uStickCos, dot(normalize(dRig), uStick));
    blend = mix(uBlend, 0.004, k);
    blendWide = mix(uBlendWide, 0.01, k);
  }
  // Gewichte Feinband (schmal) und Grobband (breit)
  float n0 = w0, n1 = w1, b0 = w0, b1 = w1;
  if (w0 > 0.0 && w1 > 0.0) {
    float d = t1 - t0;
    if (uShiftOn == 1) d -= 2.0 * texture(uShift, vec2(phiN, 0.5)).r;
    float sn = smoothstep(-blend, blend, d);
    float sw = smoothstep(-blendWide, blendWide, d);
    n0 *= sn; n1 *= (1.0 - sn);
    b0 *= sw; b1 *= (1.0 - sw);
  }
  float ns = n0 + n1, bs = b0 + b1;
  if (ns < 1e-5) { fragColor = vec4(0.0, 0.0, 0.0, 1.0); return; }
  // Belichtungsangleich: Verhältnis an der Naht je Azimut, Korrektur rampt vom Objektivzentrum zur Naht (halb/halb)
  float g0 = 1.0, g1 = 1.0;
  if (uSeamOn == 1) {
    float lg = texture(uSeam, vec2(phiN, 0.5)).r;
    g0 = exp2(lg * 0.5 * smoothstep(0.6, 1.5708, t0));
    g1 = exp2(-lg * 0.5 * smoothstep(0.6, 1.5708, t1));
  }
  vec3 outc;
  if (uUseLut == 1) {
    vec3 l0 = texture(uLut, c0).rgb;
    vec3 l1 = texture(uLut, c1).rgb;
    outc = (n0 * l0 + n1 * l1) / ns;
  } else {
    vec3 lin0 = decodeInput(c0, uIn) * (uGain0 * g0);
    vec3 lin1 = decodeInput(c1, uIn) * (uGain1 * g1);
    vec3 lin;
    if (b0 > 0.0 && b1 > 0.0) {
      // Zwei Bänder: Grobstruktur breit überblenden, Feinstruktur schmal
      vec3 lo0 = decodeInput(ok0 ? fetchYuvLow(uY0, uU0, uV0, uv0) : vec3(0.0), uIn) * (uGain0 * g0);
      vec3 lo1 = decodeInput(ok1 ? fetchYuvLow(uY1, uU1, uV1, uv1) : vec3(0.0), uIn) * (uGain1 * g1);
      vec3 hi = (n0 * (lin0 - lo0) + n1 * (lin1 - lo1)) / ns;
      vec3 lo = (b0 * lo0 + b1 * lo1) / bs;
      lin = max(hi + lo, 0.0);
    } else {
      lin = (n0 * lin0 + n1 * lin1) / ns;
    }
    outc = encodeOutput(lin, uOut, uExposure, uIn == 0);
  }
  // Regler: Helligkeit, Kontrast, Sättigung (auf dem Ausgabebild)
  float l = dot(outc, vec3(0.2627, 0.6780, 0.0593));
  outc = mix(vec3(l), outc, uSat);
  outc = (outc - 0.5) * uContrast + 0.5 + uBright;
  fragColor = vec4(clamp(outc, 0.0, 1.0), 1.0);
}
)GLSL";

static const char* FRAG_SINGLE = R"GLSL(
uniform int uSingle;   // 0 Rundumbild, 1 flach
uniform vec2 uPan;
uniform float uZoom, uRollRad;
vec3 fetchYuv(sampler2D Y, sampler2D U, sampler2D V, vec2 uv) {
  float y = bicubic(Y, uv, uTexPx).r * uYuvScale;
  float u = texture(U, uv).r * uYuvScale;
  float v = texture(V, uv).r * uYuvScale;
  return yuvToRgb(y, u, v);
}
void main() {
  vec2 ndc = vec2(vUv.x * 2.0 - 1.0, -(vUv.y * 2.0 - 1.0));
  if (uMirror == 1) ndc.x = -ndc.x;
  vec2 uv;
  if (uSingle == 0) {
    vec3 dView;
    if (uProj == 1) {
      float lon = ndc.x * 3.14159265; float lat = -ndc.y * 1.57079633;
      dView = vec3(sin(lon) * cos(lat), -sin(lat), cos(lon) * cos(lat));
    } else if (uProj == 2 || uProj == 3) {
      vec2 q = vec2(ndc.x, ndc.y / uAspect);
      float r = length(q);
      float th = (uProj == 2) ? r * uFov * 0.5 : 2.0 * atan(r * tan(uFov * 0.25));
      if (th > 3.14159265) { fragColor = vec4(0.0, 0.0, 0.0, 1.0); return; }
      vec2 dir = r > 1e-6 ? q / r : vec2(0.0);
      dView = vec3(sin(th) * dir.x, sin(th) * dir.y, cos(th));
    } else {
      dView = normalize(vec3(ndc.x * uTanHalf.x, ndc.y * uTanHalf.y, 1.0));
    }
    vec3 d = uRigFromView * dView;
    float lon = atan(d.x, d.z);
    float lat = asin(clamp(-d.y, -1.0, 1.0));
    uv = vec2(lon / 6.28318531 + 0.5, 0.5 - lat / 3.14159265);
  } else {
    float cr = cos(uRollRad), sr = sin(uRollRad);
    vec2 r = vec2(ndc.x * cr - ndc.y * sr, ndc.x * sr + ndc.y * cr);
    uv = vec2(0.5 + r.x * 0.5 * uZoom + uPan.x, 0.5 + r.y * 0.5 * uZoom + uPan.y); // ndc.y zeigt nach unten, Zeile 0 ist oben
    if (uv.x < 0.0 || uv.x > 1.0 || uv.y < 0.0 || uv.y > 1.0) { fragColor = vec4(0.0, 0.0, 0.0, 1.0); return; }
  }
  vec3 c = fetchYuv(uY0, uU0, uV0, uv);
  vec3 outc;
  if (uUseLut == 1) outc = texture(uLut, c).rgb;
  else outc = encodeOutput(decodeInput(c, uIn) * uGain0, uOut, uExposure, uIn == 0);
  float l = dot(outc, vec3(0.2627, 0.6780, 0.0593));
  outc = mix(vec3(l), outc, uSat);
  outc = (outc - 0.5) * uContrast + 0.5 + uBright;
  fragColor = vec4(clamp(outc, 0.0, 1.0), 1.0);
}
)GLSL";

// ------------------------------------------------------------ Stitcher

Stitcher::Stitcher() = default;
Stitcher::~Stitcher()
{
    // Ressourcen werden mit dem Kontext freigegeben; explizit nur wenn Kontext aktiv
    if (QOpenGLContext::currentContext() && ready_) {
        if (prog_) glDeleteProgram(prog_);
        if (vao_) glDeleteVertexArrays(1, &vao_);
        if (fbo_) glDeleteFramebuffers(1, &fbo_);
        if (outTex_) glDeleteTextures(1, &outTex_);
        if (lut_) glDeleteTextures(1, &lut_);
        for (auto& t : tex_) glDeleteTextures(3, t);
        glDeleteTextures(2, mask_);
    }
}

bool Stitcher::init(std::string* error)
{
    if (!QOpenGLContext::currentContext()) {
        if (error) *error = "kein aktiver OpenGL-Kontext";
        return false;
    }
    if (!initializeOpenGLFunctions()) {
        if (error) *error = "OpenGL 3.3 Core nicht verfügbar";
        return false;
    }
    glGenVertexArrays(1, &vao_);
    for (auto& t : tex_)
        for (auto& x : t) x = makeTexture();
    for (auto& m : mask_) m = makeTexture();
    glGenFramebuffers(1, &fbo_);
    glGenFramebuffers(1, &probeFbo_);
    glGenTextures(1, &probeTex_);
    glBindTexture(GL_TEXTURE_2D, probeTex_);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_NEAREST);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_NEAREST);
    glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA32F, kSeamN, kSeamRows, 0, GL_RGBA, GL_FLOAT, nullptr);
    glBindFramebuffer(GL_FRAMEBUFFER, probeFbo_);
    glFramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, probeTex_, 0);
    glBindFramebuffer(GL_FRAMEBUFFER, 0);
    glGenTextures(1, &seamTex_);
    glBindTexture(GL_TEXTURE_2D, seamTex_);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_REPEAT);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
    std::vector<float> zero(kSeamN, 0.f);
    glTexImage2D(GL_TEXTURE_2D, 0, GL_R32F, kSeamN, 1, 0, GL_RED, GL_FLOAT, zero.data());
    glGenFramebuffers(1, &cutFbo_);
    glGenTextures(1, &cutTex_);
    glBindTexture(GL_TEXTURE_2D, cutTex_);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_NEAREST);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_NEAREST);
    glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA32F, kCutPhi, kCutDel, 0, GL_RGBA, GL_FLOAT, nullptr);
    glBindFramebuffer(GL_FRAMEBUFFER, cutFbo_);
    glFramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, cutTex_, 0);
    glBindFramebuffer(GL_FRAMEBUFFER, 0);
    glGenTextures(1, &shiftTex_);
    glBindTexture(GL_TEXTURE_2D, shiftTex_);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_REPEAT);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
    std::vector<float> zero2(kCutPhi, 0.f);
    glTexImage2D(GL_TEXTURE_2D, 0, GL_R32F, kCutPhi, 1, 0, GL_RED, GL_FLOAT, zero2.data());
    glGenFramebuffers(1, &flowFbo_);
    glGenTextures(1, &flowTex_);
    glBindTexture(GL_TEXTURE_2D, flowTex_);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_NEAREST);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_NEAREST);
    glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA32F, kCutPhi, kFlowN, 0, GL_RGBA, GL_FLOAT, nullptr);
    glBindFramebuffer(GL_FRAMEBUFFER, flowFbo_);
    glFramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, flowTex_, 0);
    glBindFramebuffer(GL_FRAMEBUFFER, 0);
    glGenTextures(1, &dispTex_);
    glBindTexture(GL_TEXTURE_2D, dispTex_);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_REPEAT);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
    glTexImage2D(GL_TEXTURE_2D, 0, GL_R32F, kCutPhi, 1, 0, GL_RED, GL_FLOAT, zero2.data());
    ready_ = true;
    return true;
}

GLuint Stitcher::makeTexture()
{
    GLuint t;
    glGenTextures(1, &t);
    glBindTexture(GL_TEXTURE_2D, t);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
    return t;
}

static GLuint compileShader(QOpenGLFunctions_3_3_Core* gl, GLenum type, const std::string& src, std::string& log)
{
    GLuint s = gl->glCreateShader(type);
    const char* c = src.c_str();
    gl->glShaderSource(s, 1, &c, nullptr);
    gl->glCompileShader(s);
    GLint ok = 0;
    gl->glGetShaderiv(s, GL_COMPILE_STATUS, &ok);
    if (!ok) {
        char buf[4096];
        GLsizei n = 0;
        gl->glGetShaderInfoLog(s, sizeof buf, &n, buf);
        log.assign(buf, size_t(n));
        gl->glDeleteShader(s);
        return 0;
    }
    return s;
}

bool Stitcher::compile(const Rig& rig, const Adjust& adj)
{
    std::ostringstream src;
    src << FRAG_HEAD << color::glsl() << rig.lens(0, adj).glsl("lens0") << rig.lens(1, adj).glsl("lens1") << FRAG_MAIN;
    fragSrc_ = src.str();
    std::string log;
    GLuint vs = compileShader(this, GL_VERTEX_SHADER, VERT, log);
    if (!vs) {
        error_ = "Vertex-Shader: " + log;
        return false;
    }
    GLuint fs = compileShader(this, GL_FRAGMENT_SHADER, fragSrc_, log);
    if (!fs) {
        error_ = "Fragment-Shader: " + log;
        glDeleteShader(vs);
        return false;
    }
    GLuint p = glCreateProgram();
    glAttachShader(p, vs);
    glAttachShader(p, fs);
    glLinkProgram(p);
    glDeleteShader(vs);
    glDeleteShader(fs);
    GLint ok = 0;
    glGetProgramiv(p, GL_LINK_STATUS, &ok);
    if (!ok) {
        char buf[4096];
        GLsizei n = 0;
        glGetProgramInfoLog(p, sizeof buf, &n, buf);
        error_ = "Shader-Link: " + std::string(buf, size_t(n));
        glDeleteProgram(p);
        return false;
    }
    if (prog_) glDeleteProgram(prog_);
    prog_ = p;
    return true;
}

static double pointPolyDistance(double x, double y, const std::vector<dvec2>& poly)
{
    // positiver Abstand außerhalb, negativ innerhalb
    size_t n = poly.size();
    bool inside = false;
    double best = 1e18;
    for (size_t i = 0, j = n - 1; i < n; j = i++) {
        const dvec2& a = poly[j];
        const dvec2& b = poly[i];
        if ((a.y > y) != (b.y > y) && x < (b.x - a.x) * (y - a.y) / (b.y - a.y) + a.x) inside = !inside;
        dvec2 ab = b - a;
        double t = glm::dot(dvec2(x, y) - a, ab) / std::max(1e-12, glm::dot(ab, ab));
        t = std::clamp(t, 0.0, 1.0);
        dvec2 c = a + ab * t;
        best = std::min(best, std::hypot(x - c.x, y - c.y));
    }
    return inside ? -best : best;
}

void Stitcher::buildMask(int which, const Rig& rig, const Adjust& adj)
{
    const int N = 512;
    Lens l = rig.lens(which, adj);
    const auto& occ = rig.lenses[size_t(which)].occlusion;
    std::vector<uint8_t> m(size_t(N) * N);
    double feather = std::max(2.0, l.w * 0.015);
    for (int y = 0; y < N; ++y) {
        for (int x = 0; x < N; ++x) {
            double u = (x + 0.5) / N * l.w - 0.5;
            double v = (y + 0.5) / N * l.h - 0.5;
            double d = l.insideMargin(u, v);
            if (occ.size() >= 3) d = std::min(d, pointPolyDistance(u, v, occ));
            double val = std::clamp(d / feather, 0.0, 1.0);
            m[size_t(y) * N + x] = uint8_t(std::lround(val * 255));
        }
    }
    glBindTexture(GL_TEXTURE_2D, mask_[which]);
    glPixelStorei(GL_UNPACK_ALIGNMENT, 1);
    glTexImage2D(GL_TEXTURE_2D, 0, GL_R8, N, N, 0, GL_RED, GL_UNSIGNED_BYTE, m.data());
}

bool Stitcher::compileSingle()
{
    std::ostringstream src;
    src << FRAG_HEAD << color::glsl() << FRAG_SINGLE;
    fragSrc_ = src.str();
    std::string log;
    GLuint vs = compileShader(this, GL_VERTEX_SHADER, VERT, log);
    GLuint fs = vs ? compileShader(this, GL_FRAGMENT_SHADER, fragSrc_, log) : 0;
    if (!vs || !fs) {
        error_ = "Shader (einfache Quelle): " + log;
        if (vs) glDeleteShader(vs);
        return false;
    }
    GLuint p = glCreateProgram();
    glAttachShader(p, vs);
    glAttachShader(p, fs);
    glLinkProgram(p);
    glDeleteShader(vs);
    glDeleteShader(fs);
    GLint ok = 0;
    glGetProgramiv(p, GL_LINK_STATUS, &ok);
    if (!ok) {
        error_ = "Shader-Link (einfache Quelle)";
        glDeleteProgram(p);
        return false;
    }
    if (prog_) glDeleteProgram(prog_);
    prog_ = p;
    return true;
}

bool Stitcher::setSingle(SingleKind kind, int w, int h, std::string* error)
{
    if (!ready_) {
        if (error) *error = "Renderer nicht bereit";
        return false;
    }
    single_ = kind == SingleKind::Equirect ? 0 : 1;
    trackW_ = w;
    trackH_ = h;
    rig_ = Rig::ideal(w, 200);
    adj_ = Adjust {};
    if (!compileSingle()) {
        if (error) *error = error_;
        return false;
    }
    return true;
}

bool Stitcher::setRig(const Rig& rig, const Adjust& adj, int trackW, int trackH, std::string* error)
{
    single_ = -1;
    if (!ready_ || rig.lenses.size() < 2) {
        if (error) *error = "Renderer nicht bereit";
        return false;
    }
    rig_ = rig;
    adj_ = adj;
    trackW_ = trackW;
    trackH_ = trackH;
    // Linsenmodelle auf die tatsächliche Spurgröße bringen
    for (auto& l : rig_.lenses) {
        if (std::abs(l.lens.w - trackW) > 0.5 && l.lens.w > 0) {
            double f = trackW / l.lens.w;
            l.lens = l.lens.scaled(f);
            for (auto& p : l.occlusion) p = (p + 0.5) * f - 0.5;
        }
    }
    if (!compile(rig_, adj_)) {
        if (error) *error = error_;
        return false;
    }
    buildMask(0, rig_, adj_);
    buildMask(1, rig_, adj_);
    gain_ = adj.gain;
    return true;
}

void Stitcher::uploadPlane(GLuint tex, const uint8_t* data, int w, int h, int bps, int stride)
{
    glBindTexture(GL_TEXTURE_2D, tex);
    glPixelStorei(GL_UNPACK_ALIGNMENT, 1);
    glPixelStorei(GL_UNPACK_ROW_LENGTH, stride / bps);
    if (bps == 2) glTexImage2D(GL_TEXTURE_2D, 0, GL_R16, w, h, 0, GL_RED, GL_UNSIGNED_SHORT, data);
    else glTexImage2D(GL_TEXTURE_2D, 0, GL_R8, w, h, 0, GL_RED, GL_UNSIGNED_BYTE, data);
    glPixelStorei(GL_UNPACK_ROW_LENGTH, 0);
    // Mipmaps für das Grobband der Zwei-Band-Überblendung
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR_MIPMAP_LINEAR);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
    glGenerateMipmap(GL_TEXTURE_2D);
}

bool Stitcher::upload(const media::Frame& a, const media::Frame& b, bool sideBySide, bool sbsLensOrder)
{
    if (!ready_ || a.empty()) return false;
    sbs_ = sideBySide;
    sbsLensOrder_ = sbsLensOrder;
    texW_ = a.width;
    texH_ = a.height;
    bitDepth_ = a.bitDepth;
    fullRange_ = a.fullRange;
    frameSpace_ = a.colorSpace;
    int bps = int(a.bytesPerSample());
    uploadPlane(tex_[0][0], a.y.data(), a.width, a.height, bps, int(a.strideY()));
    uploadPlane(tex_[0][1], a.u.data(), a.chromaW(), a.chromaH(), bps, int(a.strideC()));
    uploadPlane(tex_[0][2], a.v.data(), a.chromaW(), a.chromaH(), bps, int(a.strideC()));
    if (!sideBySide) {
        if (b.empty()) return false;
        uploadPlane(tex_[1][0], b.y.data(), b.width, b.height, bps, int(b.strideY()));
        uploadPlane(tex_[1][1], b.u.data(), b.chromaW(), b.chromaH(), bps, int(b.strideC()));
        uploadPlane(tex_[1][2], b.v.data(), b.chromaW(), b.chromaH(), bps, int(b.strideC()));
    }
    return true;
}

bool Stitcher::loadLut(const std::string& path, std::string* error)
{
    int n = 0;
    std::vector<float> data;
    if (!color::readCube(path, n, data, error)) return false;
    if (!lut_) {
        glGenTextures(1, &lut_);
        glBindTexture(GL_TEXTURE_3D, lut_);
        glTexParameteri(GL_TEXTURE_3D, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
        glTexParameteri(GL_TEXTURE_3D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
        glTexParameteri(GL_TEXTURE_3D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
        glTexParameteri(GL_TEXTURE_3D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
        glTexParameteri(GL_TEXTURE_3D, GL_TEXTURE_WRAP_R, GL_CLAMP_TO_EDGE);
    }
    glBindTexture(GL_TEXTURE_3D, lut_);
    glTexImage3D(GL_TEXTURE_3D, 0, GL_RGB16F, n, n, n, 0, GL_RGB, GL_FLOAT, data.data());
    return true;
}

bool Stitcher::ensureOutput(int w, int h)
{
    if (outW_ == w && outH_ == h && outTex_) return true;
    if (!outTex_) glGenTextures(1, &outTex_);
    glBindTexture(GL_TEXTURE_2D, outTex_);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
    glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA16, w, h, 0, GL_RGBA, GL_UNSIGNED_SHORT, nullptr);
    glBindFramebuffer(GL_FRAMEBUFFER, fbo_);
    glFramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, outTex_, 0);
    bool ok = glCheckFramebufferStatus(GL_FRAMEBUFFER) == GL_FRAMEBUFFER_COMPLETE;
    glBindFramebuffer(GL_FRAMEBUFFER, 0);
    if (!ok) {
        error_ = "Framebuffer unvollständig";
        return false;
    }
    outW_ = w;
    outH_ = h;
    return true;
}

static void setMat3(QOpenGLFunctions_3_3_Core* gl, GLint loc, const dmat3& m)
{
    float f[9];
    for (int c = 0; c < 3; ++c)
        for (int r = 0; r < 3; ++r) f[c * 3 + r] = float(m[c][r]);
    gl->glUniformMatrix3fv(loc, 1, GL_FALSE, f);
}

bool Stitcher::render(const View& view, const ColorSettings& cs, int targetFbo)
{
    if (!ready_ || !prog_) {
        error_ = "Shader fehlt";
        return false;
    }
    int w = view.width, h = view.height;
    if (targetFbo < 0) {
        if (!ensureOutput(w, h)) return false;
        glBindFramebuffer(GL_FRAMEBUFFER, fbo_);
    } else {
        glBindFramebuffer(GL_FRAMEBUFFER, GLuint(targetFbo));
    }
    glViewport(0, 0, w, h);
    glDisable(GL_DEPTH_TEST);
    glDisable(GL_BLEND);
    glUseProgram(prog_);
    auto U = [&](const char* n) { return glGetUniformLocation(prog_, n); };
    const char* texNames[8] = { "uY0", "uU0", "uV0", "uY1", "uU1", "uV1", "uM0", "uM1" };
    GLuint texIds[8] = { tex_[0][0], tex_[0][1], tex_[0][2], sbs_ ? tex_[0][0] : tex_[1][0], sbs_ ? tex_[0][1] : tex_[1][1], sbs_ ? tex_[0][2] : tex_[1][2], mask_[0], mask_[1] };
    for (int i = 0; i < 8; ++i) {
        glActiveTexture(GL_TEXTURE0 + i);
        glBindTexture(GL_TEXTURE_2D, texIds[i]);
        glUniform1i(U(texNames[i]), i);
    }
    glActiveTexture(GL_TEXTURE8);
    glBindTexture(GL_TEXTURE_3D, lut_);
    glUniform1i(U("uLut"), 8);
    setMat3(this, U("uRigFromView"), view.rigFromView);
    {
        dmat3 inv = glm::inverse(view.rigFromView);
        dmat3 top = view.rolling ? view.rigFromViewTop * inv : dmat3(1.0), bottom = view.rolling ? view.rigFromViewBottom * inv : dmat3(1.0);
        setMat3(this, U("uRollTop0"), top);
        setMat3(this, U("uRollBottom0"), bottom);
        // zweiter Sensor ggf. um 180° gedreht verbaut: dann wurde die gespeicherte oberste Zeile zuletzt gelesen
        setMat3(this, U("uRollTop1"), adj_.rollingFlip2 ? bottom : top);
        setMat3(this, U("uRollBottom1"), adj_.rollingFlip2 ? top : bottom);
        glUniform1i(U("uRolling"), view.rolling ? 1 : 0);
    }
    dmat3 id(1.0);
    setMat3(this, U("uRot0"), rig_.worldToLens(0, adj_, id));
    setMat3(this, U("uRot1"), rig_.worldToLens(1, adj_, id));
    int proj = 0;
    if (view.projection == Projection::Equirect) proj = 1;
    else if (view.projection == Projection::Fisheye) proj = 2;
    else if (view.projection == Projection::Stereographic) proj = 3;
    else if (view.projection == Projection::Panini) proj = 4;
    else if (view.projection == Projection::Cylindrical) proj = 5;
    glUniform1i(U("uProj"), proj);
    double maxFov = view.projection == Projection::Flat ? 160.0 : (view.projection == Projection::Panini ? 250.0 : 360.0);
    double hf = std::clamp(view.hfovDeg, 1.0, maxFov);
    double th = std::tan(hf * D2R / 2);
    glUniform2f(U("uTanHalf"), float(th), float(th * h / std::max(1, w)));
    glUniform1f(U("uFov"), float(hf * D2R));
    glUniform1f(U("uAspect"), float(double(w) / std::max(1, h)));
    glUniform1i(U("uMirror"), view.mirror ? 1 : 0);
    glUniform1f(U("uBright"), float(cs.brightness));
    glUniform1f(U("uContrast"), float(cs.contrast));
    glUniform1f(U("uSat"), float(cs.saturation));
    // Objektivbild = ganze Spur, bei side-by-side die linke/rechte Hälfte der Textur
    double lensW = trackW_;
    glUniform2f(U("uTexPx"), float(texW_), float(texH_));
    glUniform2f(U("uLensPx"), float(lensW), float(trackH_));
    // side-by-side: Vorschau-Proxys liegen in Objektiv-Reihenfolge (links = Objektiv 0), Originaldateien in Spur-Reihenfolge
    int t0 = sbsLensOrder_ ? 0 : rig_.lenses[0].track, t1 = sbsLensOrder_ ? 1 : rig_.lenses[1].track;
    glUniform2f(U("uOff0"), sbs_ ? float(t0 == 1 ? lensW : 0) : 0.f, 0.f);
    glUniform2f(U("uOff1"), sbs_ ? float(t1 == 1 ? lensW : 0) : 0.f, 0.f);
    glUniform1f(U("uYuvScale"), bitDepth_ > 8 ? 65535.0f / 1023.0f : 1.0f);
    glUniform1i(U("uRange"), fullRange_ ? 1 : 0);
    glUniform1i(U("uMatrix"), frameSpace_.find("2020") != std::string::npos ? 1 : 0);
    glUniform1f(U("uGain0"), float(gain_[0]));
    glUniform1f(U("uGain1"), float(gain_[1]));
    glUniform1f(U("uBlend"), float(std::max(0.2, adj_.blendDeg) * D2R));
    glUniform1f(U("uBlendWide"), float(std::max(adj_.blendDeg, adj_.blendWideDeg) * D2R));
    // Grobband: Mipmap-Stufe so, dass ein Texel etwa 1° deckt (Objektivbild ~200° breit)
    glUniform1f(U("uLowLod"), float(std::clamp(std::log2(std::max(1.0, trackW_ / 200.0)), 0.0, 8.0)));
    glActiveTexture(GL_TEXTURE9);
    glBindTexture(GL_TEXTURE_2D, seamTex_);
    glUniform1i(U("uSeam"), 9);
    glUniform1i(U("uSeamOn"), adj_.seamGain && single_ < 0 ? 1 : 0);
    glActiveTexture(GL_TEXTURE10);
    glBindTexture(GL_TEXTURE_2D, shiftTex_);
    glUniform1i(U("uShift"), 10);
    glUniform1i(U("uShiftOn"), adj_.seamCut && single_ < 0 ? 1 : 0);
    glUniform1f(U("uCutMax"), float(kCutMaxDeg * D2R));
    glActiveTexture(GL_TEXTURE11);
    glBindTexture(GL_TEXTURE_2D, dispTex_);
    glUniform1i(U("uFlow"), 11);
    glUniform1i(U("uFlowOn"), adj_.seamFlow && single_ < 0 ? 1 : 0);
    glUniform1f(U("uFlowMin"), float(kFlowMinDeg * D2R));
    glUniform1f(U("uFlowMax"), float(kFlowMaxDeg * D2R));
    glUniform1i(U("uProbe"), 0);
    {
        dvec3 sd(adj_.stickDir[0], adj_.stickDir[1], adj_.stickDir[2]);
        double n = glm::length(sd);
        if (n > 1e-9) sd /= n;
        glUniform3f(U("uStick"), float(sd.x), float(sd.y), float(sd.z));
        glUniform1f(U("uStickCos"), adj_.stickConeDeg > 0 ? float(std::cos(adj_.stickConeDeg * D2R)) : 2.0f);
    }
    glUniform1f(U("uMaxTheta0"), float(rig_.lens(0, adj_).maxTheta));
    glUniform1f(U("uMaxTheta1"), float(rig_.lens(1, adj_).maxTheta));
    glUniform1f(U("uExposure"), float(cs.exposure));
    glUniform1i(U("uIn"), color::inputCode(cs.input));
    glUniform1i(U("uOut"), color::outputCode(cs.output));
    glUniform1i(U("uUseLut"), cs.useLut && lut_ ? 1 : 0);
    if (single_ >= 0) {
        glUniform1i(U("uSingle"), single_);
        // flache Quelle: Blickwinkel als Zoom/Schwenk im Bild (90° = ganzes Bild)
        double yaw, pitch, roll;
        std::tie(yaw, pitch, roll) = toV360(view.rigFromView);
        glUniform2f(U("uPan"), float(std::clamp(yaw / 180.0, -0.5, 0.5)), float(std::clamp(-pitch / 180.0, -0.5, 0.5)));
        glUniform1f(U("uZoom"), float(std::clamp(hf / 90.0, 0.1, 1.0)));
        glUniform1f(U("uRollRad"), float(roll * D2R));
    }
    if (single_ < 0 && (adj_.seamGain || adj_.seamCut || adj_.seamFlow)) {
        if (adj_.seamGain) analyzeSeam(U("uProbe"));
        if (adj_.seamFlow) findFlow(U("uProbe"));
        if (adj_.seamCut) findSeam(U("uProbe"));
        // Ziel wieder binden
        glBindFramebuffer(GL_FRAMEBUFFER, targetFbo < 0 ? fbo_ : GLuint(targetFbo));
        glViewport(0, 0, w, h);
    }
    glBindVertexArray(vao_);
    glDrawArrays(GL_TRIANGLES, 0, 3);
    glBindVertexArray(0);
    return true;
}

void Stitcher::analyzeSeam(GLint uProbeLoc)
{
    glBindFramebuffer(GL_FRAMEBUFFER, probeFbo_);
    glViewport(0, 0, kSeamN, kSeamRows);
    glUniform1i(uProbeLoc, 1);
    glBindVertexArray(vao_);
    glDrawArrays(GL_TRIANGLES, 0, 3);
    glBindVertexArray(0);
    glUniform1i(uProbeLoc, 0);
    std::vector<float> px(size_t(kSeamN) * kSeamRows * 4);
    glReadPixels(0, 0, kSeamN, kSeamRows, GL_RGBA, GL_FLOAT, px.data());
    // je Azimut: D(δ) = log2(L1/L0) über die Neigung δ (±4°) als Gerade gefittet; der Achsenabschnitt (δ = 0) ist der
    // Belichtungsunterschied genau an der Naht. (Der Randabfall der Objektive – die Steigung – liegt bei X4 und Avata
    // unter 2 % je 10° und wird nicht korrigiert.)
    const double delMax = 0.1396 * 0.5; // ±4° in rad (wie im Messpass)
    std::vector<float> lg(kSeamN, 0.f);
    std::vector<int> ok(kSeamN, 0);
    for (int x = 0; x < kSeamN; ++x) {
        double sx = 0, sy = 0, sxx = 0, sxy = 0;
        int n = 0;
        for (int y = 0; y < kSeamRows; ++y) {
            const float* p = &px[(size_t(y) * kSeamN + x) * 4];
            if (p[2] < 0.5f || p[0] < 1e-4f || p[1] < 1e-4f) continue;
            double del = ((y + 0.5) / kSeamRows - 0.5) * 2.0 * delMax;
            double d = std::clamp(std::log2(double(p[1]) / p[0]), -3.0, 3.0);
            sx += del;
            sy += d;
            sxx += del * del;
            sxy += del * d;
            ++n;
        }
        if (n >= 2) {
            double den = n * sxx - sx * sx;
            double b = n >= 3 && std::abs(den) > 1e-12 ? (n * sxy - sx * sy) / den : 0.0;
            lg[x] = float(std::clamp((sy - b * sx) / n, -2.0, 2.0));
            ok[x] = 1;
        }
    }
    // Lücken (gesättigt/verdeckt) vom nächsten gültigen Nachbarn füllen
    int valid = 0;
    for (int v : ok) valid += v;
    if (valid == 0) return;
    for (int x = 0; x < kSeamN; ++x) {
        if (ok[x]) continue;
        for (int d = 1; d < kSeamN; ++d) {
            int a = (x - d + kSeamN) % kSeamN, b = (x + d) % kSeamN;
            if (ok[a] || ok[b]) {
                lg[x] = ok[a] && ok[b] ? 0.5f * (lg[a] + lg[b]) : (ok[a] ? lg[a] : lg[b]);
                break;
            }
        }
    }
    // zirkulär glätten (σ ≈ 2 Felder ≈ 11°)
    std::vector<float> sm(kSeamN, 0.f);
    for (int x = 0; x < kSeamN; ++x) {
        double acc = 0, wsum = 0;
        for (int d = -5; d <= 5; ++d) {
            double wgt = std::exp(-0.5 * d * d / 4.0);
            acc += wgt * lg[size_t((x + d + kSeamN) % kSeamN)];
            wsum += wgt;
        }
        sm[size_t(x)] = float(acc / wsum);
    }
    // zeitlich glätten (kein Flackern)
    if (!seamValid_ || seamLog_.size() != size_t(kSeamN)) {
        seamLog_ = sm;
        seamValid_ = true;
    } else {
        for (int x = 0; x < kSeamN; ++x) seamLog_[size_t(x)] = 0.7f * seamLog_[size_t(x)] + 0.3f * sm[size_t(x)];
    }
    if (std::getenv("VA_DEBUG_SEAM")) {
        double ma = 0;
        for (float v : sm) ma += v;
        std::fprintf(stderr, "Naht: Belichtungsunterschied mittel %.3f EV, gültig %d/%d\n", ma / kSeamN, valid, kSeamN);
    }
    glActiveTexture(GL_TEXTURE9);
    glBindTexture(GL_TEXTURE_2D, seamTex_);
    glTexSubImage2D(GL_TEXTURE_2D, 0, 0, 0, kSeamN, 1, GL_RED, GL_FLOAT, seamLog_.data());
}

std::vector<int> Stitcher::dpPath(const std::vector<float>& cost, int P, int D, float lambda) const
{
    // dynamische Programmierung entlang des Azimuts (zirkulär: zwei Durchläufe, der zweite startet beim Ergebnis des ersten)
    std::vector<float> acc(size_t(P) * D);
    std::vector<int> from(size_t(P) * D);
    auto run = [&](int startY) {
        for (int y = 0; y < D; ++y) acc[size_t(y)] = cost[size_t(y)] + (startY < 0 ? 0.f : lambda * std::abs(y - startY));
        for (int x = 1; x < P; ++x)
            for (int y = 0; y < D; ++y) {
                float best = 1e30f;
                int bi = y;
                for (int k = std::max(0, y - 4); k <= std::min(D - 1, y + 4); ++k) {
                    float v = acc[size_t(x - 1) * D + k] + lambda * std::abs(y - k);
                    if (v < best) { best = v; bi = k; }
                }
                acc[size_t(x) * D + y] = best + cost[size_t(x) * D + y];
                from[size_t(x) * D + y] = bi;
            }
        int endY = 0;
        for (int y = 1; y < D; ++y)
            if (acc[size_t(P - 1) * D + y] < acc[size_t(P - 1) * D + endY]) endY = y;
        std::vector<int> path((size_t)P);
        for (int x = P - 1, y = endY; x >= 0; --x) {
            path[size_t(x)] = y;
            y = from[size_t(x) * D + y];
        }
        return path;
    };
    auto path = run(-1);
    return run(path.back());
}

void Stitcher::findSeam(GLint uProbeLoc)
{
    glBindFramebuffer(GL_FRAMEBUFFER, cutFbo_);
    glViewport(0, 0, kCutPhi, kCutDel);
    glUniform1i(uProbeLoc, 2);
    glBindVertexArray(vao_);
    glDrawArrays(GL_TRIANGLES, 0, 3);
    glBindVertexArray(0);
    glUniform1i(uProbeLoc, 0);
    std::vector<float> px(size_t(kCutPhi) * kCutDel * 4);
    glReadPixels(0, 0, kCutPhi, kCutDel, GL_RGBA, GL_FLOAT, px.data());
    // Kosten je (Azimut, Verschiebung); ungültig = teuer; leichte Bevorzugung der Mitte
    const int P = kCutPhi, D = kCutDel, mid = D / 2;
    // Kosten: Bildunterschied + leichte Bevorzugung der Mitte + Beharrung auf dem vorigen Verlauf (kein Flackern)
    const double stepRad = 2.0 * kCutMaxDeg * D2R / (D - 1);
    std::vector<float> cost(size_t(P) * D);
    for (int x = 0; x < P; ++x) {
        double prevY = shiftValid_ && shift_.size() == size_t(P) ? mid + shift_[size_t(x)] / stepRad : mid;
        for (int y = 0; y < D; ++y) {
            const float* p = &px[(size_t(y) * P + x) * 4];
            float c = p[1] > 0.5f ? std::min(p[0], 4.0f) : 4.0f;
            cost[size_t(x) * D + y] = c + 0.004f * std::abs(y - mid) + 0.02f * float(std::abs(y - prevY));
        }
    }
    auto path = dpPath(cost, P, D, 0.06f);
    if (std::getenv("VA_DEBUG_SEAM")) {
        double sum = 0;
        int n = 0;
        for (int x = 0; x < P; ++x) {
            const float* p = &px[(size_t(path[size_t(x)]) * P + x) * 4];
            if (p[1] > 0.5f) { sum += p[0]; ++n; }
        }
        std::fprintf(stderr, "Nahtkosten entlang des Verlaufs: %.4f (n=%d)\n", n ? sum / n : 0.0, n);
    }
    std::vector<float> sh((size_t)P);
    for (int x = 0; x < P; ++x) sh[size_t(x)] = float((path[size_t(x)] - mid) * (2.0 * kCutMaxDeg * D2R) / (D - 1));
    if (!shiftValid_ || shift_.size() != size_t(P)) {
        shift_ = sh;
        shiftValid_ = true;
    } else {
        double jump = 0;
        for (int x = 0; x < P; ++x) jump += std::abs(sh[size_t(x)] - shift_[size_t(x)]);
        if (std::getenv("VA_DEBUG_SEAM")) std::fprintf(stderr, "Nahtsuche: mittlere Änderung %.2f° je Azimut\n", jump / P * R2D);
        for (int x = 0; x < P; ++x) shift_[size_t(x)] = 0.6f * shift_[size_t(x)] + 0.4f * sh[size_t(x)];
    }
    glActiveTexture(GL_TEXTURE10);
    glBindTexture(GL_TEXTURE_2D, shiftTex_);
    glTexSubImage2D(GL_TEXTURE_2D, 0, 0, 0, P, 1, GL_RED, GL_FLOAT, shift_.data());
}

void Stitcher::findFlow(GLint uProbeLoc)
{
    glBindFramebuffer(GL_FRAMEBUFFER, flowFbo_);
    glViewport(0, 0, kCutPhi, kFlowN);
    glUniform1i(uProbeLoc, 3);
    glBindVertexArray(vao_);
    glDrawArrays(GL_TRIANGLES, 0, 3);
    glBindVertexArray(0);
    glUniform1i(uProbeLoc, 0);
    std::vector<float> px(size_t(kCutPhi) * kFlowN * 4);
    glReadPixels(0, 0, kCutPhi, kFlowN, GL_RGBA, GL_FLOAT, px.data());
    const int P = kCutPhi, D = kFlowN;
    // Disparität 0 liegt bei y0; leichte Bevorzugung von 0 (ferne Dinge)
    const double stepDeg = (kFlowMaxDeg - kFlowMinDeg) / (D - 1);
    const int y0 = int(std::lround(-kFlowMinDeg / stepDeg));
    std::vector<float> cost(size_t(P) * D);
    for (int x = 0; x < P; ++x) {
        double prevY = dispValid_ && disp_.size() == size_t(P) ? (disp_[size_t(x)] * R2D - kFlowMinDeg) / stepDeg : y0;
        for (int y = 0; y < D; ++y) {
            const float* p = &px[(size_t(y) * P + x) * 4];
            float c = p[1] > 0.5f ? std::min(p[0], 4.0f) : 4.0f;
            cost[size_t(x) * D + y] = c + 0.006f * std::abs(y - y0) + 0.02f * float(std::abs(y - prevY));
        }
    }
    auto path = dpPath(cost, P, D, 0.05f);
    std::vector<float> dv((size_t)P);
    for (int x = 0; x < P; ++x) dv[size_t(x)] = float((kFlowMinDeg + path[size_t(x)] * stepDeg) * D2R);
    if (!dispValid_ || disp_.size() != size_t(P)) {
        disp_ = dv;
        dispValid_ = true;
    } else {
        double jump = 0;
        for (int x = 0; x < P; ++x) jump += std::abs(dv[size_t(x)] - disp_[size_t(x)]);
        if (std::getenv("VA_DEBUG_SEAM")) std::fprintf(stderr, "Parallaxe: mittlere Änderung %.2f° je Azimut\n", jump / P * R2D);
        for (int x = 0; x < P; ++x) disp_[size_t(x)] = 0.6f * disp_[size_t(x)] + 0.4f * dv[size_t(x)];
    }
    glActiveTexture(GL_TEXTURE11);
    glBindTexture(GL_TEXTURE_2D, dispTex_);
    glTexSubImage2D(GL_TEXTURE_2D, 0, 0, 0, P, 1, GL_RED, GL_FLOAT, disp_.data());
}

bool Stitcher::readPixels(std::vector<uint16_t>& out, bool withAlpha)
{
    if (!outTex_) return false;
    glBindFramebuffer(GL_FRAMEBUFFER, fbo_);
    int ch = withAlpha ? 4 : 3;
    std::vector<uint16_t> tmp(size_t(outW_) * outH_ * ch);
    glPixelStorei(GL_PACK_ALIGNMENT, 1);
    glReadPixels(0, 0, outW_, outH_, withAlpha ? GL_RGBA : GL_RGB, GL_UNSIGNED_SHORT, tmp.data());
    glBindFramebuffer(GL_FRAMEBUFFER, 0);
    out.resize(tmp.size());
    size_t row = size_t(outW_) * ch;
    for (int y = 0; y < outH_; ++y) std::memcpy(out.data() + size_t(y) * row, tmp.data() + size_t(outH_ - 1 - y) * row, row * 2);
    return true;
}

bool Stitcher::readPixels8(std::vector<uint8_t>& out, bool withAlpha)
{
    if (!outTex_) return false;
    glBindFramebuffer(GL_FRAMEBUFFER, fbo_);
    int ch = withAlpha ? 4 : 3;
    std::vector<uint8_t> tmp(size_t(outW_) * outH_ * ch);
    glPixelStorei(GL_PACK_ALIGNMENT, 1);
    glReadPixels(0, 0, outW_, outH_, withAlpha ? GL_RGBA : GL_RGB, GL_UNSIGNED_BYTE, tmp.data());
    glBindFramebuffer(GL_FRAMEBUFFER, 0);
    out.resize(tmp.size());
    size_t row = size_t(outW_) * ch;
    for (int y = 0; y < outH_; ++y) std::memcpy(out.data() + size_t(y) * row, tmp.data() + size_t(outH_ - 1 - y) * row, row);
    return true;
}

} // namespace va::render
