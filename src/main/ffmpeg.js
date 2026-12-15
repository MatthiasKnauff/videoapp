'use strict';
/*
 * Alles, was mit FFmpeg/FFprobe zu tun hat: Dateien prüfen (auch die
 * Rohformate .insv und .osv), Proxys und Filmstreifen erzeugen, Stitching,
 * Farbumrechnung und Export. Läuft im Hauptprozess.
 */
const { spawn } = require('child_process');
const fs = require('fs');
const path = require('path');
const crypto = require('crypto');
const Rig = require('../shared/rig');
const Color = require('./color');
const Stitch = require('./stitch');

const IS_WIN = process.platform === 'win32';
const EXE = IS_WIN ? '.exe' : '';

let resourcesDir = null; // wird von main.js gesetzt (process.resourcesPath)

function setResourcesDir(dir) {
  resourcesDir = dir;
}

/** FFmpeg suchen: Umgebungsvariable → mitgeliefert → vendor-Ordner → PATH. */
function binary(name) {
  const env = process.env['VIDEOAPP_' + name.toUpperCase()];
  if (env) return env;
  const candidates = [];
  if (resourcesDir) candidates.push(path.join(resourcesDir, 'ffmpeg', name + EXE));
  candidates.push(path.join(__dirname, '..', '..', 'vendor', 'ffmpeg', name + EXE));
  for (const c of candidates) if (fs.existsSync(c)) return c;
  return name + EXE;
}

function run(bin, args, { onProgress, duration, signal } = {}) {
  return new Promise((resolve, reject) => {
    const p = spawn(binary(bin), args, { windowsHide: true });
    let err = '';
    let out = '';
    if (signal) signal.kill = () => { try { p.kill('SIGKILL'); } catch (_) { /* schon beendet */ } };
    p.stdout.on('data', (d) => {
      const s = d.toString();
      out += s;
      if (out.length > 4e6) out = out.slice(-2e6);
      if (onProgress && duration) {
        const m = s.match(/out_time_us=(\d+)/g);
        if (m) {
          const us = parseInt(m[m.length - 1].split('=')[1], 10);
          onProgress(Math.min(1, us / 1e6 / duration));
        }
      }
    });
    p.stderr.on('data', (d) => {
      err += d.toString();
      if (err.length > 200000) err = err.slice(-100000);
    });
    p.on('error', (e) => reject(new Error(`${bin} konnte nicht gestartet werden (${e.message}).`)));
    p.on('close', (code) => {
      if (signal && signal.cancelled) return reject(new Error('Abgebrochen'));
      if (code === 0) resolve({ out, err });
      else reject(new Error(`${bin} ist fehlgeschlagen (Code ${code}):\n` + err.trim().split('\n').slice(-12).join('\n')));
    });
  });
}

// ---------------------------------------------------------------- Encoder

let encoderCache = null;

/** Prüft durch einen echten Mini-Encode, ob die Nvidia-Encoder laufen. */
async function detectEncoders() {
  if (encoderCache) return encoderCache;
  const errors = {};
  const test = async (name, enc, extra = []) => {
    try {
      await run('ffmpeg', ['-hide_banner', '-loglevel', 'error', '-f', 'lavfi', '-i', 'color=c=black:s=320x240:d=0.2',
        ...extra, '-c:v', enc, '-frames:v', '3', '-f', 'null', '-']);
      return true;
    } catch (e) {
      errors[name] = e.message.split('\n').slice(-3).join(' ');
      return false;
    }
  };
  let version = '';
  let versionError = '';
  try {
    const r = await run('ffmpeg', ['-hide_banner', '-version']);
    version = r.out.split('\n')[0];
  } catch (e) {
    versionError = e.message;
  }
  const [hevcNv, h264Nv, hevcNv10] = version ? await Promise.all([
    test('hevc', 'hevc_nvenc'),
    test('h264', 'h264_nvenc'),
    test('hevc10', 'hevc_nvenc', ['-pix_fmt', 'p010le', '-profile:v', 'main10'])
  ]) : [false, false, false];
  let probeOk = false;
  try {
    await run('ffprobe', ['-hide_banner', '-version']);
    probeOk = true;
  } catch (e) {
    errors.ffprobe = e.message;
  }
  encoderCache = {
    hevcNvenc: hevcNv, h264Nvenc: h264Nv, hevcNvenc10: hevcNv10,
    version, ffmpegFound: !!version, ffprobeFound: probeOk, versionError, errors,
    ffmpegPath: binary('ffmpeg')
  };
  return encoderCache;
}

