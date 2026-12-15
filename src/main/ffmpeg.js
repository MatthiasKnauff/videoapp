'use strict';
/*
 * Alles, was mit FFmpeg/FFprobe zu tun hat: Dateien prüfen, Proxys und
 * Filmstreifen erzeugen, Clips exportieren. Läuft im Hauptprozess.
 */
const { spawn } = require('child_process');
const fs = require('fs');
const path = require('path');
const crypto = require('crypto');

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

function run(bin, args, { onStderr, onProgress, duration, signal } = {}) {
  return new Promise((resolve, reject) => {
    const p = spawn(binary(bin), args, { windowsHide: true });
    let err = '';
    let out = '';
    if (signal) signal.kill = () => { try { p.kill('SIGKILL'); } catch (_) { /* schon beendet */ } };
    p.stdout.on('data', (d) => {
      const s = d.toString();
      out += s;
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
      if (onStderr) onStderr(d.toString());
    });
    p.on('error', (e) => reject(new Error(`${bin} konnte nicht gestartet werden (${e.message}).`)));
    p.on('close', (code) => {
      if (signal && signal.cancelled) return reject(new Error('Abgebrochen'));
      if (code === 0) resolve({ out, err });
      else reject(new Error(`${bin} ist fehlgeschlagen (Code ${code}):\n` + err.split('\n').slice(-12).join('\n')));
    });
  });
}

// ---------------------------------------------------------------- Encoder

let encoderCache = null;

/** Prüft durch einen echten Mini-Encode, ob die Nvidia-Encoder laufen. */
async function detectEncoders() {
  if (encoderCache) return encoderCache;
  const test = async (enc, extra = []) => {
    try {
      await run('ffmpeg', ['-hide_banner', '-loglevel', 'error', '-f', 'lavfi', '-i', 'color=c=black:s=256x256:d=0.2',
        ...extra, '-c:v', enc, '-frames:v', '3', '-f', 'null', '-']);
      return true;
    } catch (_) {
      return false;
    }
  };
  const [hevcNv, h264Nv, hevcNv10] = await Promise.all([
    test('hevc_nvenc'),
    test('h264_nvenc'),
    test('hevc_nvenc', ['-pix_fmt', 'p010le', '-profile:v', 'main10'])
  ]);
  let version = '';
  try {
    const r = await run('ffmpeg', ['-hide_banner', '-version']);
    version = r.out.split('\n')[0];
  } catch (e) {
    version = '';
  }
  encoderCache = { hevcNvenc: hevcNv, h264Nvenc: h264Nv, hevcNvenc10: hevcNv10, version, ffmpegFound: !!version };
  return encoderCache;
}

// ---------------------------------------------------------------- Prüfen

const RAW_FORMATS = {
  '.insv': 'Insta360-Rohdatei (.insv). Bitte zuerst in Insta360 Studio als 360°-MP4 exportieren.',
  '.osv': 'DJI-360°-Rohdatei (.osv). Bitte zuerst in DJI Studio als 360°-MP4 exportieren.',
  '.lrv': 'Insta360-Vorschaudatei (.lrv) – bitte die eigentliche Videodatei verwenden.',
  '.lrf': 'DJI-Vorschaudatei (.lrf) – bitte die eigentliche Videodatei verwenden.'
};

function parseRate(r) {
  if (!r || r === '0/0') return null;
  const [n, d] = r.split('/').map(Number);
  return d ? n / d : n;
}

async function probe(file) {
  const ext = path.extname(file).toLowerCase();
  if (RAW_FORMATS[ext]) return { ok: false, error: RAW_FORMATS[ext] };
  let data;
  try {
    const r = await run('ffprobe', ['-v', 'error', '-print_format', 'json', '-show_streams', '-show_format', file]);
    data = JSON.parse(r.out);
  } catch (e) {
    // Die echte Meldung von FFprobe mitgeben – sonst ist die Ursache nicht erkennbar.
    return { ok: false, error: 'Datei konnte nicht gelesen werden:\n' + e.message };
  }
  const v = (data.streams || []).find((s) => s.codec_type === 'video' && !(s.disposition && s.disposition.attached_pic));
  if (!v) return { ok: false, error: 'Keine Videospur gefunden.' };
  const audio = (data.streams || []).find((s) => s.codec_type === 'audio');
  const side = (v.side_data_list || []).map((s) => (s.side_data_type || '').toLowerCase());
  const spherical = side.some((s) => s.includes('spherical'));
  // Gedrehte Aufnahmen (Hochformat) berücksichtigen
  const rot = (v.side_data_list || []).find((s) => typeof s.rotation === 'number');
  let w = v.width;
  let h = v.height;
  if (rot && Math.abs(rot.rotation) % 180 === 90) [w, h] = [h, w];
  const ratio = w / h;
  const is360 = spherical || Math.abs(ratio - 2) < 0.01;
  const trc = v.color_transfer || '';
  const hdr = trc === 'arib-std-b67' ? 'HLG' : trc === 'smpte2084' ? 'PQ' : null;
  const dovi = side.some((s) => s.includes('dovi'));
  const tags = JSON.stringify({ f: (data.format && data.format.tags) || {}, s: v.tags || {} }).toLowerCase();
  const base = path.basename(file).toLowerCase();
  let source = 'Unbekannt';
  if (tags.includes('insta360') || /^(vid|lrv)_\d{8}_/.test(base) || base.includes('insta360')) source = 'Insta360';
  else if (tags.includes('dji') || base.startsWith('dji_') || base.includes('dji')) source = 'DJI';
  const duration = parseFloat((data.format && data.format.duration) || v.duration || '0');
  if (!duration) return { ok: false, error: 'Die Länge des Videos konnte nicht bestimmt werden.' };
  return {
    ok: true,
    info: {
      duration,
      width: w,
      height: h,
      codec: v.codec_name,
      pixFmt: v.pix_fmt,
      bitDepth: /10|12/.test(v.pix_fmt || '') ? 10 : 8,
      fps: parseRate(v.avg_frame_rate) || parseRate(v.r_frame_rate) || 30,
      is360,
      spherical,
      hdr,
      dovi,
      source,
      hasAudio: !!audio,
      audioChannels: audio ? audio.channels : 0,
      size: parseInt((data.format && data.format.size) || '0', 10)
    }
  };
}

