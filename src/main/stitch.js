'use strict';
/*
 * Präzisions-Stitching für 360°-Kameras mit zwei Fischaugen-Objektiven.
 *
 *  1. Kalibrierung aus der Datei lesen
 *     - DJI (.osv): Protobuf im "CAM meta"-Datenstrom: fx, fy, cx, cy und
 *       vier Verzeichnungswerte (Kannala-Brandt) je Objektiv.
 *     - Insta360 (.insv): "offset"-Text am Dateiende: Mittelpunkt und
 *       Bildkreis-Radius je Objektiv.
 *  2. Automatischer Abgleich: Die Lage des zweiten Objektivs (und bei
 *     Insta360 die Brennweiten) werden so eingestellt, dass die beiden Bilder
 *     im Überlappungsbereich bestmöglich übereinstimmen; dazu Helligkeit.
 *  3. Umrechnungstabellen (x/y je Objektiv + Überblend-Gewicht) für FFmpegs
 *     remap-Filter, in doppelter Auflösung gegen Treppenstufen.
 *
 * Koordinaten wie im FFmpeg-Filter v360: x rechts, y unten, z vorne.
 */
const fs = require('fs');
const path = require('path');
const crypto = require('crypto');
const Rig = require('../shared/rig');

const D2R = Math.PI / 180;

// ---------------------------------------------------------------- Vektoren

function mat(R, v) {
  return [R[0][0] * v[0] + R[0][1] * v[1] + R[0][2] * v[2], R[1][0] * v[0] + R[1][1] * v[1] + R[1][2] * v[2], R[2][0] * v[0] + R[2][1] * v[1] + R[2][2] * v[2]];
}
function transpose(R) {
  return [[R[0][0], R[1][0], R[2][0]], [R[0][1], R[1][1], R[2][1]], [R[0][2], R[1][2], R[2][2]]];
}

// ---------------------------------------------------------------- Linsenmodell

/**
 * Richtung im Objektiv-Koordinatensystem → Bildpunkt (Kannala-Brandt).
 * intr: { fx, fy, cx, cy, k: [k1..k4], maxTheta }
 */
function kbPoly(th, k) {
  const t2 = th * th;
  return th * (1 + t2 * (k[0] + t2 * (k[1] + t2 * (k[2] + t2 * k[3]))));
}
function kbSlope(th, k) {
  const t2 = th * th;
  return 1 + t2 * (3 * k[0] + t2 * (5 * k[1] + t2 * (7 * k[2] + t2 * 9 * k[3])));
}
/**
 * Verzeichnungskurve mit gleichmäßiger Fortsetzung: Herstellerkurven
 * (z. B. DJI, vier Terme) kippen jenseits von ~88° um. Ab `knee` wird die
 * Kurve deshalb mit ihrer Steigung an dieser Stelle linear fortgesetzt.
 */
function distort(th, intr) {
  const k = intr.k;
  if (!k[0] && !k[1] && !k[2] && !k[3]) return th;
  const knee = intr.knee || 80 * D2R;
  if (th <= knee) return kbPoly(th, k);
  return kbPoly(knee, k) + Math.max(0.2, kbSlope(knee, k)) * (th - knee);
}

function project(dl, intr, out) {
  const r = Math.hypot(dl[0], dl[1]);
  const th = Math.atan2(r, dl[2]);
  if (th > intr.maxTheta) return false;
  const td = distort(th, intr);
  const s = r > 1e-12 ? td / r : 0;
  out[0] = intr.fx * dl[0] * s + intr.cx;
  out[1] = intr.fy * dl[1] * s + intr.cy;
  out[2] = th;
  return true;
}

/** Abstand zum Rand des nutzbaren Bildkreises in Pixeln (> 0 = innen). */
function rimDistance(intr, out) {
  if (!intr.rimR) return 1e9;
  return intr.rimR - Math.hypot(out[0] - intr.rimCx, out[1] - intr.rimCy);
}

/** Kalibrierung an Drehen/Spiegeln des Objektivbilds anpassen (wie die FFmpeg-Filter davor). */
function orientIntr(intr, lens, size) {
  let { fx, fy, cx, cy } = intr;
  const W = size;
  if (lens.flip) cx = W - 1 - cx;
  if (lens.rot === 90) [fx, fy, cx, cy] = [fy, fx, W - 1 - cy, cx];
  else if (lens.rot === 180) [cx, cy] = [W - 1 - cx, W - 1 - cy];
  else if (lens.rot === 270) [fx, fy, cx, cy] = [fy, fx, cy, W - 1 - cx];
  return { ...intr, fx, fy, cx, cy };
}