// ---------------------------------------------------------------- Prüfen

const PROXY_FILES = {
  '.lrv': 'Insta360-Vorschaudatei (.lrv) – bitte die zugehörige .insv-Datei verwenden.',
  '.lrf': 'DJI-Vorschaudatei (.lrf) – bitte die zugehörige Videodatei (.osv/.mp4) verwenden.'
};
const AUDIO_OK = /^(aac|alac|mp3|opus|vorbis|flac|ac3|eac3|pcm_.*)$/;
const VIDEO_OK = /^(hevc|h264|prores|av1|vp9|mpeg4|dnxhd)$/;

function parseRate(r) {
  if (!r || r === '0/0') return null;
  const [n, d] = r.split('/').map(Number);
  return d ? n / d : n;
}

/** Datei neben `file` mit anderer Endung suchen (Groß-/Kleinschreibung egal). */
function sibling(file, exts) {
  const dir = path.dirname(file);
  const base = path.basename(file, path.extname(file)).toLowerCase();
  let list = [];
  try { list = fs.readdirSync(dir); } catch (_) { return null; }
  for (const n of list) {
    const e = path.extname(n).toLowerCase();
    if (exts.includes(e) && path.basename(n, path.extname(n)).toLowerCase() === base) return path.join(dir, n);
  }
  return null;
}

/** DJI-Begleitdatei .SRT: Farbmodus der Aufnahme (D-Log M, HLG, normal). */
function readSrtColor(file) {
  const srt = sibling(file, ['.srt']);
  if (!srt) return null;
  try {
    const fd = fs.openSync(srt, 'r');
    const buf = Buffer.alloc(8192);
    const n = fs.readSync(fd, buf, 0, buf.length, 0);
    fs.closeSync(fd);
    const m = buf.slice(0, n).toString('utf8').match(/color_md:\s*([a-z_0-9]+)/i);
    if (!m) return null;
    const v = m[1].toLowerCase();
    if (v.includes('dlog')) return 'dlogm';
    if (v.includes('hlg')) return 'hlg';
    return 'sdr';
  } catch (_) {
    return null;
  }
}

/** Insta360 vor X4: zweites Objektiv als eigene Datei (_00_ ↔ _10_). */
function instaPartner(file) {
  const b = path.basename(file);
  const m = b.match(/^(VID_\d{8}_\d{6})_(00|10)_(\d+)\.insv$/i);
  if (!m) return null;
  const other = `${m[1]}_${m[2] === '00' ? '10' : '00'}_${m[3]}`;
  const dir = path.dirname(file);
  try {
    const hit = fs.readdirSync(dir).find((n) => n.toLowerCase() === (other + '.insv').toLowerCase());
    return hit ? { path: path.join(dir, hit), isSecond: m[2] === '10' } : null;
  } catch (_) {
    return null;
  }
}

async function ffprobeJson(file) {
  const r = await run('ffprobe', ['-v', 'error', '-print_format', 'json', '-show_streams', '-show_format', file]);
  return JSON.parse(r.out);
}

