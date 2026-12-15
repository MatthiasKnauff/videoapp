'use strict';
/*
 * Farbe: Umrechnung aller Quellen (SDR, HLG, PQ, D-Log M, Log mit LUT) in
 * ein gemeinsames Ziel (HDR HLG, HDR10/PQ oder SDR Rec.709).
 *
 * D-Log M: Kurve und Farbraum-Matrix aus OpenOSV (Apache-2.0,
 * Copyright 2026 The OpenOSV Contributors), include/osv/color/DlogM.h und
 * include/osv/color/Matrices.h. Daraus erzeugen wir 3D-LUTs (.cube) für
 * FFmpegs lut3d-Filter.
 */
const fs = require('fs');
const path = require('path');

const DLOGM = {
  osmo360: { xShift: -2.360862594, yShift: 0.630835854, scale: 6.691455736, slope: 1.011886004, slope2: 3.035658045, intercept: 0.822056039, mid: 0.00786506109, cut: 0.406199919 },
  avata360: { xShift: -2.668848182, yShift: 0.675351607, scale: 6.490939315, slope: 1.010880517, slope2: 3.032641596, intercept: 1.083523670, mid: 0.00849230825, cut: 0.535930621 }
};
// Kamera-Farbraum → Rec.2020 (linear), zeilenweise
const NATIVE_TO_2020 = {
  osmo360: [[0.807268560, 0.152663648, 0.040067792], [0.042878162, 0.990737677, -0.033615828], [-0.009603872, -0.094263740, 1.103867650]],
  avata360: [[0.750926971, 0.190621704, 0.058451325], [0.018074622, 0.940968931, 0.040956438], [-0.008520790, -0.100171611, 1.108692408]]
};
// Rec.2020 → Rec.709 (linear)
const BT2020_TO_709 = [[1.660491, -0.587641, -0.072850], [-0.124550, 1.132900, -0.008349], [-0.018151, -0.100579, 1.118730]];

function curveFor(model) {
  return /avata/i.test(model || '') ? 'avata360' : 'osmo360';
}

/** D-Log M-Code (0..1) → szenen-lineares Licht (18 % Grau = 0,18). */
function dlogmToLinear(code, c) {
  const tmp = Math.pow(2, c.scale * code + c.yShift) + c.xShift;
  return (tmp < c.cut ? tmp * c.slope + c.intercept : tmp * c.slope2) * c.mid;
}

function mul(m, v) {
  return [
    m[0][0] * v[0] + m[0][1] * v[1] + m[0][2] * v[2],
    m[1][0] * v[0] + m[1][1] * v[1] + m[1][2] * v[2],
    m[2][0] * v[0] + m[2][1] * v[1] + m[2][2] * v[2]
  ];
}

// --- Übertragungsfunktionen (BT.2100 / BT.709)
const HLG = { a: 0.17883277, b: 0.28466892, c: 0.55991073 };
function hlgOetf(e) {
  e = Math.max(0, Math.min(1, e));
  return e <= 1 / 12 ? Math.sqrt(3 * e) : HLG.a * Math.log(12 * e - HLG.b) + HLG.c;
}
function pqOetf(nits) {
  const y = Math.max(0, Math.min(10000, nits)) / 10000;
  const m1 = 0.1593017578125, m2 = 78.84375, c1 = 0.8359375, c2 = 18.8515625, c3 = 18.6875;
  const p = Math.pow(y, m1);
  return Math.pow((c1 + c2 * p) / (1 + c3 * p), m2);
}
function bt709Oetf(l) {
  l = Math.max(0, Math.min(1, l));
  return l < 0.018 ? 4.5 * l : 1.099 * Math.pow(l, 0.45) - 0.099;
}
/** Weiche Begrenzung oberhalb von knee (für PQ-Spitzlichter). */
function softClip(x, knee, max) {
  if (x <= knee) return x;
  const r = max - knee;
  return knee + r * (1 - Math.exp(-(x - knee) / r));
}
/** Filmische Kurve für SDR (ACES-Näherung nach Narkowicz). */
function filmic(x) {
  x = Math.max(0, x);
  return Math.min(1, (x * (2.51 * x + 0.03)) / (x * (2.43 * x + 0.59) + 0.14));
}

/**
 * Szenen-lineares Rec.2020-Licht → Zielkodierung.
 * Belichtung: 18 % Grau landet bei HLG 0,38 / PQ 26 nit / SDR ≈ 0,41.
 */
function encodeTarget(rgb2020, target) {
  if (target === 'hlg') return rgb2020.map((v) => hlgOetf(v * 0.2674));
  if (target === 'pq') return rgb2020.map((v) => pqOetf(softClip(v * (26 / 0.18), 600, 1000)));
  const rgb709 = mul(BT2020_TO_709, rgb2020);
  return rgb709.map((v) => bt709Oetf(filmic(v * 0.8)));
}

