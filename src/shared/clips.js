/*
 * Clip-Logik (reine Funktionen, ohne Oberfläche) – wird von der Oberfläche
 * und von den Tests gemeinsam verwendet.
 *
 * Ein Clip: { id, mediaId, a, b, yaw, pitch, fov, merged }
 *   a, b  = Anfang/Ende in Sekunden im Original-Footage
 *   yaw/pitch/fov = Blickrichtung (nur bei 360°-Material, sonst null)
 */
(function (root, factory) {
  if (typeof module === 'object' && module.exports) module.exports = factory();
  else root.Clips = factory();
})(typeof self !== 'undefined' ? self : this, function () {
  'use strict';

  const MIN_LEN = 0.3; // kürzester erlaubter Clip in Sekunden

  function round(t) {
    return Math.round(t * 1000) / 1000;
  }

  function clamp(v, lo, hi) {
    return Math.min(hi, Math.max(lo, v));
  }

  /** Überlappende (oder sich berührende) Clips derselben Datei zusammenfügen. */
  function mergeOverlaps(clips, mediaId, keepId) {
    const other = clips.filter((c) => c.mediaId !== mediaId);
    const own = clips.filter((c) => c.mediaId === mediaId).sort((x, y) => x.a - y.a);
    const out = [];
    for (const c of own) {
      const last = out[out.length - 1];
      if (last && c.a <= last.b) {
        // Die Blickrichtung des "führenden" Clips bleibt erhalten:
        // der ausdrücklich bearbeitete (keepId), sonst der frühere.
        const lead = c.id === keepId ? c : last;
        out[out.length - 1] = {
          ...lead,
          id: last.id === keepId || c.id === keepId ? keepId : last.id,
          a: Math.min(last.a, c.a),
          b: Math.max(last.b, c.b),
          merged: true
        };
      } else {
        out.push({ ...c });
      }
    }
    return other.concat(out);
  }

  /**
   * Klick ins Footage: Clip der Länge len mittig um t anlegen
   * und mit überlappenden Clips zusammenfügen.
   */
  function addClick(clips, opts) {
    const { mediaId, t, len, duration, id, view } = opts;
    const half = len / 2;
    let a = t - half;
    let b = t + half;
    // Am Anfang/Ende des Footage die Länge möglichst erhalten.
    if (a < 0) { b = Math.min(duration, b - a); a = 0; }
    if (b > duration) { a = Math.max(0, a - (b - duration)); b = duration; }
    const clip = {
      id,
      mediaId,
      a: round(a),
      b: round(b),
      yaw: view ? view.yaw : null,
      pitch: view ? view.pitch : null,
      fov: view ? view.fov : null,
      roll: view ? (view.roll || 0) : null,
      merged: false
    };
    // Bei Überlappung übernimmt der neue Clip die Blickrichtung des vorhandenen.
    const overlapping = clips.find((c) => c.mediaId === mediaId && c.a <= clip.b && clip.a <= c.b);
    if (overlapping) {
      clip.yaw = overlapping.yaw;
      clip.pitch = overlapping.pitch;
      clip.fov = overlapping.fov;
      clip.roll = overlapping.roll;
    }
    const merged = mergeOverlaps(clips.concat([clip]), mediaId, overlapping ? overlapping.id : id);
    const result = merged.find((c) => c.mediaId === mediaId && c.a <= clip.a && clip.b <= c.b);
    return { clips: merged, clipId: result ? result.id : id };
  }

  /** Rand eines Clips verschieben (edge = 'a' oder 'b'). Ohne Zusammenfügen. */
  function moveEdge(clips, id, edge, t, duration) {
    return clips.map((c) => {
      if (c.id !== id) return c;
      if (edge === 'a') return { ...c, a: round(clamp(t, 0, c.b - MIN_LEN)) };
      return { ...c, b: round(clamp(t, c.a + MIN_LEN, duration)) };
    });
  }

  /** Clips in Abspiel-/Export-Reihenfolge: nach Reihenfolge der Dateien, dann Zeit. */
  function ordered(clips, mediaOrder) {
    const idx = {};
    mediaOrder.forEach((m, i) => { idx[m] = i; });
    return clips.slice().sort((x, y) => (idx[x.mediaId] ?? 1e9) - (idx[y.mediaId] ?? 1e9) || x.a - y.a);
  }

  function totalDuration(clips) {
    return clips.reduce((s, c) => s + (c.b - c.a), 0);
  }

  /** Zeit als mm:ss,s (deutsch). */
  function fmt(sec, decimals = 1) {
    if (!isFinite(sec)) return '–';
    const neg = sec < 0;
    sec = Math.abs(sec);
    const h = Math.floor(sec / 3600);
    const m = Math.floor((sec % 3600) / 60);
    const s = sec - h * 3600 - m * 60;
    let ss = s.toFixed(decimals);
    if (parseFloat(ss) >= 60) ss = (59.9).toFixed(decimals);
    ss = (s < 10 ? '0' : '') + ss.replace('.', ',');
    const mm = String(m).padStart(2, '0');
    return (neg ? '-' : '') + (h ? h + ':' : '') + mm + ':' + ss;
  }

  return { MIN_LEN, addClick, moveEdge, mergeOverlaps, ordered, totalDuration, fmt };
});