function scaleIntr(intr, f) {
  const o = { ...intr, fx: intr.fx * f, fy: intr.fy * f, cx: (intr.cx + 0.5) * f - 0.5, cy: (intr.cy + 0.5) * f - 0.5 };
  if (intr.rimR) Object.assign(o, { rimCx: (intr.rimCx + 0.5) * f - 0.5, rimCy: (intr.rimCy + 0.5) * f - 0.5, rimR: intr.rimR * f });
  return o;
}

/** Ideales Fischauge (wie bisher über v360) als Startwert, wenn nichts in der Datei steht. */
function idealIntr(size, fovDeg) {
  const f = size / (fovDeg * D2R);
  return { fx: f, fy: f, cx: (size - 1) / 2, cy: (size - 1) / 2, k: [0, 0, 0, 0], maxTheta: (fovDeg / 2) * D2R };
}

// ---------------------------------------------------------------- Protobuf (DJI)

function readVarint(b, i) {
  let v = 0;
  let mul = 1;
  for (;;) {
    if (i >= b.length) return null;
    const c = b[i++];
    v += (c & 0x7f) * mul;
    if (!(c & 0x80)) break;
    mul *= 128;
  }
  return [v, i];
}
/** Einfacher Protobuf-Leser: liefert [{ f, t, v }] (t: 'v' varint, 'f' float, 'd' double, 'b' bytes). */
function pbDecode(b) {
  const out = [];
  let i = 0;
  while (i < b.length) {
    const kv = readVarint(b, i);
    if (!kv) return null;
    const [key, j] = kv;
    i = j;
    const f = Math.floor(key / 8);
    const wt = key % 8;
    if (f === 0) return null;
    if (wt === 0) { const r = readVarint(b, i); if (!r) return null; out.push({ f, t: 'v', v: r[0] }); i = r[1]; }
    else if (wt === 1) { if (i + 8 > b.length) return null; out.push({ f, t: 'd', v: b.readDoubleLE(i) }); i += 8; }
    else if (wt === 5) { if (i + 4 > b.length) return null; out.push({ f, t: 'f', v: b.readFloatLE(i) }); i += 4; }
    else if (wt === 2) { const r = readVarint(b, i); if (!r) return null; i = r[1]; if (i + r[0] > b.length) return null; out.push({ f, t: 'b', v: b.slice(i, i + r[0]) }); i += r[0]; }
    else return null;
  }
  return out;
}
const pbField = (msg, f) => (msg ? msg.find((x) => x.f === f) : null);
const pbAll = (msg, f) => (msg ? msg.filter((x) => x.f === f) : []);

/**
 * DJI-Kalibrierung aus dem ersten Metadaten-Paket ("CAM meta", djmd).
 * Pfad (an Avata-360-Datei ermittelt): Wurzel.2 (StreamMeta) .5 (Dewarp)
 * → Einträge mit fx(1) fy(2) cx(3) cy(4) k1..k4(5..8) Breite(10) Höhe(11).
 */
function parseDjiCalibration(buf) {
  const root = pbDecode(buf);
  const stream = pbField(root, 2);
  if (!stream) return null;
  const sm = pbDecode(stream.v);
  const dewarp = pbField(sm, 5);
  if (!dewarp) return null;
  const slots = pbDecode(dewarp.v) || [];
  const lenses = [];
  for (const s of slots) {
    if (s.t !== 'b') continue;
    const d = pbDecode(s.v);
    const num = (f) => { const x = pbField(d, f); return x && (x.t === 'f' || x.t === 'd') ? x.v : null; };
    const fx = num(1);
    if (!fx) continue;
    lenses.push({
      slot: s.f,
      fx, fy: num(2), cx: num(3), cy: num(4),
      k: [num(5) || 0, num(6) || 0, num(7) || 0, num(8) || 0],
      width: num(10) || 0, height: num(11) || 0
    });
  }
  return lenses.length >= 2 ? lenses.slice(0, 2) : null;
}

/** Insta360: "offset"-Text (2_r_cx_cy_yaw_pitch_roll_r_cx_cy_yaw_pitch_roll_W_H_…) am Dateiende. */
function parseInstaOffset(text) {
  const n = '(-?\\d+(?:\\.\\d+)?)';
  const re = new RegExp(`(?:^|[^\\d.])2_${Array(12).fill(n).join('_')}_(\\d+)_(\\d+)`);
  const m = text.match(re);
  if (!m) return null;
  const v = m.slice(1).map(Number);
  const W = v[12];
  const H = v[13];
  const lens = (o) => ({ r: v[o], cx: v[o + 1], cy: v[o + 2], yaw: v[o + 3], pitch: v[o + 4], roll: v[o + 5] });
  return { lenses: [lens(0), lens(6)], width: W, height: H, raw: m[0] };
}