async function probe(file) {
  const ext = path.extname(file).toLowerCase();
  if (PROXY_FILES[ext]) return { ok: false, error: PROXY_FILES[ext] };
  let data;
  try {
    data = await ffprobeJson(file);
  } catch (e) {
    return { ok: false, error: 'Datei konnte nicht gelesen werden:\n' + e.message };
  }
  const streams = data.streams || [];
  const videos = streams.filter((s) => s.codec_type === 'video' && VIDEO_OK.test(s.codec_name || '') &&
    !(s.disposition && s.disposition.attached_pic) && (s.width || 0) >= 320);
  if (!videos.length) return { ok: false, error: 'Keine Videospur gefunden.' };
  const v = videos[0];
  const audios = streams.filter((s) => s.codec_type === 'audio');
  const audioIdx = audios.findIndex((s) => AUDIO_OK.test(s.codec_name || ''));
  const audio = audioIdx >= 0 ? audios[audioIdx] : null;
  const fmtTags = (data.format && data.format.tags) || {};
  const tagsText = JSON.stringify({ f: fmtTags, s: v.tags || {} });
  const side = (v.side_data_list || []).map((s) => (s.side_data_type || '').toLowerCase());
  const rot = (v.side_data_list || []).find((s) => typeof s.rotation === 'number');
  let w = v.width;
  let h = v.height;
  if (rot && Math.abs(rot.rotation) % 180 === 90) [w, h] = [h, w];

  // Art des Materials
  let kind = 'flat';
  let layout = null;
  let partner = null;
  const square = (s) => Math.abs(s.width - s.height) < 2;
  if (videos.length >= 2 && square(videos[0]) && square(videos[1]) && videos[0].width === videos[1].width) {
    kind = 'dualfisheye';
    layout = 'tracks';
  } else if (ext === '.insv' && square(v)) {
    const p = instaPartner(file);
    if (!p) return { ok: false, error: 'Zu dieser Insta360-Datei fehlt die Datei des zweiten Objektivs (…_00_… und …_10_… müssen im selben Ordner liegen).' };
    if (p.isSecond) return { ok: false, skip: true, error: 'Zweites Objektiv – wird zusammen mit der …_00_…-Datei geladen.' };
    kind = 'dualfisheye';
    layout = 'pair';
    partner = p.path;
  } else if (ext === '.insv' && Math.abs(w / h - 2) < 0.01) {
    kind = 'dualfisheye';
    layout = 'sbs';
  } else if (side.some((s) => s.includes('spherical')) || Math.abs(w / h - 2) < 0.01) {
    kind = 'equirect';
  }

  const trc = v.color_transfer || '';
  let colorAuto = trc === 'arib-std-b67' ? 'hlg' : trc === 'smpte2084' ? 'pq' : 'sdr';
  const srtColor = readSrtColor(file);
  if (srtColor) colorAuto = srtColor;
  const dovi = side.some((s) => s.includes('dovi'));
  const model = Rig.modelFrom(tagsText, path.basename(file));
  const t = tagsText.toLowerCase();
  const base = path.basename(file).toLowerCase();
  let source = 'Unbekannt';
  if (/iphone|"apple"|com\.apple\.quicktime\.make":"apple/.test(t)) source = 'iPhone';
  else if (t.includes('insta360') || ext === '.insv' || /^(vid|lrv)_\d{8}_/.test(base) || base.includes('insta360')) source = 'Insta360';
  else if (t.includes('dji') || ext === '.osv' || base.startsWith('dji_') || base.startsWith('cam_')) source = 'DJI';
  const appleModel = fmtTags['com.apple.quicktime.model'] || '';
  const duration = parseFloat(v.duration || (data.format && data.format.duration) || '0');
  if (!duration) return { ok: false, error: 'Die Länge des Videos konnte nicht bestimmt werden.' };
  return {
    ok: true,
    info: {
      duration,
      width: kind === 'dualfisheye' ? (layout === 'sbs' ? w : v.width * 2) : w,
      height: kind === 'dualfisheye' ? (layout === 'sbs' ? h : v.width) : h,
      lensSize: kind === 'dualfisheye' ? (layout === 'sbs' ? h : v.width) : null,
      codec: v.codec_name,
      pixFmt: v.pix_fmt,
      bitDepth: /10|12/.test(v.pix_fmt || '') ? 10 : 8,
      fps: parseRate(v.avg_frame_rate) || parseRate(v.r_frame_rate) || 30,
      kind,
      layout,
      partner,
      is360: kind !== 'flat',
      colorAuto,
      colorFromSrt: !!srtColor,
      dovi,
      model: source === 'iPhone' ? (appleModel || 'iPhone') : model,
      source,
      rotation: rot ? rot.rotation : 0,
      hasAudio: !!audio,
      audioIndex: audioIdx,
      audioChannels: audio ? audio.channels : 0,
      size: parseInt((data.format && data.format.size) || '0', 10)
    }
  };
}

