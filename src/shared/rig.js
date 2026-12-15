/*
 * 360°-Kameras mit zwei Fischaugen-Objektiven (Insta360 .insv, DJI .osv):
 * Kameraprofile und die FFmpeg-Filter zum Zusammensetzen (Stitching).
 *
 * Verfahren: Jedes Objektiv wird mit dem FFmpeg-Filter v360 in ein
 * equirektangulares Rundumbild umgerechnet. Das erste Objektiv wird über
 * eine weiche Maske (Überblendung an der Naht) auf das zweite gelegt.
 * Vorschau-Proxy und Export nutzen exakt dieselbe Filterkette.
 */
(function (root, factory) {
  if (typeof module === 'object' && module.exports) module.exports = factory();
  else root.Rig = factory();
})(typeof self !== 'undefined' ? self : this, function () {
  'use strict';

  /*
   * Ein Profil:
   *   axis:   'vertical'  (Objektive oben/unten, z. B. DJI Avata 360)
   *           'horizontal' (Objektive vorne/hinten, z. B. Osmo 360, Insta360 X)
   *   fov:    Sichtfeld über die volle Bildbreite eines Objektivs (Grad)
   *   blend:  halbe Breite der Überblendzone an der Naht (Grad)
   *   swap:   Objektive vertauschen (welche Spur ist "oben"/"vorne")
   *   lenses: je Objektiv { rot: 0|90|180|270, flip: bool }
   *   yaw/pitch/roll: Feinkorrektur des zweiten Objektivs gegenüber dem ersten (Grad)
   *   heading: Drehung des ganzen Rundumbilds (wo ist "vorne", Grad)
   */
  const DEFAULTS = {
    'DJI Avata 360': { axis: 'vertical', fov: 190, blend: 3, swap: false, heading: 0 },
    'DJI Osmo 360': { axis: 'horizontal', fov: 200, blend: 4, swap: true, heading: 0 },
    'Insta360 X': { axis: 'vertical', fov: 200, blend: 4, swap: false, heading: 0, lenses: [{ rot: 0, flip: false }, { rot: 180, flip: false }] },
    'Unbekannt': { axis: 'horizontal', fov: 200, blend: 4, swap: false, heading: 0 }
  };

  function baseProfile() {
    return {
      axis: 'horizontal', fov: 200, blend: 4, swap: false, heading: 0,
      yaw: 0, pitch: 0, roll: 0,
      lenses: [{ rot: 0, flip: false }, { rot: 0, flip: false }]
    };
  }

  /** Kameramodell aus den Datei-Tags und dem Dateinamen bestimmen. */
  function modelFrom(tagsText, fileName) {
    const t = (tagsText || '').toLowerCase();
    const f = (fileName || '').toLowerCase();
    if (/avata\s*360/.test(t)) return 'DJI Avata 360';
    if (/osmo\s*360/.test(t)) return 'DJI Osmo 360';
    if (/insta360/.test(t) || f.endsWith('.insv')) return 'Insta360 X';
    if (f.endsWith('.osv')) return t.includes('avata') ? 'DJI Avata 360' : 'DJI Osmo 360';
    return 'Unbekannt';
  }

  function defaultProfile(model) {
    const p = baseProfile();
    const d = DEFAULTS[model] || DEFAULTS.Unbekannt;
    Object.assign(p, d);
    p.lenses = (d.lenses || [{ rot: 0, flip: false }, { rot: 0, flip: false }]).map((l) => ({ ...l }));
    return p;
  }

  /** Passende Objektivdrehung, wenn die Achse umgestellt wird (Kamera liegend/aufrecht). */
  function lensesForAxis(model, axis) {
    if (model === 'Insta360 X') return axis === 'vertical' ? [{ rot: 0, flip: false }, { rot: 180, flip: false }] : [{ rot: 0, flip: false }, { rot: 0, flip: false }];
    return null;
  }

  function normalize(p) {
    const b = baseProfile();
    const out = Object.assign(b, p || {});
    out.lenses = [0, 1].map((i) => Object.assign({ rot: 0, flip: false }, (p && p.lenses && p.lenses[i]) || {}));
    out.fov = Math.max(170, Math.min(240, Number(out.fov) || 200));
    out.blend = Math.max(0.5, Math.min(15, Number(out.blend) || 3));
    return out;
  }

  const f2 = (v) => Number(v || 0).toFixed(3);

  /** Ausrichtung eines Objektivbilds (Drehen/Spiegeln) als FFmpeg-Filter. */
  function orientFilter(lens) {
    const parts = [];
    if (lens.flip) parts.push('hflip');
    if (lens.rot === 90) parts.push('transpose=1');
    else if (lens.rot === 180) parts.push('hflip', 'vflip');
    else if (lens.rot === 270) parts.push('transpose=2');
    return parts;
  }

  /** Wohin zeigt welches Objektiv im Rundumbild (v360-Drehwinkel)? */
  function lensAngles(p, which) {
    // which: 0 = erstes Objektiv (oben/vorne), 1 = zweites (unten/hinten)
    const h = p.heading || 0;
    if (p.axis === 'vertical') {
      return which === 0
        ? { yaw: h, pitch: -90, roll: 0 }
        : { yaw: h + p.yaw, pitch: 90 + p.pitch, roll: p.roll };
    }
    return which === 0
      ? { yaw: h, pitch: 0, roll: 0 }
      : { yaw: h + 180 + p.yaw, pitch: p.pitch, roll: p.roll };
  }

  /**
   * Maske im Fischaugen-Bild des ersten Objektivs: 1 bis kurz vor 90° vom
   * Objektivmittelpunkt, dann linear auf 0 (Überblendzone ±blend um 90°).
   * Gibt einen geq-Ausdruck für ein quadratisches Graustufenbild zurück.
   */
  function maskExpr(p) {
    const half = p.fov / 2;
    const d = p.blend;
    return `255*clip((${90 + d}-hypot(X-W/2,Y-H/2)/(W/2)*${half})/${2 * d},0,1)`;
  }

  // --- Drehungen wie im FFmpeg-Filter v360: R = Ry(yaw)·Rx(pitch)·Rz(roll)
  // (Koordinaten: x rechts, y unten, z vorne; per Messung bestätigt).
  const D2R = Math.PI / 180;
  function rotMatrix(yaw, pitch, roll) {
    const [cy, sy] = [Math.cos(yaw * D2R), Math.sin(yaw * D2R)];
    const [cp, sp] = [Math.cos(pitch * D2R), Math.sin(pitch * D2R)];
    const [cr, sr] = [Math.cos(roll * D2R), Math.sin(roll * D2R)];
    return [
      [cy * cr + sy * sp * sr, -cy * sr + sy * sp * cr, sy * cp],
      [cp * sr, cp * cr, -sp],
      [-sy * cr + cy * sp * sr, sy * sr + cy * sp * cr, cy * cp]
    ];
  }
  function matMul(A, B) {
    return A.map((r) => [0, 1, 2].map((j) => r[0] * B[0][j] + r[1] * B[1][j] + r[2] * B[2][j]));
  }
  /** Matrix → (yaw, pitch, roll) für v360. */
  function toAngles(R) {
    const sp = Math.max(-1, Math.min(1, -R[1][2]));
    const pitch = Math.asin(sp) / D2R;
    if (Math.abs(sp) > 0.999999) {
      // Kardanische Blockade: Rollen auf 0, alles in den Schwenk
      return { yaw: Math.atan2(R[0][1] * sp, R[0][0]) / D2R, pitch, roll: 0 };
    }
    return { yaw: Math.atan2(R[0][2], R[2][2]) / D2R, pitch, roll: Math.atan2(R[1][0], R[1][1]) / D2R };
  }

  /**
   * v360-Filter für ein Objektiv.
   *   view = null → equirektangulares Rundumbild (w × h)
   *   view = { yaw, pitch, roll, hfov, vfov } → direkt der fertige Bildausschnitt
   */
  function v360Lens(p, which, w, h, view) {
    const l = lensAngles(p, which);
    let a = l;
    let out = 'e';
    let extra = '';
    if (view) {
      a = toAngles(matMul(rotMatrix(l.yaw, l.pitch, l.roll), rotMatrix(view.yaw || 0, view.pitch || 0, view.roll || 0)));
      out = 'flat';
      extra = `:h_fov=${f2(view.hfov)}:v_fov=${f2(view.vfov)}`;
    }
    return `v360=input=fisheye:output=${out}:ih_fov=${f2(p.fov)}:iv_fov=${f2(p.fov)}` +
      `:yaw=${f2(a.yaw)}:pitch=${f2(a.pitch)}:roll=${f2(a.roll)}${extra}:w=${w}:h=${h}:interp=lanczos`;
  }

  /**
   * Filterkette: zwei Objektiv-Eingänge → Bild.
   *   inA, inB: Filter-Pads der beiden Objektivbilder
   *   maskPad:  ohne view: Masken-Bild, bereits equirektangular (maskArgs)
   *             mit view:  Masken-Bild im Fischaugen-Raum (fisheyeMaskArgs)
   *   view:     null (equirektangular) oder Blickrichtung (direkt flach)
   */
  function stitchGraph(p, { inA, inB, maskPad, out, w, h, tag = 's', pixFmt = 'yuv420p10le', view = null }) {
    p = normalize(p);
    const [first, second] = p.swap ? [inB, inA] : [inA, inB];
    const oa = orientFilter(p.lenses[0]);
    const ob = orientFilter(p.lenses[1]);
    const alphaFmt = pixFmt.includes('10') ? 'yuva444p10le' : 'yuva444p';
    const parts = [`[${first}]${oa.concat([v360Lens(p, 0, w, h, view), `format=${alphaFmt}`]).join(',')}[${tag}a]`];
    let mpad = maskPad;
    if (view) {
      parts.push(`[${maskPad}]${[v360Lens(p, 0, w, h, view), 'format=gray'].join(',')}[${tag}m]`);
      mpad = `${tag}m`;
    }
    parts.push(
      `[${tag}a][${mpad}]alphamerge[${tag}am]`,
      `[${second}]${ob.concat([v360Lens(p, 1, w, h, view), `format=${pixFmt}`]).join(',')}[${tag}b]`,
      `[${tag}b][${tag}am]overlay=format=auto,format=${pixFmt}[${out}]`
    );
    return parts.join(';');
  }

  /** Masken-PNG equirektangular (für Vorschau/Standbild). */
  function maskArgs(p, w, h, outFile) {
    p = normalize(p);
    const s = 1024;
    const chain = [`geq=lum='${maskExpr(p)}'`, v360Lens(p, 0, w, h, null), 'format=gray'].join(',');
    return ['-hide_banner', '-loglevel', 'error', '-y', '-f', 'lavfi', '-i', `color=black:s=${s}x${s},format=gray`,
      '-vf', chain, '-frames:v', '1', outFile];
  }

  /** Masken-PNG im Fischaugen-Raum (für den Export, wird mitgedreht). */
  function fisheyeMaskArgs(p, outFile) {
    p = normalize(p);
    const s = 1024;
    return ['-hide_banner', '-loglevel', 'error', '-y', '-f', 'lavfi', '-i', `color=black:s=${s}x${s},format=gray`,
      '-vf', `geq=lum='${maskExpr(p)}',format=gray`, '-frames:v', '1', outFile];
  }

  /** Stabiler Kurzschlüssel eines Profils (für Cache-Dateinamen). */
  function key(p) {
    p = normalize(p);
    return JSON.stringify([p.axis, p.fov, p.blend, p.swap, p.heading, p.yaw, p.pitch, p.roll, p.lenses]);
  }

  return { DEFAULTS, modelFrom, defaultProfile, lensesForAxis, normalize, stitchGraph, maskArgs, fisheyeMaskArgs, maskExpr, lensAngles, orientFilter, key, rotMatrix, toAngles, matMul };
});