// ---------------------------------------------------------------- Kalibrierung je Datei

/**
 * Startwerte der beiden Objektive für eine Datei (Bildgröße `size` je Objektiv).
 * Liefert { source: 'dji'|'insta'|'ideal', intr: [A, B], note }
 * – noch vor Drehen/Tauschen laut Profil, also je Spur 0 und 1.
 */
async function fileCalibration(file, info, run) {
  const size = info.lensSize;
  const fallback = (note) => ({ source: 'ideal', note, intr: [0, 1].map(() => idealIntr(size, 200)) });
  try {
    if (/\.osv$/i.test(file)) {
      const tmp = path.join(require('os').tmpdir(), 'va-djmd-' + crypto.randomBytes(4).toString('hex') + '.bin');
      await run('ffmpeg', ['-hide_banner', '-loglevel', 'error', '-y', '-i', file, '-map', '0:d:0', '-c', 'copy', '-frames:d', '1', '-f', 'data', tmp]);
      const buf = fs.readFileSync(tmp);
      fs.unlinkSync(tmp);
      // Mit -frames:d 1 enthält die Datei genau das erste Paket (Kalibrierung steht dort).
      const cal = parseDjiCalibration(buf);
      if (!cal) return fallback('DJI: keine Kalibrierdaten gefunden');
      const intr = cal.map((c) => {
        const s = c.width ? size / c.width : 1;
        return { fx: c.fx * s, fy: c.fy * s, cx: (c.cx + 0.5) * s - 0.5, cy: (c.cy + 0.5) * s - 0.5, k: c.k, maxTheta: 100 * D2R };
      });
      return { source: 'dji', intr, note: 'Herstellerkalibrierung (DJI)' };
    }
    if (/\.insv$/i.test(file)) {
      const st = fs.statSync(file);
      const len = Math.min(st.size, 4 * 1024 * 1024);
      const fd = fs.openSync(file, 'r');
      const buf = Buffer.alloc(len);
      fs.readSync(fd, buf, 0, len, st.size - len);
      fs.closeSync(fd);
      const off = parseInstaOffset(buf.toString('latin1'));
      if (!off) return fallback('Insta360: keine Kalibrierdaten gefunden');
      // Sensorbild je Objektiv: (W/2) × H; das Video ist ein mittiger, quadratischer Ausschnitt (H × H).
      const Ws = off.width / 2;
      const scale = size / off.height;
      const intr = off.lenses.map((l, i) => {
        const cx = (l.cx - i * Ws - (Ws - off.height) / 2 + 0.5) * scale - 0.5;
        const cy = (l.cy + 0.5) * scale - 0.5;
        const f = (l.r * scale) / (Math.PI / 2); // Radius = 90° vom Mittelpunkt
        return { fx: f, fy: f, cx, cy, k: [0, 0, 0, 0], maxTheta: 100 * D2R };
      });
      return { source: 'insta', intr, note: 'Herstellerkalibrierung (Insta360)' };
    }
  } catch (e) {
    return fallback('Kalibrierung nicht lesbar: ' + e.message.split('\n')[0]);
  }
  return fallback('keine Kalibrierdaten');
}

// ---------------------------------------------------------------- Modell aus Profil

/**
 * Vollständiges Stitch-Modell aus Profil, Datei-Kalibrierung und Abgleich.
 *   lens[i] = { R (Welt → Objektiv), intr } für das i-te Objektiv nach Tauschen
 *   (0 = oben/vorne, 1 = unten/hinten); trackOf[i] = Spur-Index.
 */
function buildModel(rig, cal, size, adj) {
  rig = Rig.normalize(rig);
  adj = adj || {};
  const trackOf = rig.swap ? [1, 0] : [0, 1];
  const useCal = cal && cal.intr && cal.source !== 'ideal';
  const lens = [0, 1].map((i) => {
    const R = Rig.lensMatrix(rig, i, i === 1 ? adj.rot : null);
    let intr = useCal ? cal.intr[trackOf[i]] : idealIntr(size, rig.fov);
    intr = orientIntr(intr, rig.lenses[i], size);
    const f = adj.fscale ? adj.fscale[i] : 1;
    intr = { ...intr, fx: intr.fx * f, fy: intr.fy * f, maxTheta: (useCal ? 100 : rig.fov / 2 + 2) * D2R,
      rimCx: (size - 1) / 2, rimCy: (size - 1) / 2, rimR: (size / 2) * (rig.rim || 0.97) };
    return { R, intr };
  });
  return { lens, trackOf, blend: rig.blend * D2R, gain: adj.gain || [1, 1] };
}

