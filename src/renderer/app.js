/* global Clips, Viewer360 */
(function () {
  'use strict';

  const api = window.api;
  const $ = (id) => document.getElementById(id);
  const fmt = Clips.fmt;
  const DEFAULT_VIEW = { yaw: 0, pitch: 0, fov: 90 };
  const LENS = [2, 3, 5, 10];

  // ------------------------------------------------------------ Zustand
  const state = {
    media: [],          // { id, path, name, status, error, info, proxy, strip, progress, view }
    clips: [],          // siehe shared/clips.js
    currentId: null,    // ausgewählte Datei
    selectedClipId: null,
    len: 3,
    zoom: 1,
    projectFile: null,
    dirty: false,
    encoders: null,
    playAll: null,      // { list, index } während "Alle Clips abspielen"
    exporting: null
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
  const num = (v, d = 1) => v.toFixed(d).replace('.', ',');
  function sizeLabel(info) {
    const w = info.width;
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

  // ------------------------------------------------------------ Import
  async function addFiles(paths) {
    const known = new Set(state.media.map((m) => m.path));
    const fresh = paths.filter((p) => p && !known.has(p));
    if (!fresh.length) return;
    for (const p of fresh) {
      const m = { id: newId('m'), path: p, name: baseName(p), status: 'probe', progress: 0, view: { ...DEFAULT_VIEW } };
      state.media.push(m);
      if (!state.currentId) state.currentId = m.id;
    }
    state.dirty = true;
    renderAll();
    for (const p of fresh) {
      const m = state.media.find((x) => x.path === p);
      if (!m) continue;
      const r = await api.probe(p);
      if (!r.ok) {
        m.status = 'error';
        m.error = r.error;
      } else {
        m.info = r.info;
        m.status = 'proxy';
      }
      renderMedia();
      if (m.id === state.currentId) selectMedia(m.id);
    }
    pumpProxyQueue();
  }

  let proxyBusy = false;
  async function pumpProxyQueue() {
    if (proxyBusy) return;
    const m = state.media.find((x) => x.status === 'proxy');
    if (!m) return;
    proxyBusy = true;
    const r = await api.proxy({ file: m.path, info: m.info, mediaId: m.id });
    proxyBusy = false;
    if (!media(m.id)) { pumpProxyQueue(); return; }
    if (r.ok) {
      m.proxy = r.proxy;
      m.strip = r.strip;
      m.status = 'ready';
    } else {
      m.status = 'noproxy';
      m.error = 'Vorschau konnte nicht erstellt werden. Export funktioniert trotzdem.\n' + r.error;
    }
    renderMedia();
    if (m.id === state.currentId) selectMedia(m.id, { keepTime: true });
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

  function toggleKind(id) {
    const m = media(id);
    if (!m || !m.info) return;
    m.info.is360 = !m.info.is360;
    // Proxy passt nicht mehr zum Seitenverhältnis → neu erstellen nicht nötig,
    // die Vorschau rechnet nur anders. Clips bekommen/verlieren die Blickrichtung.
    state.clips = state.clips.map((c) => (c.mediaId === id
      ? { ...c, yaw: m.info.is360 ? 0 : null, pitch: m.info.is360 ? 0 : null, fov: m.info.is360 ? 90 : null }
      : c));
    state.dirty = true;
    toast(m.info.is360 ? `„${m.name}“ wird jetzt als 360°-Video behandelt.` : `„${m.name}“ wird jetzt als flaches Video behandelt.`);
    renderAll();
    if (id === state.currentId) selectMedia(id, { keepTime: true });
  }

  // ------------------------------------------------------------ Auswahl
  function selectMedia(id, { keepTime = false, time = null } = {}) {
    const m = media(id);
    state.currentId = id || null;
    const t = keepTime ? video.currentTime : time;
    if (!m || !m.proxy) {
      video.removeAttribute('src');
      video.load();
    } else {
      const url = api.fileUrl(m.proxy);
      if (video.dataset.src !== url) {
        video.dataset.src = url;
        video.src = url;
        if (t != null) video.addEventListener('loadedmetadata', () => { video.currentTime = t; }, { once: true });
      } else if (t != null) {
        video.currentTime = t;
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
  /** Welche Blickrichtung wird gerade gezeigt bzw. bearbeitet? */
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
    if (t.kind === 'clip') return { yaw: t.clip.yaw ?? 0, pitch: t.clip.pitch ?? 0, fov: t.clip.fov ?? 90 };
    return t.media.view;
  }
  let viewSnapshotTaken = false;
  function setActiveView(v, { commit = false } = {}) {
    const t = activeViewTarget();
    if (!t) return;
    const norm = (y) => ((((y + 180) % 360) + 360) % 360) - 180;
    const nv = {
      yaw: norm(v.yaw),
      pitch: Math.max(-89, Math.min(89, v.pitch)),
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

  // Ziehen im Bild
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
      setActiveView({
        yaw: drag.v.yaw - (e.clientX - drag.x) * perPx,
        pitch: drag.v.pitch + (e.clientY - drag.y) * perPx,
        fov: drag.v.fov
      });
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

  for (const [id, key] of [['rngYaw', 'yaw'], ['rngPitch', 'pitch'], ['rngFov', 'fov']]) {
    $(id).addEventListener('input', (e) => setActiveView({ ...activeView(), [key]: parseFloat(e.target.value) }));
    $(id).addEventListener('change', () => { viewSnapshotTaken = false; });
  }
  $('btnResetView').addEventListener('click', () => setActiveView({ ...DEFAULT_VIEW }, { commit: true }));

  // ------------------------------------------------------------ Clips setzen
  function addClipAt(t) {
    const m = current();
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

  function timeAt(clientX) {
    const m = current();
    if (!m || !m.info) return 0;
    const r = strip.getBoundingClientRect();
    const f = Math.min(1, Math.max(0, (clientX - r.left) / r.width));
    return f * m.info.duration;
  }

  strip.addEventListener('pointerdown', (e) => {
    if (e.button !== 0) return;
    const m = current();
    if (!m || !m.info) return;
    const target = e.target;
    // Randgriff ziehen
    if (target.classList.contains('h')) {
      e.preventDefault();
      const id = target.closest('.clipmark').dataset.cid;
      const edge = target.classList.contains('l') ? 'a' : 'b';
      snapshot();
      state.selectedClipId = id;
      strip.setPointerCapture(e.pointerId);
      const move = (ev) => {
        state.clips = Clips.moveEdge(state.clips, id, edge, timeAt(ev.clientX), m.info.duration);
        const c = state.clips.find((x) => x.id === id);
        if (c) video.currentTime = edge === 'a' ? c.a : c.b;
        renderStripMarks();
        renderClipList();
      };
      const up = () => {
        strip.removeEventListener('pointermove', move);
        strip.removeEventListener('pointerup', up);
        strip.removeEventListener('pointercancel', up);
        const before = state.clips.length;
        state.clips = Clips.mergeOverlaps(state.clips, m.id, id);
        if (state.clips.length < before) toast('Überlappende Clips wurden zusammengefügt.', 2000);
        if (!selectedClip()) state.selectedClipId = state.clips.find((c) => c.mediaId === m.id) ? state.selectedClipId : null;
        renderAll();
      };
      strip.addEventListener('pointermove', move);
      strip.addEventListener('pointerup', up);
      strip.addEventListener('pointercancel', up);
      return;
    }
    // Klick auf vorhandenen Clip → auswählen
    const mark = target.closest('.clipmark');
    if (mark) {
      selectClip(mark.dataset.cid);
      return;
    }
    // Klick ins Footage → neuer Clip
    const t = timeAt(e.clientX);
    stopPlayAll();
    video.currentTime = t;
    addClipAt(t);
  });

  // Lineal: Abspielposition setzen, ohne Clip
  ruler.addEventListener('pointerdown', (e) => {
    const m = current();
    if (!m || !m.info) return;
    ruler.setPointerCapture(e.pointerId);
    const seek = (ev) => { video.currentTime = timeAt(ev.clientX); renderPlayhead(); };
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

  // ------------------------------------------------------------ Abspielen
  function togglePlay() {
    if (state.playAll) { stopPlayAll(); return; }
    if (!video.src) return;
    if (video.paused) video.play(); else video.pause();
  }

  function startPlayAll() {
    const list = orderedClips().filter((c) => { const m = media(c.mediaId); return m && m.proxy; }).map((c) => ({ ...c }));
    if (!list.length) { toast('Noch keine Clips mit fertiger Vorschau vorhanden.'); return; }
    state.playAll = { list, index: -1 };
    nextPlayAll();
  }
  function nextPlayAll() {
    const pa = state.playAll;
    if (!pa) return;
    pa.index++;
    if (pa.index >= pa.list.length) { stopPlayAll(); return; }
    const c = pa.list[pa.index];
    state.selectedClipId = c.id;
    const go = () => { video.currentTime = c.a; video.play(); };
    if (c.mediaId !== state.currentId) {
      selectMedia(c.mediaId);
      video.addEventListener('loadeddata', go, { once: true });
    } else {
      go();
    }
    renderAll();
  }
  function stopPlayAll() {
    if (!state.playAll) return;
    state.playAll = null;
    video.pause();
    renderAll();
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
  video.addEventListener('ended', () => { if (state.playAll) nextPlayAll(); renderTransport(); });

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
      const thumb = el('div', { class: 'thumb', style: m.strip ? `background-image:url("${api.fileUrl(m.strip)}")` : '' },
        i ? el('b', null, i.is360 ? '360°' : 'flach') : null);
      const body = el('div', { class: 'body' }, el('div', { class: 'name', title: m.path }, m.name));
      if (m.status === 'error') {
        body.append(el('div', { class: 'err' }, m.error));
      } else if (!i) {
        body.append(el('div', { class: 'meta' }, 'Wird geprüft …'));
      } else {
        body.append(el('div', { class: 'meta' }, `${sizeLabel(i)} · ${fmt(i.duration, 0)} · ${num(i.fps, 0)} fps`));
        const badges = el('div', { class: 'badges' },
          el('span', { class: 'badge src' }, i.source),
          el('span', {
            class: 'badge kind',
            title: 'Klicken, falls die Erkennung falsch ist: zwischen 360° und flach umschalten',
            onclick: (e) => { e.stopPropagation(); toggleKind(m.id); }
          }, i.is360 ? '360°' : 'flach'),
          i.hdr ? el('span', { class: 'badge hdr' }, i.hdr === 'HLG' ? 'HDR · HLG' : 'HDR10') : null,
          i.dovi ? el('span', { class: 'badge hdr' }, 'Dolby Vision') : null,
          el('span', { class: 'badge' }, n === 1 ? '1 Clip' : n + ' Clips'));
        body.append(badges);
        if (m.status === 'proxy') {
          body.append(el('div', { class: 'meta' }, 'Arbeitskopie wird erstellt …'),
            el('div', { class: 'mini-progress' }, el('div', { style: `width:${Math.round((m.progress || 0) * 100)}%` })));
        }
        if (m.status === 'noproxy') body.append(el('div', { class: 'err', title: m.error }, 'Keine Vorschau möglich'));
      }
      const remove = el('button', {
        type: 'button', class: 'remove', 'aria-label': 'Datei entfernen', title: 'Aus dem Projekt entfernen',
        onclick: (e) => { e.stopPropagation(); removeMedia(m.id); }
      }, '✕');
      return el('div', {
        class: 'media' + (m.id === state.currentId ? ' active' : '') + (m.status === 'error' ? ' error' : ''),
        'data-mid': m.id,
        role: 'button',
        tabindex: '0',
        onclick: () => { if (m.status !== 'error') { stopPlayAll(); selectMedia(m.id); } }
      }, thumb, body, remove);
    }));
  }

  function renderPreviewInfo() {
    const m = current();
    const empty = $('previewEmpty');
    const is360 = !!(m && m.info && m.info.is360);
    viewer.active = is360 && !!(m && m.proxy) && !!viewer.gl;
    canvas.style.display = viewer.active ? 'block' : 'none';
    // Ohne WebGL zeigt die Vorschau das Rundumbild unverändert.
    video.style.visibility = m && m.proxy && (!is360 || !viewer.gl) ? 'visible' : 'hidden';
    let text = '';
    if (!m) text = 'Zieh Videos links hinein, um zu beginnen.';
    else if (m.status === 'probe') text = 'Datei wird geprüft …';
    else if (m.status === 'proxy') text = `Arbeitskopie für die Vorschau wird erstellt … ${Math.round((m.progress || 0) * 100)} %\nDu kannst schon in den Filmstreifen klicken.`;
    else if (m.status === 'noproxy') text = 'Für diese Datei gibt es keine Vorschau – Clips setzen und Exportieren geht trotzdem.';
    else if (m.status === 'error') text = m.error;
    empty.style.display = text ? 'flex' : 'none';
    $('previewEmptyText').textContent = text;
    $('previewEmptyText').style.whiteSpace = 'pre-line';
    $('pvHint').style.display = viewer.active ? '' : 'none';
    if (state.playAll) {
      $('pvLeft').textContent = `Alle Clips · Clip ${state.playAll.index + 1} von ${state.playAll.list.length}`;
    } else {
      $('pvLeft').textContent = m ? m.name : '';
    }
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
    $('outYaw').textContent = deg(v.yaw);
    $('outPitch').textContent = deg(v.pitch);
    $('outFov').textContent = deg(v.fov);
    const nr = t.kind === 'clip' ? clipNumber(t.clip.id) : null;
    $('viewTarget').textContent = t.kind === 'clip' ? `Blickrichtung gilt für Clip ${nr}` : 'Freie Ansicht – gilt für neue Clips';
    $('pvRight').textContent = `360° → flach · Sichtfeld ${deg(v.fov)}`;
  }

  function clipNumber(id) {
    const i = orderedClips().findIndex((c) => c.id === id);
    return i < 0 ? '–' : i + 1;
  }

  function renderCutter() {
    // Längenknöpfe
    $('lenButtons').replaceChildren(...LENS.map((v) => el('button', {
      type: 'button', class: 'btn' + (state.len === v ? ' on' : ''),
      onclick: () => { state.len = v; $('lenCustom').value = ''; renderCutter(); }
    }, v + ' s')));
    if (!LENS.includes(state.len)) $('lenCustom').value = String(state.len);
    const m = current();
    $('curName').textContent = m ? m.name : 'Keine Datei ausgewählt';
    $('curDur').textContent = m && m.info ? 'Länge ' + fmt(m.info.duration) : '';
    strip.classList.toggle('empty', !(m && m.strip));
    strip.style.backgroundImage = m && m.strip ? `url("${api.fileUrl(m.strip)}")` : '';
    renderRuler();
    renderStripMarks();
  }

  function renderRuler() {
    const m = current();
    if (!m || !m.info) { ruler.replaceChildren(); return; }
    const d = m.info.duration;
    const width = scroller.clientWidth * state.zoom || 800;
    const steps = [0.5, 1, 2, 5, 10, 15, 30, 60, 120, 300, 600, 900, 1800, 3600];
    const step = steps.find((s) => (s / d) * width >= 90) || 3600;
    const ticks = [];
    for (let t = 0; t <= d + 1e-6; t += step) {
      ticks.push(el('div', { class: 'tick', style: `left:${(t / d) * 100}%` }, fmt(t, step < 1 ? 1 : 0)));
      const minor = t + step / 2;
      if (minor < d) ticks.push(el('div', { class: 'tick minor', style: `left:${(minor / d) * 100}%` }));
    }
    ruler.replaceChildren(...ticks);
  }

  function renderStripMarks() {
    const m = current();
    strip.querySelectorAll('.clipmark').forEach((x) => x.remove());
    if (!m || !m.info) return;
    const d = m.info.duration;
    for (const c of state.clips.filter((x) => x.mediaId === m.id)) {
      const mark = el('div', {
        class: 'clipmark' + (c.id === state.selectedClipId ? ' sel' : ''),
        'data-cid': c.id,
        style: `left:${(c.a / d) * 100}%;width:${((c.b - c.a) / d) * 100}%`,
        title: `Clip ${clipNumber(c.id)}: ${fmt(c.a)} – ${fmt(c.b)}`
      },
      el('span', { class: 'nr' }, clipNumber(c.id)),
      el('div', { class: 'h l', title: 'Anfang ziehen' }),
      el('div', { class: 'h r', title: 'Ende ziehen' }));
      strip.append(mark);
    }
  }

  function renderPlayhead() {
    const m = current();
    const ph = $('playhead');
    if (!m || !m.info || !video.src) { ph.style.display = 'none'; $('timeLabel').textContent = '00:00,0 / 00:00,0'; return; }
    ph.style.display = '';
    const t = video.currentTime || 0;
    ph.style.left = (t / m.info.duration) * 100 + '%';
    $('timeLabel').textContent = `${fmt(t)} / ${fmt(m.info.duration)}`;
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
        ? `Blick: Schwenk ${deg(c.yaw ?? 0)}, Neigung ${deg(c.pitch ?? 0)}, Sichtfeld ${deg(c.fov ?? 90)}`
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

  // ------------------------------------------------------------ Export
  function exportPlan() {
    const list = orderedClips();
    const ms = [...new Set(list.map((c) => c.mediaId))].map(media).filter(Boolean);
    const hdrs = [...new Set(ms.map((m) => (m.info ? m.info.hdr : null)))];
    const allHdrSame = ms.length > 0 && hdrs.length === 1 && hdrs[0];
    return { list, ms, allHdrSame, transfer: allHdrSame === 'PQ' ? 'smpte2084' : 'arib-std-b67' };
  }

  function renderExport() {
    const plan = exportPlan();
    const sel = $('selFormat');
    const hdrOpt = sel.querySelector('option[value="hevc-hdr"]');
    hdrOpt.disabled = !plan.allHdrSame;
    if (sel.value === 'hevc-hdr' && !plan.allHdrSame) sel.value = 'hevc-sdr';
    const warn = $('hdrWarn');
    const anyHdr = plan.ms.some((m) => m.info && m.info.hdr);
    if (anyHdr && !plan.allHdrSame) {
      warn.hidden = false;
      warn.textContent = 'Die Clips mischen HDR und SDR (oder HLG und HDR10). Exportiert wird deshalb in SDR, HDR-Clips werden dabei angepasst (Tonemapping).';
    } else if (sel.value !== 'hevc-hdr' && anyHdr) {
      warn.hidden = false;
      warn.textContent = 'HDR-Clips werden für SDR angepasst (Tonemapping).';
    } else {
      warn.hidden = true;
    }
    const enc = state.encoders;
    if (enc) {
      const hevc = sel.value === 'h264-sdr' ? enc.h264Nvenc : sel.value === 'hevc-hdr' ? enc.hevcNvenc10 : enc.hevcNvenc;
      $('encLine').textContent = hevc
        ? 'Rendern über die Nvidia-Grafikkarte (NVENC)'
        : 'Rendern über den Prozessor (keine Nvidia-Karte erkannt – dauert länger)';
    }
    $('btnExport').disabled = !plan.list.length || !!state.exporting || !(enc && enc.ffmpegFound);
  }
  $('selFormat').addEventListener('change', renderExport);

  async function doExport() {
    const plan = exportPlan();
    if (!plan.list.length) return;
    const missing = plan.ms.filter((m) => !m.info);
    if (missing.length) { toast('Es werden noch Dateien geprüft – bitte kurz warten.'); return; }
    const first = plan.ms[0];
    const suggested = (first ? first.path.replace(/[\\/][^\\/]*$/, '') : '') + (first && first.path.includes('\\') ? '\\' : '/') + 'Schnitt.mp4';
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
      codec: fmtSel.startsWith('h264') ? 'h264' : 'hevc',
      mode: fmtSel === 'hevc-hdr' ? 'hdr' : 'sdr',
      transfer: plan.transfer,
      quality: $('selQuality').value,
      fps: first.info.fps,
      clips: plan.list.map((c) => ({ mediaId: c.mediaId, a: c.a, b: c.b, yaw: c.yaw, pitch: c.pitch, fov: c.fov })),
      media: plan.ms.map((m) => ({ id: m.id, path: m.path, info: m.info }))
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
      version: 1,
      len: state.len,
      media: state.media.map((m) => ({ id: m.id, path: m.path, view: m.view, is360: m.info ? m.info.is360 : null })),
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
    const missing = [];
    for (const pm of d.media || []) {
      const exists = await api.fileExists(pm.path);
      const m = { id: pm.id, path: pm.path, name: baseName(pm.path), status: exists ? 'probe' : 'error', progress: 0, view: pm.view || { ...DEFAULT_VIEW }, forced360: pm.is360 };
      if (!exists) { m.error = 'Datei nicht gefunden: ' + pm.path; missing.push(m.name); }
      state.media.push(m);
    }
    for (const m of state.media) {
      const n = parseInt(String(m.id).replace(/\D/g, ''), 10);
      if (n >= nextId) nextId = n + 1;
    }
    state.clips = (d.clips || []).filter((c) => media(c.mediaId));
    for (const c of state.clips) {
      const n = parseInt(String(c.id).replace(/\D/g, ''), 10);
      if (n >= nextId) nextId = n + 1;
    }
    state.projectFile = r.file;
    state.dirty = false;
    state.currentId = (state.media.find((m) => m.status !== 'error') || {}).id || null;
    renderAll();
    for (const m of state.media) {
      if (m.status === 'error') continue;
      const pr = await api.probe(m.path);
      if (!pr.ok) { m.status = 'error'; m.error = pr.error; continue; }
      m.info = pr.info;
      if (typeof m.forced360 === 'boolean') m.info.is360 = m.forced360;
      m.status = 'proxy';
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

  // ------------------------------------------------------------ Clip-Länge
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
    const enc = await api.encoders();
    state.encoders = enc;
    const s = $('encStatus');
    if (!enc.ffmpegFound) {
      s.className = 'enc-status warn';
      s.textContent = 'FFmpeg nicht gefunden – Import und Export funktionieren nicht.';
    } else if (enc.hevcNvenc) {
      s.className = 'enc-status ok';
      s.textContent = 'Nvidia-Grafikkarte erkannt (NVENC)';
    } else {
      s.className = 'enc-status warn';
      s.textContent = 'Keine Nvidia-Karte erkannt – Rendern über den Prozessor';
    }
    renderExport();
  })();

  // Für automatische Tests
  window.__videoApp = { state, addFiles, addClipAt, selectClip, undo, redo, setActiveView, exportPlan };
})();