// ---------------------------------------------------------------- Proxys

function cacheKey(file) {
  const st = fs.statSync(file);
  return crypto.createHash('sha1').update(file + '|' + st.size + '|' + st.mtimeMs).digest('hex').slice(0, 16);
}

/** HDR → SDR (für Vorschau und SDR-Export). */
function tonemapChain() {
  return 'zscale=t=linear:npl=100,format=gbrpf32le,zscale=p=bt709,tonemap=hable:desat=0,zscale=t=bt709:m=bt709:r=tv,format=yuv420p';
}

/**
 * Kleine H.264-Arbeitskopie für flüssige Vorschau (Chromium spielt H.264
 * immer ab, HEVC 10 Bit nicht zuverlässig).
 */
async function makeProxy(file, info, cacheDir, onProgress) {
  fs.mkdirSync(cacheDir, { recursive: true });
  const key = cacheKey(file);
  const out = path.join(cacheDir, key + '.mp4');
  const strip = path.join(cacheDir, key + '-strip.jpg');
  if (fs.existsSync(out) && fs.existsSync(strip)) return { proxy: out, strip, cached: true };
  const enc = await detectEncoders();
  const scale = info.is360 ? 'scale=2048:1024' : 'scale=-2:720';
  const tmp = out + '.tmp.mp4';
  const attempt = async (useHw, useTonemap) => {
    // Erst verkleinern, dann Tonemapping – bei 8K-Material deutlich schneller.
    const vf = [scale];
    if (info.hdr && useTonemap) vf.push(tonemapChain());
    vf.push('format=yuv420p');
    const venc = enc.h264Nvenc
      ? ['-c:v', 'h264_nvenc', '-preset', 'p3', '-cq', '28', '-g', '15']
      : ['-c:v', 'libx264', '-preset', 'veryfast', '-crf', '27', '-g', '15'];
    const args = ['-hide_banner', '-loglevel', 'error', '-y'];
    if (useHw) args.push('-hwaccel', 'auto');
    args.push('-i', file, '-vf', vf.join(','), ...venc, '-pix_fmt', 'yuv420p');
    if (info.hasAudio) args.push('-c:a', 'aac', '-ac', '2', '-b:a', '128k');
    else args.push('-an');
    args.push('-movflags', '+faststart', '-progress', 'pipe:1', tmp);
    await run('ffmpeg', args, { onProgress, duration: info.duration });
  };
  // Erst mit Hardware-Dekodierung und Tonemapping, sonst schrittweise einfacher.
  const tries = [[true, true], [false, true], [false, false]];
  let lastErr;
  for (const [hw, tm] of tries) {
    try {
      await attempt(hw, tm);
      lastErr = null;
      break;
    } catch (e) {
      lastErr = e;
    }
  }
  if (lastErr) throw lastErr;
  fs.renameSync(tmp, out);
  await makeStrip(out, info, strip);
  return { proxy: out, strip, cached: false };
}

/** Filmstreifen (30 Bilder nebeneinander) für die Zeitleiste. */
async function makeStrip(proxy, info, out) {
  const n = 30;
  const fps = n / Math.max(info.duration, 0.1);
  const tileW = info.is360 ? 192 : Math.round(96 * (info.width / info.height));
  await run('ffmpeg', ['-hide_banner', '-loglevel', 'error', '-y', '-i', proxy,
    '-vf', `fps=${fps.toFixed(6)},scale=${tileW}:96,tile=${n}x1`, '-frames:v', '1', '-q:v', '4', out]);
}

// ---------------------------------------------------------------- Export

function vfovFor(hfov, w, h) {
  const r = (hfov * Math.PI) / 180;
  return (2 * Math.atan(Math.tan(r / 2) * (h / w)) * 180) / Math.PI;
}