// ---------------------------------------------------------------- Tabellen

function writePgm(file, w, h, data, bits) {
  const header = Buffer.from(`P5\n${w} ${h}\n${bits === 16 ? 65535 : 255}\n`, 'ascii');
  let body;
  if (bits === 16) {
    body = Buffer.alloc(w * h * 2);
    for (let i = 0; i < w * h; i++) body.writeUInt16BE(data[i], i * 2);
  } else {
    body = Buffer.from(data.buffer, data.byteOffset, data.length);
  }
  fs.writeFileSync(file, Buffer.concat([header, body]));
}

/** Ein Modell auf eine andere Objektiv-Bildgröße umrechnen (z. B. .LRF-Vorschau). */
function scaleModel(model, f) {
  if (f === 1) return model;
  return { ...model, lens: model.lens.map((l) => ({ ...l, intr: scaleIntr(l.intr, f) })) };
}

/** Sichtfeld des idealen Zwischen-Fischauges: der ganze nutzbare Bildkreis. */
function idealFov(lens) {
  return Math.min(230, (2 * lens.intr.maxTheta) / D2R + 2);
}

/**
 * Stufe 1 (statisch je Datei): Tabellen, die das echte, verzeichnete
 * Objektivbild in ein ideales Fischauge (gleiche Ausrichtung, gleiche
 * Auflösung) umrechnen. Stufe 2 macht dann v360 mit guter Interpolation.
 *   size: Objektiv-Bildgröße der Quelle (Spur bzw. .LRF-Hälfte)
 */
function makeUndistortMaps(model, which, size, cacheDir) {
  fs.mkdirSync(cacheDir, { recursive: true });
  const lens = model.lens[which];
  const N = size;
  const F = idealFov(lens) * D2R;
  const key = crypto.createHash('sha1').update(JSON.stringify([lens.intr, size, which, 'u1'])).digest('hex').slice(0, 16);
  const files = { x: path.join(cacheDir, `ent-${key}-x.pgm`), y: path.join(cacheDir, `ent-${key}-y.pgm`) };
  if (fs.existsSync(files.x) && fs.existsSync(files.y)) return { ...files, fov: F / D2R };
  const xs = new Uint16Array(N * N);
  const ys = new Uint16Array(N * N);
  const out = [0, 0, 0];
  const c = N / 2;
  const max = size - 1;
  for (let j = 0; j < N; j++) {
    for (let i = 0; i < N; i++) {
      // v360-Fischauge: Radius ∝ Winkel, (N/2) ≙ F/2
      const dx = (i + 0.5 - c) / c;
      const dy = (j + 0.5 - c) / c;
      const r = Math.hypot(dx, dy);
      const th = (r * F) / 2;
      if (th > lens.intr.maxTheta || r > 1) continue;
      const s = r > 1e-9 ? Math.sin(th) / r : 0;
      if (!project([dx * s, dy * s, Math.cos(th)], lens.intr, out)) continue;
      const k = j * N + i;
      xs[k] = Math.max(0, Math.min(max, Math.round(out[0])));
      ys[k] = Math.max(0, Math.min(max, Math.round(out[1])));
    }
  }
  writePgm(files.x, N, N, xs, 16);
  writePgm(files.y, N, N, ys, 16);
  return { ...files, fov: F / D2R };
}

/**
 * Überblend-Gewicht für Objektiv 1, im Raum seines idealen Fischauges
 * (statisch je Datei; v360 dreht es dann genauso wie das Bild).
 * Naht um 90°, weiches Ausblenden zum Bildkreisrand beider Objektive.
 */
