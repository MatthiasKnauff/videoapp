/* global Clips, Rig, Viewer360 */
(function () {
  'use strict';

  const api = window.api;
  const $ = (id) => document.getElementById(id);
  const fmt = Clips.fmt;
  const DEFAULT_VIEW = { yaw: 0, pitch: 0, roll: 0, fov: 90 };
  const LENS = [2, 3, 5, 10];
  const COLOR_LABEL = { sdr: 'SDR', hlg: 'HDR · HLG', pq: 'HDR10', dlogm: 'D-Log M', lut: 'Log + LUT' };

  // ------------------------------------------------------------ Zustand
  const state = {
    media: [],          // { id, path, name, status, error, info, proxy, strip, progress, view, rig, color, lut }
    clips: [],          // siehe shared/clips.js
    currentId: null,
    selectedClipId: null,
    len: 3,
    zoom: 1,
    tlMode: 'datei',    // 'datei' | 'alle' | 'schnitt'
    projectFile: null,
    dirty: false,
    encoders: null,
    profiles: {},       // gespeicherte Kameraprofile je Modell
    playAll: null,      // { list, index } während "Alle Clips abspielen"
    exporting: null,
    formatTouched: false
  };
  let nextId = 1;
  const newId = (p) => p + (nextId++);
  const undoStack = [];
  const redoStack = [];

  const video = $('video');
  const canvas = $('gl');
  const viewer = new Viewer360(canvas, video);

  const media = (id) => state.media.find((m) => m.id === id);
  const current = () => media(state.currentId);
  const selectedClip = () => state.clips.find((c) => c.id === state.selectedClipId) || null;
  const mediaOrder = () => state.media.map((m) => m.id);
  const orderedClips = () => Clips.ordered(state.clips, mediaOrder());

  // ------------------------------------------------------------ Rückgängig
  function snapshot() {
    undoStack.push(JSON.stringify(state.clips));
    if (undoStack.length > 200) undoStack.shift();
    redoStack.length = 0;
    state.dirty = true;
    updateTitle();
  }
  function undo() {
    if (!undoStack.length) return;
    redoStack.push(JSON.stringify(state.clips));
    state.clips = JSON.parse(undoStack.pop());
    if (!selectedClip()) state.selectedClipId = null;
    renderAll();
  }
  function redo() {
    if (!redoStack.length) return;
    undoStack.push(JSON.stringify(state.clips));
    state.clips = JSON.parse(redoStack.pop());
    if (!selectedClip()) state.selectedClipId = null;
    renderAll();
  }

  // ------------------------------------------------------------ Hilfen
  let toastTimer = null;
  function toast(msg, ms = 3500) {
    const t = $('toast');
    t.textContent = msg;
    t.classList.add('show');
    clearTimeout(toastTimer);
    toastTimer = setTimeout(() => t.classList.remove('show'), ms);
  }
  function el(tag, attrs, ...children) {
    const e = document.createElement(tag);
    if (attrs) {
      for (const [k, v] of Object.entries(attrs)) {
        if (k === 'class') e.className = v;
        else if (k === 'style') e.style.cssText = v;
        else if (k.startsWith('on')) e.addEventListener(k.slice(2), v);
        else if (v !== null && v !== undefined && v !== false) e.setAttribute(k, v === true ? '' : v);
      }
    }
    for (const c of children) if (c !== null && c !== undefined) e.append(c.nodeType ? c : String(c));
    return e;
  }
  const deg = (v) => Math.round(v) + '°';
  const deg1 = (v) => (Math.round(v * 10) / 10).toString().replace('.', ',') + '°';
  const num = (v, d = 1) => v.toFixed(d).replace('.', ',');
  function sizeLabel(info) {
    const w = info.kind === 'dualfisheye' ? info.lensSize * 2 : Math.max(info.width, info.height);
    if (w >= 7600) return '8K';
    if (w >= 5600) return '5,7K';
    if (w >= 3800) return '4K';
    if (w >= 2600) return '2,7K';
    if (w >= 1900) return 'Full HD';
    return info.width + '×' + info.height;
  }
  function baseName(p) {
    return p.split(/[\\/]/).pop();
  }
  function updateTitle() {
    const name = state.projectFile ? baseName(state.projectFile).replace(/\.vaprojekt$/, '') : 'Neues Projekt';
    $('projectName').textContent = name + (state.dirty ? ' •' : '');
  }
  function colorOf(m) {
    if (!m.info) return null;
    return m.color && m.color !== 'auto' ? m.color : m.info.colorAuto;
  }
  const isHdrColor = (c) => c === 'hlg' || c === 'pq' || c === 'dlogm';
  /** Was der Hauptprozess über eine Datei wissen muss (ohne Oberflächen-Zustand). */
  function plain(m) {
    return { id: m.id, path: m.path, info: m.info, rig: m.rig, color: m.color || 'auto', lut: m.lut || null, cal: m.cal || null, adj: m.adj || null };
  }

  // ------------------------------------------------------------ Import
  async function addFiles(paths) {
    const known = new Set(state.media.map((m) => m.path));
    const fresh = paths.filter((p) => p && !known.has(p));
    if (!fresh.length) return;
    for (const p of fresh) {
      const m = { id: newId('m'), path: p, name: baseName(p), status: 'probe', progress: 0, view: { ...DEFAULT_VIEW }, color: 'auto', lut: null };
      state.media.push(m);
      if (!state.currentId) state.currentId = m.id;
    }
    state.dirty = true;
    renderAll();
    for (const p of fresh) {
      const m = state.media.find((x) => x.path === p);
      if (!m) continue;
      const r = await api.probe(p);
      if (!r.ok && r.skip) {
        // zweites Objektiv einer Insta360-Aufnahme: kommt mit der ersten Datei
        state.media = state.media.filter((x) => x !== m);
        if (state.currentId === m.id) state.currentId = state.media[0] ? state.media[0].id : null;
        renderAll();
        continue;
      }
      if (!r.ok) {
        m.status = 'error';
        m.error = r.error;
      } else {
        m.info = r.info;
        m.status = 'proxy';
        if (m.info.kind === 'dualfisheye') {
          m.rig = Rig.normalize(state.profiles[m.info.model] || Rig.defaultProfile(m.info.model));
          if (m.info.partner) state.media = state.media.filter((x) => x.path !== m.info.partner);
          m.status = 'calib';
        }
      }
      renderAll();
      if (m.id === state.currentId) selectMedia(m.id);
      if (m.status === 'calib') {
        // Unbekannte Kamera ohne gespeichertes Profil: Objektivzuordnung automatisch suchen
        const known = state.profiles[m.info.model] || !(Rig.DEFAULTS[m.info.model] || {}).unverified;
        await calibrateMedia(m, !known);
        m.status = 'proxy';
        renderAll();
      }
      pumpProxyQueue();
    }
    pumpProxyQueue();
  }

  /** Herstellerkalibrierung lesen und die Naht automatisch abgleichen. */
  async function calibrateMedia(m, search) {
    const r = await api.calibrate(plain(m), search);
    if (!media(m.id)) return;
    if (!r.ok) {
      m.calibError = r.error;
      toast(`Automatischer Abgleich für „${m.name}“ fehlgeschlagen – es wird ohne Feinabgleich zusammengesetzt.`, 6000);
      return;
    }
    m.cal = r.cal;
    m.adj = r.adj;
    m.seamScore = r.score;
    if (r.rig) {
      Object.assign(m.rig, r.rig);
      toast(`Objektivzuordnung für ${m.info.model} automatisch ermittelt – im ⚙-Dialog „Als Standard speichern“, dann geht es künftig schneller.`, 7000);
    }
  }

  let proxyBusy = false;
  async function pumpProxyQueue() {
    if (proxyBusy) return;
    const m = state.media.find((x) => x.status === 'proxy');
    if (!m) return;
    proxyBusy = true;
    const r = await api.proxy(plain(m));
    proxyBusy = false;
    if (!media(m.id)) { pumpProxyQueue(); return; }
    if (m.status !== 'proxy') { pumpProxyQueue(); return; }
    if (r.ok) {
      m.proxy = r.proxy;
      m.strip = r.strip;
      m.status = 'ready';
    } else {
      m.status = 'noproxy';
      m.error = 'Vorschau konnte nicht erstellt werden. Export funktioniert trotzdem.\n' + r.error;
    }
    renderAll();
    if (m.id === state.currentId) selectMedia(m.id, { keepTime: true });
    pumpProxyQueue();
  }
  function rebuildProxy(m) {
    m.proxy = null;
    m.strip = null;
    m.progress = 0;
    m.status = 'proxy';
    if (m.id === state.currentId) selectMedia(m.id, { keepTime: true });
    renderAll();
    pumpProxyQueue();
  }

  api.onProxyProgress(({ mediaId, progress }) => {
    const m = media(mediaId);
    if (!m) return;
    m.progress = progress;
    const bar = document.querySelector(`[data-mid="${mediaId}"] .mini-progress div`);
    if (bar) bar.style.width = Math.round(progress * 100) + '%';
    if (mediaId === state.currentId) renderPreviewInfo();
  });

  function removeMedia(id) {
    const m = media(id);
    if (!m) return;
    const n = state.clips.filter((c) => c.mediaId === id).length;
    if (n && !window.confirm(`„${m.name}“ entfernen? Die ${n} Clip(s) daraus werden ebenfalls gelöscht.`)) return;
    if (n) snapshot();
    state.clips = state.clips.filter((c) => c.mediaId !== id);
    state.media = state.media.filter((x) => x.id !== id);
    if (state.currentId === id) {
      state.currentId = state.media[0] ? state.media[0].id : null;
      selectMedia(state.currentId);
    }
    if (!selectedClip()) state.selectedClipId = null;
    state.dirty = true;
    renderAll();
  }

  // ------------------------------------------------------------ Auswahl
  function selectMedia(id, { keepTime = false, time = null, play = false } = {}) {
    const m = media(id);
    state.currentId = id || null;
    const t = keepTime ? video.currentTime : time;
    if (!m || !m.proxy) {
      video.removeAttribute('src');
      delete video.dataset.src;
      video.load();
    } else {
      const url = api.fileUrl(m.proxy);
      if (video.dataset.src !== url) {
        video.dataset.src = url;
        video.src = url;
        video.addEventListener('loadedmetadata', () => {
          if (t != null) video.currentTime = t;
          if (play) video.play();
        }, { once: true });
      } else {
        if (t != null) video.currentTime = t;
        if (play) video.play();
      }
    }
    renderAll();
  }

  function selectClip(id, { seek = true } = {}) {
    const c = state.clips.find((x) => x.id === id);
    state.selectedClipId = c ? c.id : null;
    if (c) {
      if (c.mediaId !== state.currentId) selectMedia(c.mediaId, { time: c.a });
      else if (seek) video.currentTime = c.a;
    }
    renderAll();
  }

  // ------------------------------------------------------------ Blickrichtung
  function activeViewTarget() {
    const m = current();
    if (!m || !m.info || !m.info.is360) return null;
    if (state.playAll) {
      const c = state.playAll.list[state.playAll.index];
      if (c && c.mediaId === m.id) return { kind: 'clip', clip: c };
    }
    const sc = selectedClip();
    if (sc && sc.mediaId === m.id) return { kind: 'clip', clip: sc };
    return { kind: 'free', media: m };
  }
  function activeView() {
    const t = activeViewTarget();
    if (!t) return DEFAULT_VIEW;
    if (t.kind === 'clip') return { yaw: t.clip.yaw ?? 0, pitch: t.clip.pitch ?? 0, roll: t.clip.roll ?? 0, fov: t.clip.fov ?? 90 };
    return { ...DEFAULT_VIEW, ...t.media.view };
  }
  let viewSnapshotTaken = false;
  function setActiveView(v, { commit = false } = {}) {
    const t = activeViewTarget();
    if (!t) return;
    const norm = (y) => ((((y + 180) % 360) + 360) % 360) - 180;
    const nv = {
      yaw: norm(v.yaw),
      pitch: Math.max(-89, Math.min(89, v.pitch)),
      roll: Math.max(-45, Math.min(45, v.roll || 0)),
      fov: Math.max(30, Math.min(140, v.fov))
    };
    if (t.kind === 'clip') {
      if (!viewSnapshotTaken) { snapshot(); viewSnapshotTaken = true; }
      const live = state.clips.find((c) => c.id === t.clip.id);
      if (live) Object.assign(live, nv);
      if (state.playAll) Object.assign(t.clip, nv);
    } else {
      t.media.view = nv;
    }
    if (commit) viewSnapshotTaken = false;
    renderView();
    if (t.kind === 'clip') renderClipList();
  }

  (function () {
    let drag = null;
    canvas.addEventListener('pointerdown', (e) => {
      if (!activeViewTarget()) return;
      canvas.setPointerCapture(e.pointerId);
      canvas.classList.add('dragging');
      drag = { x: e.clientX, y: e.clientY, v: { ...activeView() } };
    });
    canvas.addEventListener('pointermove', (e) => {
      if (!drag) return;
      const perPx = drag.v.fov / canvas.clientWidth;
      setActiveView({ ...drag.v, yaw: drag.v.yaw - (e.clientX - drag.x) * perPx, pitch: drag.v.pitch + (e.clientY - drag.y) * perPx });
    });
    const end = () => {
      if (!drag) return;
      drag = null;
      canvas.classList.remove('dragging');
      viewSnapshotTaken = false;
    };
    canvas.addEventListener('pointerup', end);
    canvas.addEventListener('pointercancel', end);
    canvas.addEventListener('wheel', (e) => {
      if (!activeViewTarget()) return;
      e.preventDefault();
      const v = activeView();
      setActiveView({ ...v, fov: v.fov + Math.sign(e.deltaY) * 4 });
      clearTimeout(canvas._wheelT);
      canvas._wheelT = setTimeout(() => { viewSnapshotTaken = false; }, 400);
    }, { passive: false });
  })();

  for (const [id, key] of [['rngYaw', 'yaw'], ['rngPitch', 'pitch'], ['rngFov', 'fov'], ['rngRoll', 'roll']]) {
    $(id).addEventListener('input', (e) => setActiveView({ ...activeView(), [key]: parseFloat(e.target.value) }));
    $(id).addEventListener('change', () => { viewSnapshotTaken = false; });
  }
  $('btnResetView').addEventListener('click', () => setActiveView({ ...DEFAULT_VIEW }, { commit: true }));

  // ------------------------------------------------------------ Clips setzen
  function addClipAt(t, mediaId) {
    const m = media(mediaId || state.currentId);
    if (!m || !m.info) return;
    const v = m.info.is360 ? { ...activeView() } : null;
    snapshot();
    const r = Clips.addClick(state.clips, {
      mediaId: m.id, t, len: state.len, duration: m.info.duration, id: newId('c'), view: v
    });
    state.clips = r.clips;
    state.selectedClipId = r.clipId;
    const merged = state.clips.find((c) => c.id === r.clipId);
    if (merged && merged.merged && merged.b - merged.a > state.len + 0.01) toast('Überlappende Clips wurden zusammengefügt.', 2000);
    renderAll();
  }

  function deleteClip(id) {
    snapshot();
    state.clips = state.clips.filter((c) => c.id !== id);
    if (state.selectedClipId === id) state.selectedClipId = null;
    renderAll();
  }

  // ------------------------------------------------------------ Zeitleiste
  const track = $('track');
  const strip = $('strip');
  const ruler = $('ruler');
  const scroller = $('scroller');

  /** Abschnitte der Zeitleiste je nach Modus. */
  function segments() {
    const ready = state.media.filter((m) => m.info);
    if (state.tlMode === 'alle') return ready.map((m) => ({ mediaId: m.id, from: 0, to: m.info.duration }));
    if (state.tlMode === 'schnitt') {
      return orderedClips().filter((c) => media(c.mediaId) && media(c.mediaId).info)
        .map((c) => ({ mediaId: c.mediaId, from: c.a, to: c.b, clipId: c.id }));
    }
    const m = current();
    return m && m.info ? [{ mediaId: m.id, from: 0, to: m.info.duration }] : [];
  }
  function layout() {
    const segs = segments();
    let off = 0;
    for (const s of segs) { s.offset = off; off += s.to - s.from; }
    return { segs, total: off };
  }
  /** Bildschirm-x → { seg, t (Zeit in der Datei), g (Gesamtzeit) } */
  function hitAt(clientX) {
    const { segs, total } = layout();
    if (!segs.length || !total) return null;
    const r = strip.getBoundingClientRect();
    const g = Math.min(total, Math.max(0, ((clientX - r.left) / r.width) * total));
    let seg = segs.find((s) => g >= s.offset && g <= s.offset + (s.to - s.from)) || segs[segs.length - 1];
    return { seg, t: seg.from + (g - seg.offset), g };
  }
  /** Gesamtposition einer Zeit in einer Datei (oder null, wenn nicht sichtbar). */
  function globalOf(mediaId, t, preferClipId) {
    const { segs, total } = layout();
    const cand = segs.filter((s) => s.mediaId === mediaId && t >= s.from - 0.001 && t <= s.to + 0.001);
    const s = cand.find((x) => x.clipId === preferClipId) || cand[0];
    if (!s || !total) return null;
    return { g: s.offset + (t - s.from), total };
  }
  function edgeTime(clientX, clip) {
    // beim Ziehen eines Randes: Zeit innerhalb der Datei des Clips
    const { segs, total } = layout();
    const s = segs.find((x) => x.mediaId === clip.mediaId);
    const m = media(clip.mediaId);
    if (!s || !m) return clip.a;
    const r = strip.getBoundingClientRect();
    const g = ((clientX - r.left) / r.width) * total;
    return Math.max(0, Math.min(m.info.duration, s.from + (g - s.offset)));
  }

  strip.addEventListener('pointerdown', (e) => {
    if (e.button !== 0) return;
    const target = e.target;
    // Randgriff ziehen (nicht im Schnitt-Modus)
    if (target.classList.contains('h')) {
      e.preventDefault();
      const id = target.closest('.clipmark').dataset.cid;
      const clip = state.clips.find((c) => c.id === id);
      if (!clip) return;
      const m = media(clip.mediaId);
      const edge = target.classList.contains('l') ? 'a' : 'b';
      snapshot();
      state.selectedClipId = id;
      if (clip.mediaId !== state.currentId) selectMedia(clip.mediaId, { time: clip.a });
      strip.setPointerCapture(e.pointerId);
      const move = (ev) => {
        const c0 = state.clips.find((x) => x.id === id);
        if (!c0) return;
        state.clips = Clips.moveEdge(state.clips, id, edge, edgeTime(ev.clientX, c0), m.info.duration);
        const c = state.clips.find((x) => x.id === id);
        if (c) video.currentTime = edge === 'a' ? c.a : c.b;
        renderStrip();
        renderClipList();
      };
      const up = () => {
        strip.removeEventListener('pointermove', move);
        strip.removeEventListener('pointerup', up);
        strip.removeEventListener('pointercancel', up);
        const before = state.clips.length;
        state.clips = Clips.mergeOverlaps(state.clips, m.id, id);
        if (state.clips.length < before) toast('Überlappende Clips wurden zusammengefügt.', 2000);
        if (!selectedClip()) state.selectedClipId = null;
        renderAll();
      };
      strip.addEventListener('pointermove', move);
      strip.addEventListener('pointerup', up);
      strip.addEventListener('pointercancel', up);
      return;
    }
    const hit = hitAt(e.clientX);
    if (!hit) return;
    stopPlayAll();
    // Klick auf vorhandenen Clip → auswählen und dorthin springen
    const mark = target.closest('.clipmark');
    if (mark || state.tlMode === 'schnitt') {
      const cid = mark ? mark.dataset.cid : hit.seg.clipId;
      state.selectedClipId = cid;
      if (hit.seg.mediaId !== state.currentId) selectMedia(hit.seg.mediaId, { time: hit.t });
      else video.currentTime = hit.t;
      renderAll();
      return;
    }
    // Klick ins Footage → neuer Clip
    if (hit.seg.mediaId !== state.currentId) {
      state.selectedClipId = null;
      selectMedia(hit.seg.mediaId, { time: hit.t });
    } else {
      video.currentTime = hit.t;
    }
    addClipAt(hit.t, hit.seg.mediaId);
  });

  ruler.addEventListener('pointerdown', (e) => {
    if (!layout().segs.length) return;
    ruler.setPointerCapture(e.pointerId);
    const seek = (ev) => {
      const hit = hitAt(ev.clientX);
      if (!hit) return;
      if (hit.seg.mediaId !== state.currentId) selectMedia(hit.seg.mediaId, { time: hit.t });
      else video.currentTime = hit.t;
      if (hit.seg.clipId) state.selectedClipId = hit.seg.clipId;
      renderPlayhead();
    };
    seek(e);
    const up = () => {
      ruler.removeEventListener('pointermove', seek);
      ruler.removeEventListener('pointerup', up);
    };
    ruler.addEventListener('pointermove', seek);
    ruler.addEventListener('pointerup', up);
  });

  function setZoom(z, anchorClientX) {
    const old = state.zoom;
    z = Math.max(1, Math.min(40, z));
    if (z === old) return;
    const r = scroller.getBoundingClientRect();
    const ax = anchorClientX != null ? anchorClientX - r.left : r.width / 2;
    const f = (scroller.scrollLeft + ax) / (r.width * old);
    state.zoom = z;
    $('rngZoom').value = String(Math.round(z));
    track.style.width = z * 100 + '%';
    renderRuler();
    scroller.scrollLeft = f * r.width * z - ax;
  }
  $('rngZoom').addEventListener('input', (e) => setZoom(parseFloat(e.target.value)));
  scroller.addEventListener('wheel', (e) => {
    if (!e.ctrlKey) return;
    e.preventDefault();
    setZoom(state.zoom * (e.deltaY < 0 ? 1.25 : 0.8), e.clientX);
  }, { passive: false });

  document.querySelectorAll('.tl-modes .seg-btn').forEach((b) => b.addEventListener('click', () => {
    state.tlMode = b.dataset.mode;
    renderCutter();
  }));

  // ------------------------------------------------------------ Abspielen
  function togglePlay() {
    if (state.playAll) { stopPlayAll(); return; }
    if (state.tlMode === 'schnitt' && video.paused) { startPlayAll(state.selectedClipId); return; }
    if (!video.src) return;
    if (video.paused) video.play(); else video.pause();
  }

  function startPlayAll(fromClipId) {
    const list = orderedClips().filter((c) => { const m = media(c.mediaId); return m && m.proxy; }).map((c) => ({ ...c }));
    if (!list.length) { toast('Noch keine Clips mit fertiger Vorschau vorhanden.'); return; }
    const start = Math.max(0, list.findIndex((c) => c.id === fromClipId));
    state.playAll = { list, index: start - 1 };
    nextPlayAll();
  }
  function nextPlayAll() {
    const pa = state.playAll;
    if (!pa) return;
    pa.index++;
    if (pa.index >= pa.list.length) { stopPlayAll(); return; }
    const c = pa.list[pa.index];
    state.selectedClipId = c.id;
    if (c.mediaId !== state.currentId) selectMedia(c.mediaId, { time: c.a, play: true });
    else { video.currentTime = c.a; video.play(); }
    renderAll();
  }
  function stopPlayAll() {
    if (!state.playAll) return;
    state.playAll = null;
    video.pause();
    renderAll();
  }
  /** Im Modus "Alle": am Ende einer Datei mit der nächsten weitermachen. */
  function continueWithNextMedia() {
    if (state.tlMode !== 'alle' || state.playAll) return false;
    const list = state.media.filter((m) => m.proxy);
    const i = list.findIndex((m) => m.id === state.currentId);
    const next = list[i + 1];
    if (!next) return false;
    state.selectedClipId = null;
    selectMedia(next.id, { time: 0, play: true });
    return true;
  }
  (function watch() {
    requestAnimationFrame(watch);
    const pa = state.playAll;
    if (pa && pa.index >= 0 && !video.seeking) {
      const c = pa.list[pa.index];
      if (c && c.mediaId === state.currentId && video.currentTime >= c.b - 0.02) nextPlayAll();
    }
    renderPlayhead();
  })();

  video.addEventListener('play', renderTransport);
  video.addEventListener('pause', renderTransport);
  video.addEventListener('ended', () => {
    if (state.playAll) nextPlayAll();
    else continueWithNextMedia();
    renderTransport();
  });

  $('btnPlay').addEventListener('click', togglePlay);
  $('btnPlayAll').addEventListener('click', () => (state.playAll ? stopPlayAll() : startPlayAll()));
  $('chkMute').addEventListener('change', (e) => { video.muted = e.target.checked; });

  // ------------------------------------------------------------ Rendern
  function renderAll() {
    renderMedia();
    renderPreviewInfo();
    renderView();
    renderCutter();
    renderClipList();
    renderTransport();
    renderExport();
    $('btnUndo').disabled = !undoStack.length;
    $('btnRedo').disabled = !redoStack.length;
    updateTitle();
  }

  function renderMedia() {
    const list = $('mediaList');
    list.replaceChildren(...state.media.map((m) => {
      const i = m.info;
      const n = state.clips.filter((c) => c.mediaId === m.id).length;
      const kindLabel = i ? (i.kind === 'dualfisheye' ? '360° roh' : i.is360 ? '360°' : 'flach') : '';
      const thumb = el('div', { class: 'thumb', style: m.strip ? `background-image:url("${api.fileUrl(m.strip)}")` : '' },
        i ? el('b', null, kindLabel) : null);
      const body = el('div', { class: 'body' }, el('div', { class: 'name', title: m.path }, m.name));
      if (m.status === 'error') {
        body.append(el('div', { class: 'err' }, m.error));
      } else if (!i) {
        body.append(el('div', { class: 'meta' }, 'Wird geprüft …'));
      } else {
        body.append(el('div', { class: 'meta' }, `${sizeLabel(i)} · ${fmt(i.duration, 0)} · ${num(i.fps, 0)} fps`));
        const c = colorOf(m);
        const badges = el('div', { class: 'badges' },
          el('span', { class: 'badge src', title: i.model }, i.source === 'iPhone' ? 'iPhone' : i.model !== 'Unbekannt' ? i.model.replace(/^DJI /, 'DJI ') : i.source),
          el('span', { class: 'badge' + (i.kind === 'dualfisheye' ? ' raw' : '') }, kindLabel),
          c ? el('span', { class: 'badge' + (isHdrColor(c) ? ' hdr' : ''), title: m.color === 'auto' && i.colorFromSrt ? 'aus der DJI-SRT-Datei erkannt' : '' }, COLOR_LABEL[c] || c) : null,
          i.dovi ? el('span', { class: 'badge hdr' }, 'Dolby Vision') : null,
          el('span', { class: 'badge' }, n === 1 ? '1 Clip' : n + ' Clips'));
        body.append(badges);
        if (m.status === 'calib') body.append(el('div', { class: 'meta' }, 'Naht wird abgeglichen …'));
        if (m.status === 'proxy') {
          body.append(el('div', { class: 'meta' }, i.kind === 'dualfisheye' ? 'Wird zusammengesetzt (Vorschau) …' : 'Arbeitskopie wird erstellt …'),
            el('div', { class: 'mini-progress' }, el('div', { style: `width:${Math.round((m.progress || 0) * 100)}%` })));
        }
        if (m.status === 'noproxy') body.append(el('div', { class: 'err', title: m.error }, 'Keine Vorschau möglich'));
      }
      const gear = i ? el('button', {
        type: 'button', class: 'gear', 'aria-label': 'Einstellungen dieser Datei', title: 'Farbprofil' + (i.kind === 'dualfisheye' ? ' und Stitching' : ''),
        onclick: (e) => { e.stopPropagation(); openSettings(m.id); }
      }, '⚙') : null;
      const remove = el('button', {
        type: 'button', class: 'remove', 'aria-label': 'Datei entfernen', title: 'Aus dem Projekt entfernen',
        onclick: (e) => { e.stopPropagation(); removeMedia(m.id); }
      }, '✕');
      return el('div', {
        class: 'media' + (m.id === state.currentId ? ' active' : '') + (m.status === 'error' ? ' error' : ''),
        'data-mid': m.id, role: 'button', tabindex: '0',
        onclick: () => { if (m.status !== 'error') { stopPlayAll(); selectMedia(m.id); } }
      }, thumb, body, gear, remove);
    }));
  }

  function renderPreviewInfo() {
    const m = current();
    const empty = $('previewEmpty');
    const is360 = !!(m && m.info && m.info.is360);
    viewer.active = is360 && !!(m && m.proxy) && !!viewer.gl;
    canvas.style.display = viewer.active ? 'block' : 'none';
    video.style.visibility = m && m.proxy && (!is360 || !viewer.gl) ? 'visible' : 'hidden';
    let text = '';
    if (!m) text = 'Zieh Videos links hinein, um zu beginnen.\n360°-Rohdateien (.insv, .osv), 360°-MP4 und flache Videos (auch iPhone).';
    else if (m.status === 'probe') text = 'Datei wird geprüft …';
    else if (m.status === 'calib') text = 'Kalibrierung wird gelesen und die Naht automatisch abgeglichen …\nDu kannst schon in den Filmstreifen klicken.';
    else if (m.status === 'proxy') text = `${m.info && m.info.kind === 'dualfisheye' ? 'Rundumbild wird für die Vorschau zusammengesetzt' : 'Arbeitskopie für die Vorschau wird erstellt'} … ${Math.round((m.progress || 0) * 100)} %\nDu kannst schon in den Filmstreifen klicken.`;
    else if (m.status === 'noproxy') text = 'Für diese Datei gibt es keine Vorschau – Clips setzen und Exportieren geht trotzdem.';
    else if (m.status === 'error') text = m.error;
    empty.style.display = text ? 'flex' : 'none';
    $('previewEmptyText').textContent = text;
    $('previewEmptyText').style.whiteSpace = 'pre-line';
    $('pvHint').style.display = viewer.active ? '' : 'none';
    if (state.playAll) $('pvLeft').textContent = `Alle Clips · Clip ${state.playAll.index + 1} von ${state.playAll.list.length}`;
    else $('pvLeft').textContent = m ? m.name : '';
    $('pvRight').textContent = m && m.info ? (is360 ? `360° → flach · Sichtfeld ${deg(activeView().fov)}` : 'flach') : '';
  }

  function renderView() {
    const t = activeViewTarget();
    $('view360').hidden = !t;
    if (!t) return;
    const v = activeView();
    viewer.setView(v);
    $('rngYaw').value = String(Math.round(v.yaw));
    $('rngPitch').value = String(Math.round(v.pitch));
    $('rngFov').value = String(Math.round(v.fov));
    $('rngRoll').value = String(v.roll || 0);
    $('outYaw').textContent = deg(v.yaw);
    $('outPitch').textContent = deg(v.pitch);
    $('outFov').textContent = deg(v.fov);
    $('outRoll').textContent = deg1(v.roll || 0);
    const nr = t.kind === 'clip' ? clipNumber(t.clip.id) : null;
    $('viewTarget').textContent = t.kind === 'clip' ? `Blickrichtung gilt für Clip ${nr}` : 'Freie Ansicht – gilt für neue Clips';
    $('pvRight').textContent = `360° → flach · Sichtfeld ${deg(v.fov)}`;
  }

  function clipNumber(id) {
    const i = orderedClips().findIndex((c) => c.id === id);
    return i < 0 ? '–' : i + 1;
  }

  function renderCutter() {
    $('lenButtons').replaceChildren(...LENS.map((v) => el('button', {
      type: 'button', class: 'btn' + (state.len === v ? ' on' : ''),
      onclick: () => { state.len = v; $('lenCustom').value = ''; renderCutter(); }
    }, v + ' s')));
    if (!LENS.includes(state.len)) $('lenCustom').value = String(state.len);
    document.querySelectorAll('.tl-modes .seg-btn').forEach((b) => b.classList.toggle('on', b.dataset.mode === state.tlMode));
    const m = current();
    const { segs, total } = layout();
    if (state.tlMode === 'datei') $('curName').textContent = m ? m.name : 'Keine Datei ausgewählt';
    else if (state.tlMode === 'alle') $('curName').textContent = `Alle Aufnahmen (${segs.length})`;
    else $('curName').textContent = segs.length ? `Schnitt: ${segs.length} Clip(s) – Klick springt zum Clip` : 'Schnitt: noch keine Clips';
    $('curDur').textContent = total ? 'Länge ' + fmt(total) : '';
    renderRuler();
    renderStrip();
  }

  function renderRuler() {
    const { total } = layout();
    if (!total) { ruler.replaceChildren(); return; }
    const width = scroller.clientWidth * state.zoom || 800;
    const steps = [0.5, 1, 2, 5, 10, 15, 30, 60, 120, 300, 600, 900, 1800, 3600];
    const step = steps.find((s) => (s / total) * width >= 90) || 3600;
    const ticks = [];
    for (let t = 0; t <= total + 1e-6; t += step) {
      ticks.push(el('div', { class: 'tick', style: `left:${(t / total) * 100}%` }, fmt(t, step < 1 ? 1 : 0)));
      const minor = t + step / 2;
      if (minor < total) ticks.push(el('div', { class: 'tick minor', style: `left:${(minor / total) * 100}%` }));
    }
    ruler.replaceChildren(...ticks);
  }

  function renderStrip() {
    const { segs, total } = layout();
    strip.replaceChildren();
    strip.classList.toggle('empty', !segs.length);
    if (!total) return;
    // Filmstreifen-Abschnitte
    for (const s of segs) {
      const m = media(s.mediaId);
      const len = s.to - s.from;
      const seg = el('div', {
        class: 'seg' + (s.mediaId === state.currentId && state.tlMode !== 'datei' ? ' cur' : ''),
        style: `left:${(s.offset / total) * 100}%;width:${(len / total) * 100}%`
      });
      if (m.strip) {
        seg.append(el('div', {
          class: 'img',
          style: `background-image:url("${api.fileUrl(m.strip)}");width:${(m.info.duration / len) * 100}%;left:${(-s.from / len) * 100}%`
        }));
      }
      if (state.tlMode !== 'datei') seg.append(el('span', { class: 'lbl' }, s.clipId ? `${clipNumber(s.clipId)} · ${m.name}` : m.name));
      strip.append(seg);
    }
    // Clip-Markierungen
    const showMarks = state.tlMode !== 'schnitt';
    for (const c of state.clips) {
      if (!showMarks) {
        if (c.id !== state.selectedClipId) continue;
      }
      const pos = globalOf(c.mediaId, c.a, c.id);
      if (!pos) continue;
      const mark = el('div', {
        class: 'clipmark' + (c.id === state.selectedClipId ? ' sel' : ''),
        'data-cid': c.id,
        style: `left:${(pos.g / total) * 100}%;width:${((c.b - c.a) / total) * 100}%`,
        title: `Clip ${clipNumber(c.id)}: ${fmt(c.a)} – ${fmt(c.b)}`
      }, el('span', { class: 'nr' }, clipNumber(c.id)));
      if (showMarks) mark.append(el('div', { class: 'h l', title: 'Anfang ziehen' }), el('div', { class: 'h r', title: 'Ende ziehen' }));
      strip.append(mark);
    }
  }

  function renderPlayhead() {
    const m = current();
    const ph = $('playhead');
    if (!m || !m.info || !video.src) { ph.style.display = 'none'; $('timeLabel').textContent = '00:00,0 / 00:00,0'; return; }
    const t = video.currentTime || 0;
    $('timeLabel').textContent = `${fmt(t)} / ${fmt(m.info.duration)}`;
    const pos = globalOf(m.id, t, state.selectedClipId);
    if (!pos) { ph.style.display = 'none'; return; }
    ph.style.display = '';
    ph.style.left = (pos.g / pos.total) * 100 + '%';
  }

  function renderTransport() {
    const playing = !video.paused || !!state.playAll;
    $('lblPlay').textContent = playing ? 'Pause' : 'Abspielen';
    $('icoPlay').innerHTML = playing ? '<path d="M6 4h4v16H6zM14 4h4v16h-4z"/>' : '<path d="M6 4l14 8-14 8z"/>';
    $('btnPlayAll').classList.toggle('on', !!state.playAll);
    $('btnPlayAll').textContent = state.playAll ? 'Stopp' : 'Alle Clips abspielen';
    renderPreviewInfo();
  }

  function renderClipList() {
    const list = orderedClips();
    $('clipCount').textContent = String(list.length);
    $('clipTotal').textContent = 'Gesamt ' + num(Clips.totalDuration(list)) + ' s';
    const box = $('clipList');
    if (!list.length) {
      box.replaceChildren(el('div', { class: 'clip-empty' }, 'Noch keine Clips – einfach in den Filmstreifen klicken.'));
      return;
    }
    box.replaceChildren(...list.map((c, i) => {
      const m = media(c.mediaId);
      const view = m && m.info && m.info.is360
        ? `Blick: Schwenk ${deg(c.yaw ?? 0)}, Neigung ${deg(c.pitch ?? 0)}, Sichtfeld ${deg(c.fov ?? 90)}${c.roll ? ', Horizont ' + deg1(c.roll) : ''}`
        : 'flaches Video';
      return el('div', {
        class: 'clip' + (c.id === state.selectedClipId ? ' sel' : ''),
        role: 'button', tabindex: '0',
        onclick: () => { stopPlayAll(); selectClip(c.id); }
      },
      el('div', { class: 'nr' }, i + 1),
      el('div', { class: 'body' },
        el('div', { class: 'name', title: m ? m.path : '' }, m ? m.name : '?'),
        el('div', { class: 'meta' }, `${fmt(c.a)} – ${fmt(c.b)} · ${num(c.b - c.a)} s${c.merged ? ' · zusammengefügt' : ''}`),
        el('div', { class: 'meta' }, view)),
      el('button', {
        type: 'button', class: 'del', 'aria-label': 'Clip löschen', title: 'Clip löschen (Entf)',
        onclick: (e) => { e.stopPropagation(); deleteClip(c.id); }
      }, '✕'));
    }));
  }

  // ------------------------------------------------------------ Datei-Einstellungen
  const setUi = { mediaId: null, rig: null, color: 'auto', lut: null, cal: null, adj: null, score: null, stillTimer: null, stillReq: 0, busy: false };

  function openSettings(id) {
    const m = media(id);
    if (!m || !m.info) return;
    setUi.mediaId = id;
    setUi.color = m.color || 'auto';
    setUi.lut = m.lut || null;
    setUi.rig = m.rig ? Rig.normalize(JSON.parse(JSON.stringify(m.rig))) : null;
    setUi.cal = m.cal || null;
    setUi.adj = m.adj || null;
    setUi.score = m.seamScore ?? null;
    $('setTitle').textContent = m.name;
    $('setSub').textContent = `${m.info.model} · ${m.info.kind === 'dualfisheye' ? '360° Rohdatei (zwei Objektive)' : m.info.is360 ? '360° (equirektangular)' : 'flaches Video'}`;
    const autoLbl = COLOR_LABEL[m.info.colorAuto] || m.info.colorAuto;
    $('setColor').querySelector('option[value="auto"]').textContent = `Automatisch (erkannt: ${autoLbl}${m.info.colorFromSrt ? ', aus SRT-Datei' : ''})`;
    $('stitchSec').hidden = m.info.kind !== 'dualfisheye';
    $('settingsModal').hidden = false;
    fillSettings();
    if (m.info.kind === 'dualfisheye') refreshStill(true);
  }
  function calibText() {
    if (setUi.busy) return { cls: '', text: 'Naht wird abgeglichen … (vergleicht beide Objektive im Überlappungsbereich)' };
    const src = setUi.cal ? setUi.cal.note || setUi.cal.source : 'noch nicht abgeglichen';
    if (setUi.score == null) return { cls: 'warn', text: `Kalibrierung: ${src}.` };
    const pct = Math.round(Math.max(0, setUi.score) * 100);
    const cls = pct >= 55 ? 'good' : pct >= 30 ? '' : 'warn';
    const hint = pct >= 55 ? 'sehr gut' : pct >= 30 ? 'brauchbar (nahe Motive an der Naht senken den Wert)' : 'schwach – „Objektivzuordnung neu suchen“ probieren';
    return { cls, text: `Kalibrierung: ${src} · automatischer Abgleich · Übereinstimmung an der Naht ${pct} % (${hint})` };
  }
  function fillSettings() {
    $('setColor').value = setUi.color;
    $('lutRow').hidden = setUi.color !== 'lut';
    $('lutName').textContent = setUi.lut ? baseName(setUi.lut) : 'keine LUT gewählt';
    const hints = {
      auto: 'Die App erkennt das Profil aus der Datei (bei DJI aus der .SRT-Datei daneben).',
      sdr: 'Normales Video ohne HDR.',
      hlg: 'HDR wie beim iPhone. Bleibt beim HLG-Export unverändert.',
      pq: 'HDR10-Material.',
      dlogm: 'DJI-Logprofil. Wird mit der D-Log-M-Kurve (Avata 360/Osmo 360) korrekt nach HDR oder SDR umgerechnet.',
      lut: 'Für andere Logprofile (z. B. Insta360 I-Log, Apple Log): Hersteller-LUT nach Rec.709 wählen.'
    };
    $('colorHint').textContent = hints[setUi.color] || '';
    const r = setUi.rig;
    if (!r) return;
    const ct = calibText();
    $('calibLine').className = 'calib-line ' + ct.cls;
    $('calibLine').textContent = ct.text;
    $('btnRecalib').disabled = $('btnSearch').disabled = setUi.busy;
    $('rigMount').value = r.mount;
    $('rigFov').value = String(r.fov);
    $('rigFov').disabled = !!(setUi.cal && setUi.cal.source !== 'ideal');
    $('rigBlend').value = String(r.blend);
    $('rigHeading').value = String(r.heading);
    $('rigLevelPitch').value = String(r.levelPitch);
    $('rigLevelRoll').value = String(r.levelRoll);
    $('rigSwap').checked = !!r.swap;
    $('rigRot0').value = String(r.lenses[0].rot);
    $('rigRot1').value = String(r.lenses[1].rot);
    $('rigFlip0').checked = !!r.lenses[0].flip;
    $('rigFlip1').checked = !!r.lenses[1].flip;
    $('rigYaw').value = String(r.yaw);
    $('rigPitch').value = String(r.pitch);
    $('rigRoll').value = String(r.roll);
    $('outRigFov').textContent = deg1(r.fov);
    $('outRigBlend').textContent = '±' + deg1(r.blend);
    $('outRigHeading').textContent = deg(r.heading);
    $('outRigLP').textContent = deg1(r.levelPitch);
    $('outRigLR').textContent = deg1(r.levelRoll);
    $('outRigYaw').textContent = deg1(r.yaw);
    $('outRigPitch').textContent = deg1(r.pitch);
    $('outRigRoll').textContent = deg1(r.roll);
  }
  function readRigFromUi() {
    const r = setUi.rig;
    const before = JSON.stringify([r.swap, r.lenses]);
    r.mount = $('rigMount').value;
    r.fov = parseFloat($('rigFov').value);
    r.blend = parseFloat($('rigBlend').value);
    r.heading = parseFloat($('rigHeading').value);
    r.levelPitch = parseFloat($('rigLevelPitch').value);
    r.levelRoll = parseFloat($('rigLevelRoll').value);
    r.swap = $('rigSwap').checked;
    r.lenses[0].rot = parseInt($('rigRot0').value, 10);
    r.lenses[1].rot = parseInt($('rigRot1').value, 10);
    r.lenses[0].flip = $('rigFlip0').checked;
    r.lenses[1].flip = $('rigFlip1').checked;
    r.yaw = parseFloat($('rigYaw').value);
    r.pitch = parseFloat($('rigPitch').value);
    r.roll = parseFloat($('rigRoll').value);
    // Andere Objektivzuordnung → bisheriger Abgleich passt nicht mehr
    if (JSON.stringify([r.swap, r.lenses]) !== before) { setUi.adj = null; setUi.score = null; }
  }
  function refreshStill(now) {
    clearTimeout(setUi.stillTimer);
    setUi.stillTimer = setTimeout(async () => {
      const m = media(setUi.mediaId);
      if (!m || $('settingsModal').hidden || !setUi.rig) return;
      const req = ++setUi.stillReq;
      $('stillBusy').hidden = false;
      const t = m.id === state.currentId ? (video.currentTime || 0) : Math.min(1, m.info.duration / 2);
      const r = await api.stitchStill({ ...plain(m), rig: setUi.rig, color: setUi.color, lut: setUi.lut, cal: setUi.cal, adj: setUi.adj }, t);
      if (req !== setUi.stillReq) return;
      $('stillBusy').hidden = true;
      if (r.ok) $('stillImg').src = api.fileUrl(r.file) + '?t=' + Date.now();
      else toast('Standbild fehlgeschlagen: ' + r.error.split('\n').slice(-1)[0], 6000);
    }, now ? 0 : 350);
  }
  async function recalibrate(search) {
    const m = media(setUi.mediaId);
    if (!m || setUi.busy) return;
    setUi.busy = true;
    fillSettings();
    const r = await api.calibrate({ ...plain(m), rig: setUi.rig }, search);
    setUi.busy = false;
    if (!r.ok) { toast('Abgleich fehlgeschlagen: ' + r.error.split('\n')[0], 6000); fillSettings(); return; }
    setUi.cal = r.cal;
    setUi.adj = r.adj;
    setUi.score = r.score;
    if (r.rig) Object.assign(setUi.rig, r.rig);
    fillSettings();
    refreshStill(true);
  }
  ['rigMount', 'rigFov', 'rigBlend', 'rigHeading', 'rigLevelPitch', 'rigLevelRoll', 'rigSwap', 'rigRot0', 'rigRot1', 'rigFlip0', 'rigFlip1', 'rigYaw', 'rigPitch', 'rigRoll'].forEach((id) => {
    $(id).addEventListener('input', () => { readRigFromUi(); fillSettings(); refreshStill(false); });
  });
  $('btnRecalib').addEventListener('click', () => recalibrate(false));
  $('btnSearch').addEventListener('click', () => recalibrate(true));
  $('setColor').addEventListener('change', (e) => {
    setUi.color = e.target.value;
    fillSettings();
    if (setUi.rig) refreshStill(false);
  });
  $('btnLut').addEventListener('click', async () => {
    const f = await api.chooseLut();
    if (!f) return;
    setUi.lut = f;
    fillSettings();
    if (setUi.rig) refreshStill(false);
  });
  $('btnRigDefault').addEventListener('click', () => {
    const m = media(setUi.mediaId);
    setUi.rig = Rig.defaultProfile(m.info.model);
    setUi.adj = null;
    setUi.score = null;
    fillSettings();
    recalibrate(false);
  });
  $('btnRigSave').addEventListener('click', async () => {
    const m = media(setUi.mediaId);
    state.profiles = await api.setProfile(m.info.model, setUi.rig);
    toast(`Gespeichert: Diese Einstellungen gelten künftig für alle Aufnahmen der ${m.info.model}.`);
  });
  $('btnSetCancel').addEventListener('click', () => { $('settingsModal').hidden = true; setUi.stillReq++; });
  $('btnSetApply').addEventListener('click', async () => {
    const m = media(setUi.mediaId);
    $('settingsModal').hidden = true;
    setUi.stillReq++;
    if (!m) return;
    if (setUi.color === 'lut' && !setUi.lut) { toast('Ohne LUT-Datei bleibt das Farbprofil unverändert.'); setUi.color = m.color; }
    const changed = m.color !== setUi.color || m.lut !== setUi.lut || (setUi.rig && Rig.key(setUi.rig) !== Rig.key(m.rig)) ||
      JSON.stringify(setUi.adj) !== JSON.stringify(m.adj || null);
    m.color = setUi.color;
    m.lut = setUi.lut;
    if (setUi.rig) {
      m.rig = setUi.rig;
      m.cal = setUi.cal;
      m.adj = setUi.adj;
      m.seamScore = setUi.score;
    }
    if (changed) {
      state.dirty = true;
      // Objektivzuordnung geändert, aber nicht neu abgeglichen → jetzt abgleichen
      if (m.info.kind === 'dualfisheye' && !m.adj) { m.status = 'calib'; renderAll(); await calibrateMedia(m, false); }
      rebuildProxy(m);
      toast('Übernommen – die Vorschau wird neu erstellt.');
    }
  });

  // ------------------------------------------------------------ Export
  function exportPlan() {
    const list = orderedClips();
    const ms = [...new Set(list.map((c) => c.mediaId))].map(media).filter(Boolean);
    const colors = ms.map(colorOf);
    return { list, ms, anyHdr: colors.some(isHdrColor), anySdr: colors.some((c) => !isHdrColor(c)) };
  }

  function renderExport() {
    const plan = exportPlan();
    const sel = $('selFormat');
    if (!state.formatTouched && plan.list.length) sel.value = plan.anyHdr ? 'hlg' : 'hevc-sdr';
    const target = sel.value === 'hlg' ? 'hlg' : sel.value === 'pq' ? 'pq' : 'sdr';
    const warn = $('hdrWarn');
    const notes = [];
    if (target !== 'sdr' && plan.anySdr) notes.push('SDR-Clips werden ins HDR eingepasst (Weiß auf 203 nit), damit sie neben den HDR-Clips natürlich wirken.');
    if (target === 'sdr' && plan.anyHdr) notes.push('HDR- und Log-Clips werden für SDR angepasst (Tonemapping).');
    if (plan.ms.some((m) => colorOf(m) === 'dlogm')) notes.push('D-Log-M-Clips werden mit der DJI-Kurve umgerechnet.');
    warn.hidden = !notes.length;
    warn.textContent = notes.join(' ');
    const enc = state.encoders;
    if (enc) {
      const hw = sel.value === 'h264-sdr' ? enc.h264Nvenc : target !== 'sdr' ? enc.hevcNvenc10 : enc.hevcNvenc;
      const raw = plan.ms.some((m) => m.info && m.info.kind === 'dualfisheye');
      $('encLine').textContent = (hw ? 'Rendern über die Nvidia-Grafikkarte (NVENC)' : 'Rendern über den Prozessor (keine Nvidia-Karte erkannt – dauert länger)') +
        (raw ? ' · 360°-Rohdateien werden dabei aus dem Original zusammengesetzt' : '');
    }
    $('btnExport').disabled = !plan.list.length || !!state.exporting || !(enc && enc.ffmpegFound);
  }
  $('selFormat').addEventListener('change', () => { state.formatTouched = true; renderExport(); });

  async function doExport() {
    const plan = exportPlan();
    if (!plan.list.length) return;
    if (plan.ms.some((m) => !m.info)) { toast('Es werden noch Dateien geprüft – bitte kurz warten.'); return; }
    const first = plan.ms[0];
    const sep = first.path.includes('\\') ? '\\' : '/';
    const suggested = first.path.replace(/[\\/][^\\/]*$/, '') + sep + 'Schnitt.mp4';
    const output = await api.chooseExport(suggested);
    if (!output) return;
    if (plan.ms.some((m) => m.path === output)) { toast('Bitte einen anderen Dateinamen wählen – das ist eine Quelldatei.'); return; }
    const [w, h] = $('selRes').value.split('x').map(Number);
    const fmtSel = $('selFormat').value;
    const job = {
      id: 'e' + Date.now(),
      output,
      width: w,
      height: h,
      codec: fmtSel === 'h264-sdr' ? 'h264' : 'hevc',
      target: fmtSel === 'hlg' ? 'hlg' : fmtSel === 'pq' ? 'pq' : 'sdr',
      quality: $('selQuality').value,
      fps: first.info.fps,
      clips: plan.list.map((c) => ({ mediaId: c.mediaId, a: c.a, b: c.b, yaw: c.yaw, pitch: c.pitch, roll: c.roll || 0, fov: c.fov })),
      media: plan.ms.map(plain)
    };
    state.exporting = job;
    $('exportBox').hidden = false;
    $('exportResult').hidden = true;
    $('exportBar').style.width = '0%';
    $('exportText').textContent = 'Export läuft … 0 %';
    renderExport();
    const t0 = Date.now();
    const r = await api.exportVideo(job);
    state.exporting = null;
    $('exportBox').hidden = true;
    const res = $('exportResult');
    res.hidden = false;
    if (r.ok) {
      const secs = Math.round((Date.now() - t0) / 1000);
      res.className = 'export-result ok';
      res.replaceChildren(
        el('div', null, `Fertig in ${Math.floor(secs / 60)}:${String(secs % 60).padStart(2, '0')} min: ${baseName(output)}`),
        el('button', { type: 'button', class: 'btn small', onclick: () => api.showFile(output) }, 'Im Ordner zeigen'));
    } else if (r.cancelled) {
      res.className = 'export-result err';
      res.textContent = 'Export abgebrochen.';
    } else {
      res.className = 'export-result err';
      res.textContent = 'Export fehlgeschlagen:\n' + r.error;
    }
    renderExport();
  }
  api.onExportProgress(({ id, progress }) => {
    if (!state.exporting || state.exporting.id !== id) return;
    const p = Math.round(progress * 100);
    $('exportBar').style.width = p + '%';
    $('exportText').textContent = `Export läuft … ${p} %`;
  });
  $('btnExport').addEventListener('click', doExport);
  $('btnCancel').addEventListener('click', () => { if (state.exporting) api.cancelExport(state.exporting.id); });

  // ------------------------------------------------------------ Projekte
  function projectData() {
    return {
      app: 'Video-App',
      version: 2,
      len: state.len,
      tlMode: state.tlMode,
      media: state.media.map((m) => ({ id: m.id, path: m.path, view: m.view, color: m.color, lut: m.lut, rig: m.rig || null, adj: m.adj || null, seamScore: m.seamScore ?? null })),
      clips: state.clips
    };
  }
  async function saveProject() {
    const f = await api.saveProject(projectData(), state.projectFile);
    if (!f) return;
    state.projectFile = f;
    state.dirty = false;
    updateTitle();
    toast('Projekt gespeichert.', 1800);
  }
  async function openProject() {
    if (state.dirty && (state.media.length || state.clips.length) && !window.confirm('Ungespeicherte Änderungen verwerfen?')) return;
    const r = await api.openProject();
    if (!r) return;
    const d = r.data;
    if (!d || d.app !== 'Video-App') { toast('Das ist keine Video-App-Projektdatei.'); return; }
    stopPlayAll();
    state.media = [];
    state.clips = [];
    state.currentId = null;
    state.selectedClipId = null;
    undoStack.length = 0;
    redoStack.length = 0;
    state.len = d.len || 3;
    state.tlMode = d.tlMode || 'datei';
    const missing = [];
    for (const pm of d.media || []) {
      const exists = await api.fileExists(pm.path);
      const m = {
        id: pm.id, path: pm.path, name: baseName(pm.path), status: exists ? 'probe' : 'error', progress: 0,
        view: { ...DEFAULT_VIEW, ...(pm.view || {}) }, color: pm.color || 'auto', lut: pm.lut || null, rig: pm.rig || null, adj: pm.adj || null, seamScore: pm.seamScore ?? null
      };
      if (!exists) { m.error = 'Datei nicht gefunden: ' + pm.path; missing.push(m.name); }
      state.media.push(m);
    }
    for (const x of state.media.concat(d.clips || [])) {
      const n = parseInt(String(x.id).replace(/\D/g, ''), 10);
      if (n >= nextId) nextId = n + 1;
    }
    state.clips = (d.clips || []).filter((c) => media(c.mediaId));
    state.projectFile = r.file;
    state.dirty = false;
    state.currentId = (state.media.find((m) => m.status !== 'error') || {}).id || null;
    renderAll();
    for (const m of state.media) {
      if (m.status === 'error') continue;
      const pr = await api.probe(m.path);
      if (!pr.ok) { m.status = 'error'; m.error = pr.error; continue; }
      m.info = pr.info;
      m.status = 'proxy';
      if (m.info.kind === 'dualfisheye') {
        m.rig = Rig.normalize(m.rig || state.profiles[m.info.model] || Rig.defaultProfile(m.info.model));
        if (!m.adj) { m.status = 'calib'; renderMedia(); await calibrateMedia(m, false); m.status = 'proxy'; }
      }
      renderMedia();
      if (m.id === state.currentId) selectMedia(m.id);
    }
    renderAll();
    if (missing.length) toast('Nicht gefunden: ' + missing.join(', '), 6000);
    pumpProxyQueue();
  }
  $('btnSave').addEventListener('click', saveProject);
  $('btnOpen').addEventListener('click', openProject);
  $('btnUndo').addEventListener('click', undo);
  $('btnRedo').addEventListener('click', redo);
  $('btnHelp').addEventListener('click', () => { $('helpModal').hidden = false; });
  $('btnHelpClose').addEventListener('click', () => { $('helpModal').hidden = true; });
  $('helpModal').addEventListener('click', (e) => { if (e.target.id === 'helpModal') $('helpModal').hidden = true; });

  $('lenCustom').addEventListener('change', (e) => {
    const v = parseFloat(String(e.target.value).replace(',', '.'));
    if (v >= 0.5 && v <= 120) { state.len = v; renderCutter(); }
  });

  // ------------------------------------------------------------ Drag & Drop
  let dragDepth = 0;
  window.addEventListener('dragenter', (e) => { e.preventDefault(); dragDepth++; document.body.classList.add('dragging'); });
  window.addEventListener('dragleave', () => { dragDepth = Math.max(0, dragDepth - 1); if (!dragDepth) document.body.classList.remove('dragging'); });
  window.addEventListener('dragover', (e) => e.preventDefault());
  window.addEventListener('drop', (e) => {
    e.preventDefault();
    dragDepth = 0;
    document.body.classList.remove('dragging');
    const paths = [...(e.dataTransfer.files || [])].map((f) => api.pathForFile(f)).filter(Boolean);
    addFiles(paths);
  });
  $('dropzone').addEventListener('click', async () => addFiles(await api.openFiles()));

  // ------------------------------------------------------------ Tastatur
  window.addEventListener('keydown', (e) => {
    if (!$('settingsModal').hidden) { if (e.key === 'Escape') $('btnSetCancel').click(); return; }
    const tag = (e.target.tagName || '').toLowerCase();
    if (tag === 'input' && e.target.type !== 'range' && e.target.type !== 'checkbox') return;
    if (tag === 'select') return;
    const k = e.key.toLowerCase();
    if (e.ctrlKey && k === 'z' && !e.shiftKey) { e.preventDefault(); undo(); return; }
    if (e.ctrlKey && (k === 'y' || (k === 'z' && e.shiftKey))) { e.preventDefault(); redo(); return; }
    if (e.ctrlKey && k === 's') { e.preventDefault(); saveProject(); return; }
    if (e.ctrlKey && k === 'o') { e.preventDefault(); openProject(); return; }
    if (e.ctrlKey || e.altKey) return;
    if (k === ' ') { e.preventDefault(); togglePlay(); return; }
    if (k === 'c') { e.preventDefault(); stopPlayAll(); addClipAt(video.currentTime || 0); return; }
    if (k === 'delete' || k === 'backspace') { if (state.selectedClipId) { e.preventDefault(); deleteClip(state.selectedClipId); } return; }
    if (k === 'escape') { $('helpModal').hidden = true; state.selectedClipId = null; renderAll(); return; }
    if (k === 'arrowleft' || k === 'arrowright') {
      if (tag === 'input') return;
      e.preventDefault();
      const step = (e.shiftKey ? 5 : 1) * (k === 'arrowleft' ? -1 : 1);
      video.currentTime = Math.max(0, (video.currentTime || 0) + step);
    }
  });

  window.addEventListener('resize', () => renderRuler());

  // ------------------------------------------------------------ Start
  (async function init() {
    renderAll();
    state.profiles = await api.getProfiles();
    const enc = await api.encoders();
    state.encoders = enc;
    const s = $('encStatus');
    if (!enc.ffmpegFound) {
      s.className = 'enc-status warn';
      s.textContent = 'FFmpeg startet nicht – Import und Export funktionieren nicht.';
      s.title = enc.versionError || '';
    } else if (!enc.ffprobeFound) {
      s.className = 'enc-status warn';
      s.textContent = 'FFprobe startet nicht – Dateien können nicht eingelesen werden.';
      s.title = enc.errors.ffprobe || '';
    } else if (enc.hevcNvenc) {
      s.className = 'enc-status ok';
      s.textContent = 'Nvidia-Grafikkarte erkannt (NVENC)';
    } else {
      s.className = 'enc-status warn';
      s.textContent = 'Keine Nvidia-Karte erkannt – Rendern über den Prozessor';
      s.title = enc.errors.hevc || '';
    }
    renderExport();
  })();

  // Für automatische Tests
  window.__videoApp = { state, addFiles, addClipAt, selectClip, undo, redo, setActiveView, exportPlan, openSettings };
})();