/**
 * Baut die FFmpeg-Argumente für den Export: alle Clips nacheinander in
 * ein flaches Video, 360°-Clips mit ihrer eigenen Blickrichtung.
 */
function buildExportArgs(job, enc, { useHw = true } = {}) {
  const { clips, media, output, width, height, codec, mode, quality } = job;
  const byId = {};
  media.forEach((m) => { byId[m.id] = m; });
  const fps = job.fps || byId[clips[0].mediaId].info.fps || 30;
  const hdrOut = mode === 'hdr';
  const transfer = job.transfer || 'arib-std-b67';
  const args = ['-hide_banner', '-loglevel', 'error', '-y'];
  const filters = [];
  clips.forEach((c, i) => {
    const m = byId[c.mediaId];
    const dur = c.b - c.a;
    if (useHw) args.push('-hwaccel', 'auto');
    args.push('-ss', c.a.toFixed(3), '-t', dur.toFixed(3), '-i', m.path);
    const v = [];
    if (m.info.is360) {
      const hf = c.fov || 90;
      v.push(`v360=input=e:output=flat:yaw=${(c.yaw || 0).toFixed(2)}:pitch=${(c.pitch || 0).toFixed(2)}:roll=0` +
        `:h_fov=${hf.toFixed(2)}:v_fov=${vfovFor(hf, width, height).toFixed(2)}:w=${width}:h=${height}:interp=lanczos`);
    } else {
      v.push(`scale=${width}:${height}:force_original_aspect_ratio=decrease:flags=lanczos`,
        `pad=${width}:${height}:(ow-iw)/2:(oh-ih)/2`);
    }
    if (!hdrOut && m.info.hdr) v.push(tonemapChain());
    v.push('setsar=1', `fps=${fps}`, `format=${hdrOut ? 'yuv420p10le' : 'yuv420p'}`);
    filters.push(`[${i}:v]${v.join(',')}[v${i}]`);
    if (m.info.hasAudio) {
      const pan = m.info.audioChannels > 2 ? 'pan=stereo|c0=c0|c1=c0,' : '';
      filters.push(`[${i}:a]${pan}aresample=48000,aformat=sample_fmts=fltp:channel_layouts=stereo,atrim=duration=${dur.toFixed(3)}[a${i}]`);
    } else {
      filters.push(`anullsrc=r=48000:cl=stereo,atrim=duration=${dur.toFixed(3)}[a${i}]`);
    }
  });
  const pads = clips.map((_, i) => `[v${i}][a${i}]`).join('');
  filters.push(`${pads}concat=n=${clips.length}:v=1:a=1[outv][outa]`);
  args.push('-filter_complex', filters.join(';'), '-map', '[outv]', '-map', '[outa]');

  const q = quality === 'hoch' ? 0 : 1;
  if (codec === 'h264') {
    if (enc.h264Nvenc) args.push('-c:v', 'h264_nvenc', '-preset', 'p5', '-rc', 'vbr', '-cq', String([19, 23][q]), '-b:v', '0');
    else args.push('-c:v', 'libx264', '-preset', 'medium', '-crf', String([18, 22][q]));
    args.push('-pix_fmt', 'yuv420p');
  } else {
    if (hdrOut ? enc.hevcNvenc10 : enc.hevcNvenc) {
      args.push('-c:v', 'hevc_nvenc', '-preset', 'p5', '-rc', 'vbr', '-cq', String([20, 25][q]), '-b:v', '0');
      if (hdrOut) args.push('-profile:v', 'main10', '-pix_fmt', 'p010le');
      else args.push('-pix_fmt', 'yuv420p');
    } else {
      args.push('-c:v', 'libx265', '-preset', 'medium', '-crf', String([20, 24][q]), '-x265-params', 'log-level=error');
      args.push('-pix_fmt', hdrOut ? 'yuv420p10le' : 'yuv420p');
    }
    args.push('-tag:v', 'hvc1');
  }
  if (hdrOut) args.push('-color_primaries', 'bt2020', '-color_trc', transfer, '-colorspace', 'bt2020nc');
  else args.push('-color_primaries', 'bt709', '-color_trc', 'bt709', '-colorspace', 'bt709');
  args.push('-c:a', 'aac', '-b:a', '256k', '-movflags', '+faststart', '-progress', 'pipe:1', output);
  return args;
}

async function exportVideo(job, onProgress, signal) {
  const enc = await detectEncoders();
  const duration = job.clips.reduce((s, c) => s + (c.b - c.a), 0);
  try {
    await run('ffmpeg', buildExportArgs(job, enc, { useHw: true }), { onProgress, duration, signal });
  } catch (e) {
    if (signal && signal.cancelled) throw e;
    // Hardware-Dekodierung kann bei manchen Dateien scheitern → ohne wiederholen.
    await run('ffmpeg', buildExportArgs(job, enc, { useHw: false }), { onProgress, duration, signal });
  }
  return { output: job.output, encoder: enc };
}

module.exports = { setResourcesDir, binary, detectEncoders, probe, makeProxy, buildExportArgs, exportVideo, vfovFor, run };