function makeWeightMap(model, cacheDir, N = 1024) {
  fs.mkdirSync(cacheDir, { recursive: true });
  const [A, B] = model.lens;
  const key = crypto.createHash('sha1').update(JSON.stringify([A, B, model.blend, N, 'w2'])).digest('hex').slice(0, 16);
  const file = path.join(cacheDir, `gewicht-${key}.pgm`);
  if (fs.existsSync(file)) return file;
  const F = idealFov(A) * D2R;
  const w = new Uint8Array(N * N);
  const RAt = transpose(A.R);
  const pa = [0, 0, 0];
  const pb = [0, 0, 0];
  const half = Math.PI / 2;
  const bl = Math.max(model.blend, 0.002);
  const featherA = Math.max(4, (A.intr.rimR || 1000) * 0.04);
  const featherB = Math.max(4, (B.intr.rimR || 1000) * 0.04);
  const c = N / 2;
  for (let j = 0; j < N; j++) {
    for (let i = 0; i < N; i++) {
      const dx = (i + 0.5 - c) / c;
      const dy = (j + 0.5 - c) / c;
      const r = Math.hypot(dx, dy);
      const th = (r * F) / 2;
      if (r > 1) continue;
      const s = r > 1e-9 ? Math.sin(th) / r : 0;
      const dl = [dx * s, dy * s, Math.cos(th)];
      const okA = project(dl, A.intr, pa) && rimDistance(A.intr, pa) > 0;
      if (!okA) continue;
      const d = mat(RAt, dl);
      const okB = project(mat(B.R, d), B.intr, pb) && rimDistance(B.intr, pb) > 0;
      const sa = Math.min(1, rimDistance(A.intr, pa) / featherA);
      const sb = okB ? Math.min(1, rimDistance(B.intr, pb) / featherB) : 0;
      const sAng = Math.max(0, Math.min(1, (half + bl - th) / (2 * bl)));
      const wa = sa * sAng;
      const wb = sb * (1 - sAng);
      w[j * N + i] = Math.round(255 * (wa + wb > 1e-6 ? wa / (wa + wb) : 1));
    }
  }
  writePgm(file, N, N, w, 8);
  return file;
}

/** Drehwinkel für v360 (Stufe 2) je Objektiv – equirektangular oder direkt flach. */
function v360Params(model, which, view) {
  let M = model.lens[which].R;
  if (view) M = Rig.matMul(M, Rig.rotMatrix(view.yaw || 0, view.pitch || 0, view.roll || 0));
  return toAngles(M);
}

function toAngles(R) {
  const sp = Math.max(-1, Math.min(1, -R[1][2]));
  const pitch = Math.asin(sp) / D2R;
  if (Math.abs(sp) > 0.999999) return { yaw: Math.atan2(R[0][1] * sp, R[0][0]) / D2R, pitch, roll: 0 };
  return { yaw: Math.atan2(R[0][2], R[2][2]) / D2R, pitch, roll: Math.atan2(R[1][0], R[1][1]) / D2R };
}

// ---------------------------------------------------------------- Automatischer Abgleich

function sampleGray(img, S, x, y) {
  if (x < 0 || y < 0 || x > S - 2 || y > S - 2) return -1;
  const x0 = Math.floor(x);
  const y0 = Math.floor(y);
  const fx = x - x0;
  const fy = y - y0;
  const i = y0 * S + x0;
  return (img[i] * (1 - fx) + img[i + 1] * fx) * (1 - fy) + (img[i + S] * (1 - fx) + img[i + S + 1] * fx) * fy;
}

function nelderMead(f, x0, steps, iters = 160) {
  const n = x0.length;
  let pts = [x0.slice()];
  for (let i = 0; i < n; i++) { const p = x0.slice(); p[i] += steps[i]; pts.push(p); }
  let vals = pts.map(f);
  for (let it = 0; it < iters; it++) {
    const ord = vals.map((v, i) => i).sort((a, b) => vals[a] - vals[b]);
    pts = ord.map((i) => pts[i]);
    vals = ord.map((i) => vals[i]);
    const c = Array(n).fill(0);
    for (let i = 0; i < n; i++) for (let j = 0; j < n; j++) c[j] += pts[i][j] / n;
    const worst = pts[n];
    const xr = c.map((v, j) => v + (v - worst[j]));
    const fr = f(xr);
    if (fr < vals[0]) {
      const xe = c.map((v, j) => v + 2 * (v - worst[j]));
      const fe = f(xe);
      if (fe < fr) { pts[n] = xe; vals[n] = fe; } else { pts[n] = xr; vals[n] = fr; }
    } else if (fr < vals[n - 1]) {
      pts[n] = xr; vals[n] = fr;
    } else {
      const xc = c.map((v, j) => v + 0.5 * (worst[j] - v));
      const fc = f(xc);
      if (fc < vals[n]) { pts[n] = xc; vals[n] = fc; } else {
        for (let i = 1; i <= n; i++) { pts[i] = pts[i].map((v, j) => pts[0][j] + 0.5 * (v - pts[0][j])); vals[i] = f(pts[i]); }
      }
    }
  }
  const best = vals.indexOf(Math.min(...vals));
  return { x: pts[best], v: vals[best] };
}