// ---------------------------------------------------------------- Bausteine

/** Farbprofil der Quelle: Einstellung der Datei, sonst automatisch erkannt. */
function srcColor(m) {
  const c = m.color && m.color !== 'auto' ? m.color : m.info.colorAuto;
  if (c === 'lut' && !m.lut) return 'sdr';
  return c;
}

function cacheKey(file, extra) {
  const st = fs.statSync(file);
  return crypto.createHash('sha1').update(file + '|' + st.size + '|' + st.mtimeMs + '|' + (extra || '')).digest('hex').slice(0, 16);
}

const calCache = new Map();
/** Kalibrierung einer Datei (aus der Datei gelesen, im Speicher gemerkt). */
async function calibrationOf(m) {
  if (m.cal && m.cal.intr) return m.cal;
  if (!calCache.has(m.path)) calCache.set(m.path, await Stitch.fileCalibration(m.path, m.info, run));
  return calCache.get(m.path);
}

/** Kalibrierung + automatischer Abgleich (für den Hauptprozess-Aufruf "calibrate"). */
async function calibrate(m, opts = {}) {
  const r = await Stitch.calibrate(m, { run, bin: binary('ffmpeg') }, opts);
  calCache.set(m.path, r.cal);
  return r;
}

/**
 * Eingänge und Filter für ein Stück Video einer Datei.
 * Liefert { args, filters, out, … } – `out` ist das Pad mit dem fertigen Bild:
 * flaches Video unverändert; 360°-Rohdateien zusammengesetzt, entweder
 * equirektangular (eqW × eqH) oder – mit `view` – direkt als Bildausschnitt.
 *   opts: { start, dur, useHw, index, tag, eqW, eqH, preview, cacheDir, view }
 */
