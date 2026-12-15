/*
 * 360°-Kameras mit zwei Fischaugen-Objektiven (Insta360 .insv, DJI .osv):
 * Kameraprofile und Drehungen. Das eigentliche Zusammensetzen (mit der
 * Kalibrierung aus der Datei) steckt in src/main/stitch.js.
 *
 * Koordinaten wie im FFmpeg-Filter v360: x rechts, y unten, z vorne.
 * Kamera-Grundlage: Objektiv 1 zeigt "nach oben", Objektiv 2 "nach unten"
 * (wie bei liegender Kamera bzw. der DJI Avata 360). "Kamera aufrecht"
 * dreht das Ganze um 90°, sodass die Objektive nach vorne/hinten zeigen.
 */
(function (root, factory) {
  if (typeof module === 'object' && module.exports) module.exports = factory();
  else root.Rig = factory();
})(typeof self !== 'undefined' ? self : this, function () {
  'use strict';

  /*
   * Ein Profil:
   *   mount:   'flat' (Kamera lag flach / Objektive oben-unten) | 'upright' (aufrecht)
   *   swap:    welche Spur ist Objektiv 1  (kameraeigen, per Messung ermittelt)
   *   lenses:  je Objektiv { rot: 0|90|180|270, flip } (kameraeigen, per Messung ermittelt)
   *   fov:     Sichtfeld, nur wenn die Datei keine Kalibrierung enthält
   *   blend:   halbe Breite der Überblendung an der Naht (Grad)
   *   yaw/pitch/roll: Feinkorrektur Objektiv 2 (Grad, zusätzlich zum automatischen Abgleich)
   *   heading, levelPitch, levelRoll: Ausrichtung des Rundumbilds (vorne, Horizont)
   */
  const DEFAULTS = {
    // an echter Aufnahme gemessen (15.12.2026): Naht deckungsgleich mit DJI-Kalibrierung
    'DJI Avata 360': { mount: 'flat', swap: false, lenses: [{ rot: 270 }, { rot: 270 }], heading: 90, rim: 0.955 },
    // an echter X4-Aufnahme gemessen (15.12.2026)
    'Insta360 X': { mount: 'flat', swap: true, lenses: [{ rot: 180 }, { rot: 0 }], rim: 0.99 },
    // noch ohne Beispiel: wird beim ersten Import automatisch ermittelt
    'DJI Osmo 360': { mount: 'upright', swap: false, lenses: [{ rot: 0 }, { rot: 0 }], unverified: true },
    'Unbekannt': { mount: 'upright', swap: false, lenses: [{ rot: 0 }, { rot: 0 }], unverified: true }
  };

  function baseProfile() {
    return {
      mount: 'flat', fov: 200, blend: 3, swap: false, rim: 0.97,
      yaw: 0, pitch: 0, roll: 0, heading: 0, levelPitch: 0, levelRoll: 0,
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

  function normalize(p) {
    const out = Object.assign(baseProfile(), p || {});
    // ältere Profile (Version 0.2) kannten "axis"
    if (p && p.axis && !p.mount) out.mount = p.axis === 'horizontal' ? 'upright' : 'flat';
    delete out.axis;
    out.lenses = [0, 1].map((i) => {
      const l = (p && p.lenses && p.lenses[i]) || {};
      return { rot: [0, 90, 180, 270].includes(Number(l.rot)) ? Number(l.rot) : 0, flip: !!l.flip };
    });
    out.fov = Math.max(170, Math.min(240, Number(out.fov) || 200));
    out.blend = Math.max(0.5, Math.min(15, Number(out.blend) || 3));
    out.rim = Math.max(0.85, Math.min(1, Number(out.rim) || 0.97));
    for (const k of ['yaw', 'pitch', 'roll', 'heading', 'levelPitch', 'levelRoll']) out[k] = Number(out[k]) || 0;
    return out;
  }

  function defaultProfile(model) {
    const d = DEFAULTS[model] || DEFAULTS.Unbekannt;
    return normalize({ ...d, lenses: (d.lenses || []).map((l) => ({ ...l })) });
  }

  /** Ausrichtung eines Objektivbilds (Drehen/Spiegeln) als FFmpeg-Filter. */
  function orientFilter(lens) {
    const parts = [];
    if (lens.flip) parts.push('hflip');
    if (lens.rot === 90) parts.push('transpose=1');
    else if (lens.rot === 180) parts.push('hflip', 'vflip');
    else if (lens.rot === 270) parts.push('transpose=2');
    return parts;
  }

  // --- Drehungen wie im FFmpeg-Filter v360: R = Ry(yaw)·Rx(pitch)·Rz(roll)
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

  /**
   * Welt → Objektiv i (0 = Objektiv 1, 1 = Objektiv 2).
   *   extra: zusätzliche Drehung von Objektiv 2 (automatischer Abgleich)
   */
  function lensMatrix(p, which, extra) {
    const world = matMul(p.mount === 'upright' ? rotMatrix(0, 90, 0) : rotMatrix(0, 0, 0), rotMatrix(p.heading, p.levelPitch, p.levelRoll));
    if (which === 0) return matMul(rotMatrix(0, -90, 0), world);
    let lens = matMul(rotMatrix(p.yaw, p.pitch, p.roll), rotMatrix(0, 90, 0));
    if (extra) lens = matMul(rotMatrix(extra[0], extra[1], extra[2]), lens);
    return matMul(lens, world);
  }

  /** Stabiler Kurzschlüssel eines Profils (für Cache-Dateinamen). */
  function key(p) {
    p = normalize(p);
    return JSON.stringify([p.mount, p.fov, p.blend, p.rim, p.swap, p.heading, p.levelPitch, p.levelRoll, p.yaw, p.pitch, p.roll, p.lenses]);
  }

  return { DEFAULTS, modelFrom, defaultProfile, normalize, orientFilter, rotMatrix, matMul, lensMatrix, key };
});