/** Hochpass (Bild minus Mittelwert 9×9) – macht den Vergleich unabhängig von Helligkeit und Flächen. */
function highpass(img, S) {
  const r = 4;
  const tmp = new Float32Array(S * S);
  const out = new Float32Array(S * S);
  for (let y = 0; y < S; y++) {
    let acc = 0;
    for (let x = -r; x <= r; x++) acc += img[y * S + Math.min(S - 1, Math.max(0, x))];
    for (let x = 0; x < S; x++) {
      tmp[y * S + x] = acc / (2 * r + 1);
      acc += img[y * S + Math.min(S - 1, x + r + 1)] - img[y * S + Math.max(0, x - r)];
    }
  }
  for (let x = 0; x < S; x++) {
    let acc = 0;
    for (let y = -r; y <= r; y++) acc += tmp[Math.min(S - 1, Math.max(0, y)) * S + x];
    for (let y = 0; y < S; y++) {
      out[y * S + x] = img[y * S + x] - acc / (2 * r + 1);
      acc += tmp[Math.min(S - 1, y + r + 1) * S + x] - tmp[Math.max(0, y - r) * S + x];
    }
  }
  return out;
}

function sampleF(img, S, x, y) {
  if (x < 1 || y < 1 || x > S - 2 || y > S - 2) return NaN;
  const x0 = Math.floor(x);
  const y0 = Math.floor(y);
  const fx = x - x0;
  const fy = y - y0;
  const i = y0 * S + x0;
  return (img[i] * (1 - fx) + img[i + 1] * fx) * (1 - fy) + (img[i + S] * (1 - fx) + img[i + S + 1] * fx) * fy;
}

/**
 * Übereinstimmung im Überlappungsbereich messen (1 = perfekt).
 * Robust: Die Naht wird in 72 Abschnitte (je 5°) geteilt; verdeckte oder
 * strukturlose Abschnitte (Drohnenrumpf, Gehäuse, Himmel) fallen heraus,
 * gewertet werden die besten 60 %.
 *   frames: [{ a, b }] Graustufenbilder S × S je Objektiv (nach Drehen/Tauschen)
 */
function makeScorer(rig, cal, size, frames, S, band = 10) {
  const scale = S / size;
  const prep = frames.map((f) => ({ a: f.a, b: f.b, ha: highpass(f.a, S), hb: highpass(f.b, S) }));
  const base = buildModel(rig, cal, size, {});
  const RAt = transpose(base.lens[0].R);
  const SECT = 72;
  const PER = 20;
  const dirs = [];
  for (let t = -band; t <= band; t += 1) {
    const th = (90 + t) * D2R;
    for (let p = 0; p < SECT * PER; p++) {
      const ph = (p / (SECT * PER)) * 2 * Math.PI;
      dirs.push({ s: Math.floor(p / PER), d: mat(RAt, [Math.sin(th) * Math.cos(ph), Math.sin(th) * Math.sin(ph), Math.cos(th)]) });
    }
  }
  const pa = [0, 0, 0];
  const pb = [0, 0, 0];
  return (adj) => {
    const m = buildModel(rig, cal, size, adj);
    const ia = { ...scaleIntr(m.lens[0].intr, scale), maxTheta: 115 * D2R };
    const ib = { ...scaleIntr(m.lens[1].intr, scale), maxTheta: 115 * D2R };
    const acc = Array.from({ length: SECT }, () => [0, 0, 0, 0, 0, 0]);
    let ma = 0; let mb = 0; let nm = 0;
    for (const fr of prep) {
      for (const { s: sec, d } of dirs) {
        if (!project(mat(m.lens[0].R, d), ia, pa) || !project(mat(m.lens[1].R, d), ib, pb)) continue;
        if (rimDistance(ia, pa) < 2 || rimDistance(ib, pb) < 2) continue;
        const ga = sampleF(fr.ha, S, pa[0], pa[1]);
        const gb = sampleF(fr.hb, S, pb[0], pb[1]);
        if (Number.isNaN(ga) || Number.isNaN(gb)) continue;
        const va = sampleF(fr.a, S, pa[0], pa[1]);
        const vb = sampleF(fr.b, S, pb[0], pb[1]);
        if (va < 6 || vb < 6 || va > 250 || vb > 250) continue;
        const q = acc[sec];
        q[0] += ga; q[1] += gb; q[2] += ga * ga; q[3] += gb * gb; q[4] += ga * gb; q[5]++;
        ma += va; mb += vb; nm++;
      }
    }
    const nccs = [];
    for (const q of acc) {
      if (q[5] < 60) continue;
      const n = q[5];
      const xa = q[0] / n; const xb = q[1] / n;
      const varA = q[2] / n - xa * xa; const varB = q[3] / n - xb * xb;
      if (varA < 4 || varB < 4) continue; // strukturlos (Himmel, glatte Flächen)
      nccs.push(((q[4] / n) - xa * xb) / Math.sqrt(varA * varB));
    }
    if (nccs.length < 8) return { score: -1, n: nccs.length, gain: 1 };
    nccs.sort((x, y) => y - x);
    const k = Math.max(4, Math.round(nccs.length * 0.6));
    const score = nccs.slice(0, k).reduce((t, v) => t + v, 0) / k;
    return { score, n: nccs.length, gain: ma / Math.max(1, mb) };
  };
}