async function sourceGraph(m, opts) {
  const { start, dur, useHw, tag, preview, cacheDir } = opts;
  const idx = opts.index;
  const args = [];
  const filters = [];
  const seek = () => {
    const a = [];
    if (start != null) a.push('-ss', start.toFixed(3));
    if (dur != null) a.push('-t', dur.toFixed(3));
    return a;
  };
  const hw = () => (useHw ? ['-hwaccel', 'auto'] : []);
  const info = m.info;
  let audioPad = null;

  if (info.kind !== 'dualfisheye') {
    args.push(...hw(), ...seek(), '-i', m.path);
    if (info.hasAudio) audioPad = `${idx}:a:${info.audioIndex}`;
    const out = `${tag}v`;
    filters.push(`[${idx}:v:0]null[${out}]`);
    return { args, filters, out, audioPad, inputs: 1, colorSrc: srcColor(m) };
  }

  // --- 360°-Rohdatei: zwei Fischaugen mit Herstellerkalibrierung zusammensetzen
  const rig = Rig.normalize(m.rig || Rig.defaultProfile(info.model));
  const cal = await calibrationOf(m);
  const model = Stitch.buildModel(rig, cal, info.lensSize, m.adj || null);
  const colorSrc = srcColor(m);
  // Quelle je Spur (0/1) als Filter-Pad. Die Vorschau nutzt bewusst das Original
  // (verkleinert) statt .LRF/.lrv: nur so stimmen Farbe und Naht mit dem Export überein.
  const track = [`${tag}t0`, `${tag}t1`];
  let srcSize = info.lensSize;
  let used = 1;
  const shrink = preview ? Math.min(srcSize, 1024) : srcSize;
  const sc = shrink !== srcSize ? `,scale=${shrink}:${shrink}:flags=area` : '';
  if (info.layout === 'tracks') {
    args.push(...hw(), ...seek(), '-i', m.path);
    filters.push(`[${idx}:v:0]null${sc}[${track[0]}]`, `[${idx}:v:1]null${sc}[${track[1]}]`);
  } else if (info.layout === 'pair') {
    args.push(...hw(), ...seek(), '-i', m.path, ...hw(), ...seek(), '-i', info.partner);
    filters.push(`[${idx}:v:0]null${sc}[${track[0]}]`, `[${idx + 1}:v:0]null${sc}[${track[1]}]`);
    used = 2;
  } else {
    args.push(...hw(), ...seek(), '-i', m.path);
    filters.push(`[${idx}:v:0]split=2[${tag}h0][${tag}h1]`, `[${tag}h0]crop=iw/2:ih:0:0${sc}[${track[0]}]`, `[${tag}h1]crop=iw/2:ih:iw/2:0${sc}[${track[1]}]`);
  }
  srcSize = shrink;
  if (info.hasAudio) audioPad = `${idx}:a:${info.audioIndex}`;
  // Tabellen (statisch je Datei und Einstellung)
  const mdl = Stitch.scaleModel(model, srcSize / info.lensSize);
  const tdir = path.join(cacheDir, 'tabellen');
  const ua = Stitch.makeUndistortMaps(mdl, 0, srcSize, tdir);
  const ub = Stitch.makeUndistortMaps(mdl, 1, srcSize, tdir);
  const wmap = Stitch.makeWeightMap(mdl, tdir);
  const T = (dur != null ? dur : info.duration).toFixed(3);
  const mi = idx + used;
  for (const f of [ua.x, ua.y, ub.x, ub.y, wmap]) args.push('-loop', '1', '-t', T, '-i', f);
  const view = opts.view || null;
  const W = view ? view.w : opts.eqW;
  const H = view ? view.h : opts.eqH;
  const v360 = (which, fov) => {
    const a = Stitch.v360Params(mdl, which, view);
    const o = view ? `flat:h_fov=${view.hfov.toFixed(3)}:v_fov=${view.vfov.toFixed(3)}` : 'e';
    return `v360=input=fisheye:output=${o}:ih_fov=${fov.toFixed(3)}:iv_fov=${fov.toFixed(3)}` +
      `:yaw=${a.yaw.toFixed(4)}:pitch=${a.pitch.toFixed(4)}:roll=${a.roll.toFixed(4)}:w=${W}:h=${H}:interp=lanczos`;
  };
  const orient = (i) => Rig.orientFilter(rig.lenses[i]).concat(['format=yuv444p10le']).join(',');
  const gain = (mdl.gain && mdl.gain[1]) || 1;
  const out = `${tag}eq`;
  filters.push(
    `[${track[mdl.trackOf[0]]}]${orient(0)}[${tag}oa]`,
    `[${tag}oa][${mi}:v][${mi + 1}:v]remap[${tag}fa]`,
    `[${tag}fa]${v360(0, ua.fov)},format=yuva444p10le[${tag}va]`,
    `[${mi + 4}:v]${v360(0, ua.fov)},format=gray[${tag}wa]`,
    `[${tag}va][${tag}wa]alphamerge[${tag}am]`,
    `[${track[mdl.trackOf[1]]}]${orient(1)}[${tag}ob]`,
    `[${tag}ob][${mi + 2}:v][${mi + 3}:v]remap[${tag}fb]`,
    `[${tag}fb]${v360(1, ub.fov)},format=yuv444p10le` + (Math.abs(gain - 1) > 0.01 ? `,lutyuv=y='clip(val*${gain.toFixed(4)},minval,maxval)'` : '') + `[${tag}vb]`,
    `[${tag}vb][${tag}am]overlay=format=auto,format=yuv420p10le[${out}]`
  );
  return { args, filters, out, audioPad, inputs: used + 5, colorSrc, flat: !!view };
}