/** .cube-Text: D-Log M (Kamera) → Ziel. */
function dlogmCube(model, target, size = 33) {
  const c = DLOGM[curveFor(model)];
  const m = NATIVE_TO_2020[curveFor(model)];
  const lines = [`TITLE "D-Log M (${curveFor(model)}) to ${target}"`, `LUT_3D_SIZE ${size}`];
  for (let b = 0; b < size; b++) {
    for (let g = 0; g < size; g++) {
      for (let r = 0; r < size; r++) {
        // .cube: Rot läuft am schnellsten
        const lin = [r, g, b].map((v) => dlogmToLinear(v / (size - 1), c));
        const out = encodeTarget(mul(m, lin), target);
        lines.push(out.map((v) => Math.max(0, Math.min(1, v)).toFixed(6)).join(' '));
      }
    }
  }
  return lines.join('\n') + '\n';
}

/** LUT-Datei erzeugen bzw. aus dem Cache holen. */
function ensureCube(cacheDir, model, target) {
  fs.mkdirSync(cacheDir, { recursive: true });
  const file = path.join(cacheDir, `dlogm-${curveFor(model)}-${target}-v1.cube`);
  if (!fs.existsSync(file)) fs.writeFileSync(file, dlogmCube(model, target));
  return file;
}

/** Pfad für lut3d escapen (Windows-Laufwerksbuchstabe, Backslashes). */
function filterPath(p) {
  return p.replace(/\\/g, '/').replace(/:/g, '\\:').replace(/'/g, "\\'");
}

const TAGS = {
  sdr: 'color_primaries=bt709:color_trc=bt709:colorspace=bt709',
  hlg: 'color_primaries=bt2020:color_trc=arib-std-b67:colorspace=bt2020nc',
  pq: 'color_primaries=bt2020:color_trc=smpte2084:colorspace=bt2020nc'
};
const ZOUT = {
  sdr: 'p=bt709:t=bt709:m=bt709:r=tv',
  hlg: 'p=bt2020:t=arib-std-b67:m=bt2020nc:r=tv',
  pq: 'p=bt2020:t=smpte2084:m=bt2020nc:r=tv'
};
const PIX = { sdr: 'yuv420p', hlg: 'yuv420p10le', pq: 'yuv420p10le' };

/**
 * Filter (Liste), die ein Bild mit Farbprofil `src` in das Ziel `target`
 * umrechnen.
 *   src: 'sdr' | 'hlg' | 'pq' | 'dlogm' | 'lut'
 *   opts: { model, cacheDir, lutFile }
 */
function chain(src, target, opts = {}) {
  const f = [];
  if (src === 'dlogm') {
    const cube = ensureCube(opts.cacheDir, opts.model, target);
    f.push(`setparams=range=tv:${TAGS.sdr}`, 'format=gbrpf32le', `lut3d=file='${filterPath(cube)}':interp=tetrahedral`,
      `setparams=range=pc:${TAGS[target].replace(/colorspace=\w+/, 'colorspace=gbr')}`, `zscale=${ZOUT[target]}`, `format=${PIX[target]}`);
    return f;
  }
  if (src === 'lut') {
    // Fremde LUT (z. B. Hersteller-LUT Log → Rec.709): danach wie SDR behandeln
    f.push('format=gbrpf32le', `lut3d=file='${filterPath(opts.lutFile)}':interp=tetrahedral`,
      `setparams=range=pc:color_primaries=bt709:color_trc=bt709:colorspace=gbr`, 'zscale=m=bt709:r=tv', 'format=yuv420p10le');
    src = 'sdr';
  }
  if (src === target) {
    f.push(`setparams=${TAGS[target]}`, `format=${PIX[target]}`);
    return f;
  }
  // Quelle eindeutig kennzeichnen, dann über lineares Licht ins Ziel
  const nplIn = src === 'sdr' ? 203 : 1000;
  f.push(`setparams=range=tv:${TAGS[src]}`);
  if (target === 'sdr') {
    f.push('zscale=t=linear:npl=100', 'format=gbrpf32le', 'zscale=p=bt709', 'tonemap=hable:desat=0',
      `zscale=${ZOUT.sdr}`, 'format=yuv420p');
  } else {
    f.push(`zscale=t=linear:npl=${nplIn}`, 'format=gbrpf32le', `zscale=${ZOUT[target]}:npl=${nplIn}`, `format=${PIX[target]}`);
  }
  return f;
}

module.exports = { chain, dlogmToLinear, dlogmCube, ensureCube, encodeTarget, DLOGM, curveFor, TAGS, PIX };