/**
 * Automatischer Abgleich: Lage des zweiten Objektivs (± wenige Grad) und
 * Brennweiten (± 8 %) so wählen, dass die Kanten im Überlappungsbereich
 * bestmöglich übereinstimmen; dazu der Helligkeitsausgleich.
 */
function downsample(img, S) {
  const h = S / 2;
  const out = new Uint8Array(h * h);
  for (let y = 0; y < h; y++) {
    for (let x = 0; x < h; x++) {
      const i = 2 * y * S + 2 * x;
      out[y * h + x] = (img[i] + img[i + 1] + img[i + S] + img[i + S + 1] + 2) >> 2;
    }
  }
  return out;
}

function autoAdjust(rig, cal, size, frames, S, opts = {}) {
  const fitFocal = opts.fitFocal !== false;
  const lim = [6, 6, 6, 0.1, 0.1];
  const toAdj = (x) => ({ rot: [x[0], x[1], x[2]], fscale: fitFocal ? [1 + x[3], 1 + x[4]] : [1, 1] });
  // Bildpyramide: grob (stark verkleinert, breites Fangbecken) → fein
  const levels = [];
  let cur = frames;
  let sz = S;
  while (sz >= 256) {
    levels.unshift({ S: sz, frames: cur });
    cur = cur.map((f) => ({ a: downsample(f.a, sz), b: downsample(f.b, sz) }));
    sz /= 2;
  }
  const zero = fitFocal ? [0, 0, 0, 0, 0] : [0, 0, 0];
  const step0 = fitFocal ? [1.5, 1.5, 1.5, 0.03, 0.03] : [1.5, 1.5, 1.5];
  const fine = makeScorer(rig, cal, size, frames, S);
  const before = fine(toAdj(zero));
  const scorers = levels.map((lv) => makeScorer(rig, cal, size, lv.frames, lv.S));
  // Grobes Raster auf der kleinsten Stufe (Verdrehung um die Objektivachse, Brennweite) …
  const grid = [];
  for (let r = -6; r <= 6; r += 1) {
    for (const fsc of fitFocal ? [-0.06, -0.03, 0, 0.03, 0.06, 0.09] : [0]) {
      const cand = fitFocal ? [0, 0, r, fsc, fsc] : [0, 0, r];
      grid.push({ v: scorers[0](toAdj(cand)).score, x: cand });
    }
  }
  grid.sort((p1, p2) => p2.v - p1.v);
  // … dann von 0 und den drei besten Rasterpunkten aus fein suchen.
  let bestRun = null;
  for (const start of [zero].concat(grid.slice(0, 3).map((g) => g.x))) {
    let x = start.slice();
    let st = step0.slice();
    for (const sc of scorers) {
      const cost = (v) => {
        let pen = 0;
        v.forEach((q, i) => { const o = Math.abs(q) - lim[i]; if (o > 0) pen += o * 10; });
        return 1 - sc(toAdj(v)).score + pen;
      };
      x = nelderMead(cost, x, st, 90).x;
      st = st.map((q) => q / 2.5);
    }
    const v = fine(toAdj(x)).score;
    if (!bestRun || v > bestRun.v) bestRun = { v, x };
  }
  const after = fine(toAdj(bestRun.x));
  const better = after.score > before.score;
  const adj = toAdj(better ? bestRun.x : zero);
  const fin = better ? after : before;
  adj.gain = [1, Math.max(0.6, Math.min(1.6, fin.gain))];
  return { adj, before: before.score, after: fin.score, samples: fin.n };
}


// ---------------------------------------------------------------- Ablauf je Datei

/** Graustufenbild drehen/spiegeln wie die FFmpeg-Filter (orientFilter). */
function orientGray(img, S, l) {
  if (!l.rot && !l.flip) return img;
  const o = new Uint8Array(S * S);
  for (let y = 0; y < S; y++) {
    for (let x = 0; x < S; x++) {
      let sx = x;
      let sy = y;
      if (l.rot === 90) { sx = y; sy = S - 1 - x; } else if (l.rot === 180) { sx = S - 1 - x; sy = S - 1 - y; } else if (l.rot === 270) { sx = S - 1 - y; sy = x; }
      if (l.flip) sx = S - 1 - sx;
      o[y * S + x] = img[sy * S + sx];
    }
  }
  return o;
}