// ---------------------------------------------------------------- Proxys

/**
 * Kleine H.264-Arbeitskopie für flüssige Vorschau. 360°-Rohmaterial wird
 * dabei schon zusammengesetzt; die Vorschau zeigt also das echte Stitching.
 */
async function makeProxy(m, cacheDir, onProgress) {
  fs.mkdirSync(cacheDir, { recursive: true });
  const info = m.info;
  const settingsKey = JSON.stringify([info.kind, srcColor(m), m.lut || '', info.kind === 'dualfisheye' ? [Rig.key(m.rig || Rig.defaultProfile(info.model)), m.adj || null] : '', 'v4']);
  const key = cacheKey(m.path, settingsKey);
  const out = path.join(cacheDir, key + '.mp4');
  const strip = path.join(cacheDir, key + '-strip.jpg');
  if (fs.existsSync(out) && fs.existsSync(strip)) return { proxy: out, strip, cached: true };
  const enc = await detectEncoders();
  const tmp = out + '.tmp.mp4';
  const attempt = async (useHw) => {
    const g = await sourceGraph(m, { start: null, dur: null, useHw, index: 0, tag: 'p', preview: true, cacheDir, eqW: 2048, eqH: 1024 });
    const scale = info.kind === 'flat' ? 'scale=-2:720' : 'scale=2048:1024';
    const color = Color.chain(g.colorSrc, 'sdr', { model: info.model, cacheDir, lutFile: m.lut });
    const filters = g.filters.concat([`[${g.out}]${[scale].concat(color, ['format=yuv420p']).join(',')}[pv]`]);
    const venc = enc.h264Nvenc
      ? ['-c:v', 'h264_nvenc', '-preset', 'p3', '-cq', '28', '-g', '15']
      : ['-c:v', 'libx264', '-preset', 'veryfast', '-crf', '27', '-g', '15'];
    const args = ['-hide_banner', '-loglevel', 'error', '-y', ...g.args, '-filter_complex', filters.join(';'), '-map', '[pv]'];
    if (g.audioPad) args.push('-map', g.audioPad, '-c:a', 'aac', '-ac', '2', '-b:a', '128k');
    else args.push('-an');
    args.push(...venc, '-pix_fmt', 'yuv420p', '-shortest', '-movflags', '+faststart', '-progress', 'pipe:1', tmp);
    await run('ffmpeg', args, { onProgress, duration: info.duration });
  };
  try {
    await attempt(true);
  } catch (e) {
    // Hardware-Dekodierung kann bei manchen Dateien scheitern → ohne wiederholen.
    await attempt(false);
  }
  fs.renameSync(tmp, out);
  await makeStrip(out, info, strip);
  return { proxy: out, strip, cached: false };
}

/** Filmstreifen (30 Bilder nebeneinander) für die Zeitleiste. */
async function makeStrip(proxy, info, out) {
  const n = 30;
  const fps = n / Math.max(info.duration, 0.1);
  const tileW = info.is360 ? 192 : Math.round(96 * Math.min(3, info.width / info.height));
  await run('ffmpeg', ['-hide_banner', '-loglevel', 'error', '-y', '-i', proxy,
    '-vf', `fps=${fps.toFixed(6)},scale=${tileW}:96,tile=${n}x1`, '-frames:v', '1', '-q:v', '4', out]);
}

/**
 * Ein einzelnes zusammengesetztes Bild (für den Stitching-Dialog): immer aus
 * dem Original, damit die Naht genau beurteilt werden kann.
 */