function grab(bin, args) {
  return new Promise((resolve, reject) => {
    require('child_process').execFile(bin, args, { encoding: 'buffer', maxBuffer: 64 * 1024 * 1024, windowsHide: true }, (err, out, errOut) => {
      if (err) reject(new Error('Einzelbild konnte nicht gelesen werden: ' + String(errOut || err.message).split('\n').slice(-3).join(' ')));
      else resolve(out);
    });
  });
}

/** Rohe Graustufenbilder S × S je Spur zu einigen Zeitpunkten. */
async function grabFrames(m, bin, S) {
  const d = m.info.duration;
  const times = d < 1.5 ? [Math.min(0.04, d / 2)] : [d * 0.3, d * 0.65];
  const out = [];
  for (const t of times) {
    const fr = {};
    for (const tr of [0, 1]) {
      const input = m.info.layout === 'pair' && tr === 1 ? m.info.partner : m.path;
      const map = m.info.layout === 'tracks' ? `0:v:${tr}` : '0:v:0';
      let vf = `scale=${S}:${S}:flags=area,format=gray`;
      if (m.info.layout === 'sbs') vf = `crop=iw/2:ih:${tr ? 'iw/2' : '0'}:0,` + vf;
      fr[tr] = new Uint8Array(await grab(bin, ['-hide_banner', '-loglevel', 'error', '-ss', t.toFixed(3), '-i', input, '-map', map, '-frames:v', '1', '-vf', vf, '-f', 'rawvideo', '-']));
    }
    out.push(fr);
  }
  return out;
}

function framesFor(raw, rig, S) {
  const trackOf = rig.swap ? [1, 0] : [0, 1];
  return raw.map((fr) => ({ a: orientGray(fr[trackOf[0]], S, rig.lenses[0]), b: orientGray(fr[trackOf[1]], S, rig.lenses[1]) }));
}

/**
 * Bei unbekannter Kamera: alle Kombinationen aus Spurtausch und Objektivdrehung
 * grob durchprobieren und die beste Naht nehmen (Ausrichtung wie vorher).
 */
function findOrientation(rig, cal, size, raw, S) {
  const small = raw.map((fr) => ({ 0: downsample(downsample(fr[0], S), S / 2), 1: downsample(downsample(fr[1], S), S / 2) }));
  const s4 = S / 4;
  const cands = [];
  for (const swap of [false, true]) {
    for (const r0 of [0, 90, 180, 270]) {
      for (const r1 of [0, 90, 180, 270]) {
        const rg = Rig.normalize({ ...rig, swap, lenses: [{ rot: r0 }, { rot: r1 }] });
        const sc = makeScorer(rg, cal, size, framesFor(small, rg, s4), s4);
        // grobe Suche über die Verdrehung, die die feine Suche sonst nicht findet
        let best = -2;
        for (const r of [-4, 0, 4]) best = Math.max(best, sc({ rot: [0, 0, r] }).score);
        cands.push({ rg, best });
      }
    }
  }
  cands.sort((x, y) => y.best - x.best);
  let top = null;
  for (const c of cands.slice(0, 3)) {
    const a = autoAdjust(c.rg, cal, size, framesFor(raw, c.rg, S), S);
    if (!top || a.after > top.res.after) top = { rig: c.rg, res: a };
  }
  return top;
}

/**
 * Kalibrierung + automatischer Abgleich für eine Datei.
 *   Liefert { cal: {source, note, intr}, adj, score, scoreBefore, rig (nur wenn neu ermittelt) }
 */
async function calibrate(m, { run, bin }, opts = {}) {
  const S = 512;
  const size = m.info.lensSize;
  const cal = await fileCalibration(m.path, m.info, run);
  const raw = await grabFrames(m, bin, S);
  let rig = Rig.normalize(m.rig);
  let found = null;
  if (opts.search) {
    found = findOrientation(rig, cal, size, raw, S);
    rig = found.rig;
  }
  const res = found ? found.res : autoAdjust(rig, cal, size, framesFor(raw, rig, S), S);
  return {
    cal: { source: cal.source, note: cal.note, intr: cal.intr },
    adj: res.adj,
    score: res.after,
    scoreBefore: res.before,
    rig: found ? { swap: rig.swap, lenses: rig.lenses } : null
  };
}

module.exports = {
  calibrate, findOrientation, grabFrames, framesFor, orientGray,
  project, orientIntr, idealIntr, scaleIntr, parseDjiCalibration, parseInstaOffset, pbDecode,
  fileCalibration, buildModel, autoAdjust, makeScorer, writePgm, scaleModel, makeUndistortMaps, makeWeightMap, v360Params, idealFov, toAngles
};