async function stitchStill(m, time, cacheDir) {
  fs.mkdirSync(cacheDir, { recursive: true });
  const out = path.join(cacheDir, 'stitch-' + crypto.randomBytes(5).toString('hex') + '.jpg');
  const g = await sourceGraph(m, {
    start: Math.max(0, Math.min(time || 0, m.info.duration - 0.05)), dur: 0.1, useHw: false, index: 0, tag: 'x', preview: false, cacheDir, eqW: 2048, eqH: 1024
  });
  const color = Color.chain(g.colorSrc, 'sdr', { model: m.info.model, cacheDir, lutFile: m.lut });
  const filters = g.filters.concat([`[${g.out}]${color.concat(['format=yuvj420p']).join(',')}[o]`]);
  await run('ffmpeg', ['-hide_banner', '-loglevel', 'error', '-y', ...g.args, '-filter_complex', filters.join(';'),
    '-map', '[o]', '-frames:v', '1', '-q:v', '3', out]);
  // alte Standbilder aufräumen
  try {
    for (const f of fs.readdirSync(cacheDir)) {
      const p = path.join(cacheDir, f);
      if (f.startsWith('stitch-') && p !== out && Date.now() - fs.statSync(p).mtimeMs > 60000) fs.unlinkSync(p);
    }
  } catch (_) { /* egal */ }
  return out;
}

// ---------------------------------------------------------------- Export

function vfovFor(hfov, w, h) {
  const r = (hfov * Math.PI) / 180;
  return (2 * Math.atan(Math.tan(r / 2) * (h / w)) * 180) / Math.PI;
}

/**
 * Baut die FFmpeg-Argumente für den Export: alle Clips nacheinander in
 * ein flaches Video, 360°-Clips mit ihrer eigenen Blickrichtung, alle
 * Farbprofile umgerechnet ins Ziel (HLG, PQ oder SDR).
 */
async function buildExportArgs(job, enc, { useHw = true, cacheDir } = {}) {
  const { clips, media, output, width, height, codec, quality } = job;
  const target = job.target || 'sdr';
  const byId = {};
  media.forEach((m) => { byId[m.id] = m; });
  const fps = job.fps || byId[clips[0].mediaId].info.fps || 30;
  const args = ['-hide_banner', '-loglevel', 'error', '-y'];
  const filters = [];
  let index = 0;
  for (let i = 0; i < clips.length; i++) {
    const c = clips[i];
    const m = byId[c.mediaId];
    const dur = c.b - c.a;
    const hf = c.fov || 90;
    const view = m.info.kind === 'dualfisheye'
      ? { yaw: c.yaw || 0, pitch: c.pitch || 0, roll: c.roll || 0, hfov: hf, vfov: vfovFor(hf, width, height), w: width, h: height }
      : null;
    const g = await sourceGraph(m, { start: c.a, dur, useHw, index, tag: 'c' + i, preview: false, cacheDir, view });
    args.push(...g.args);
    index += g.inputs;
    filters.push(...g.filters);
    const v = [];
    if (g.flat) {
      v.push('null');
    } else if (m.info.is360) {
      v.push(`v360=input=e:output=flat:yaw=${(c.yaw || 0).toFixed(2)}:pitch=${(c.pitch || 0).toFixed(2)}:roll=${(c.roll || 0).toFixed(2)}` +
        `:h_fov=${hf.toFixed(2)}:v_fov=${vfovFor(hf, width, height).toFixed(2)}:w=${width}:h=${height}:interp=lanczos`);
    } else {
      v.push(`scale=${width}:${height}:force_original_aspect_ratio=decrease:flags=lanczos`,
        `pad=${width}:${height}:(ow-iw)/2:(oh-ih)/2`);
    }
    v.push(...Color.chain(g.colorSrc, target, { model: m.info.model, cacheDir, lutFile: m.lut }));
    v.push('setsar=1', `fps=${fps}`);
    filters.push(`[${g.out}]${v.join(',')}[v${i}]`);
    if (g.audioPad) {
      const pan = m.info.audioChannels > 2 ? 'pan=stereo|c0=c0|c1=c1,' : '';
      filters.push(`[${g.audioPad}]${pan}aresample=48000,aformat=sample_fmts=fltp:channel_layouts=stereo,apad,atrim=duration=${dur.toFixed(3)}[a${i}]`);
    } else {
      filters.push(`anullsrc=r=48000:cl=stereo,atrim=duration=${dur.toFixed(3)}[a${i}]`);
    }
  }
  const pads = clips.map((_, i) => `[v${i}][a${i}]`).join('');
  filters.push(`${pads}concat=n=${clips.length}:v=1:a=1[outv][outa]`);
  args.push('-filter_complex', filters.join(';'), '-map', '[outv]', '-map', '[outa]');

  const q = quality === 'hoch' ? 0 : 1;
  const hdr = target !== 'sdr';
  if (codec === 'h264') {
    if (enc.h264Nvenc) args.push('-c:v', 'h264_nvenc', '-preset', 'p5', '-rc', 'vbr', '-cq', String([19, 23][q]), '-b:v', '0');
    else args.push('-c:v', 'libx264', '-preset', 'medium', '-crf', String([18, 22][q]));
    args.push('-pix_fmt', 'yuv420p');
  } else {
    if (hdr ? enc.hevcNvenc10 : enc.hevcNvenc) {
      args.push('-c:v', 'hevc_nvenc', '-preset', 'p5', '-rc', 'vbr', '-cq', String([20, 25][q]), '-b:v', '0');
      if (hdr) args.push('-profile:v', 'main10', '-pix_fmt', 'p010le');
      else args.push('-pix_fmt', 'yuv420p');
    } else {
      const xp = ['log-level=error'];
      if (hdr) xp.push('hdr-opt=1', 'repeat-headers=1', target === 'pq' ? 'colorprim=bt2020:transfer=smpte2084:colormatrix=bt2020nc' : 'colorprim=bt2020:transfer=arib-std-b67:colormatrix=bt2020nc');
      args.push('-c:v', 'libx265', '-preset', 'medium', '-crf', String([20, 24][q]), '-x265-params', xp.join(':'));
      args.push('-pix_fmt', hdr ? 'yuv420p10le' : 'yuv420p');
    }
    args.push('-tag:v', 'hvc1');
  }
  if (target === 'hlg') args.push('-color_primaries', 'bt2020', '-color_trc', 'arib-std-b67', '-colorspace', 'bt2020nc');
  else if (target === 'pq') args.push('-color_primaries', 'bt2020', '-color_trc', 'smpte2084', '-colorspace', 'bt2020nc');
  else args.push('-color_primaries', 'bt709', '-color_trc', 'bt709', '-colorspace', 'bt709');
  args.push('-color_range', 'tv', '-c:a', 'aac', '-b:a', '256k', '-movflags', '+faststart', '-progress', 'pipe:1', output);
  return args;
}

async function exportVideo(job, cacheDir, onProgress, signal) {
  const enc = await detectEncoders();
  const duration = job.clips.reduce((s, c) => s + (c.b - c.a), 0);
  try {
    await run('ffmpeg', await buildExportArgs(job, enc, { useHw: true, cacheDir }), { onProgress, duration, signal });
  } catch (e) {
    if (signal && signal.cancelled) throw e;
    // Hardware-Dekodierung kann bei manchen Dateien scheitern → ohne wiederholen.
    await run('ffmpeg', await buildExportArgs(job, enc, { useHw: false, cacheDir }), { onProgress, duration, signal });
  }
  return { output: job.output, encoder: enc };
}

module.exports = {
  setResourcesDir, binary, detectEncoders, probe, makeProxy, stitchStill, buildExportArgs, exportVideo,
  vfovFor, run, srcColor, sourceGraph, calibrate
};
