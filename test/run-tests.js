'use strict';
/* Einfache Tests für die Clip-Logik (ohne Oberfläche): node test/run-tests.js */
const assert = require('assert');
const C = require('../src/shared/clips');

let n = 0;
function test(name, fn) {
  fn();
  n++;
  console.log('ok -', name);
}

test('Klick legt Clip mittig um die Stelle an', () => {
  const r = C.addClick([], { mediaId: 'm1', t: 10, len: 3, duration: 60, id: 'c1', view: null });
  assert.deepStrictEqual([r.clips[0].a, r.clips[0].b], [8.5, 11.5]);
});

test('Am Anfang bleibt die Länge erhalten', () => {
  const r = C.addClick([], { mediaId: 'm1', t: 0.5, len: 3, duration: 60, id: 'c1' });
  assert.deepStrictEqual([r.clips[0].a, r.clips[0].b], [0, 3]);
});

test('Am Ende bleibt die Länge erhalten', () => {
  const r = C.addClick([], { mediaId: 'm1', t: 59.8, len: 3, duration: 60, id: 'c1' });
  assert.deepStrictEqual([r.clips[0].a, r.clips[0].b], [57, 60]);
});

test('Überlappende Klicks werden zusammengefügt, Blickrichtung des ersten bleibt', () => {
  let r = C.addClick([], { mediaId: 'm1', t: 10, len: 3, duration: 60, id: 'c1', view: { yaw: 40, pitch: 5, fov: 80 } });
  r = C.addClick(r.clips, { mediaId: 'm1', t: 11, len: 3, duration: 60, id: 'c2', view: { yaw: 0, pitch: 0, fov: 90 } });
  assert.strictEqual(r.clips.length, 1);
  const c = r.clips[0];
  assert.deepStrictEqual([c.a, c.b, c.yaw, c.id, c.merged], [8.5, 12.5, 40, 'c1', true]);
  assert.strictEqual(r.clipId, 'c1');
});

test('Klick überbrückt zwei Clips → einer', () => {
  let r = C.addClick([], { mediaId: 'm1', t: 10, len: 3, duration: 60, id: 'c1' });
  r = C.addClick(r.clips, { mediaId: 'm1', t: 14, len: 3, duration: 60, id: 'c2' });
  assert.strictEqual(r.clips.length, 2);
  r = C.addClick(r.clips, { mediaId: 'm1', t: 12, len: 3, duration: 60, id: 'c3' });
  assert.strictEqual(r.clips.length, 1);
  assert.deepStrictEqual([r.clips[0].a, r.clips[0].b], [8.5, 15.5]);
});

test('Andere Datei wird nicht zusammengefügt', () => {
  let r = C.addClick([], { mediaId: 'm1', t: 10, len: 3, duration: 60, id: 'c1' });
  r = C.addClick(r.clips, { mediaId: 'm2', t: 10, len: 3, duration: 60, id: 'c2' });
  assert.strictEqual(r.clips.length, 2);
});

test('Rand ziehen begrenzt auf Mindestlänge und Footage', () => {
  let cl = C.addClick([], { mediaId: 'm1', t: 10, len: 3, duration: 60, id: 'c1' }).clips;
  cl = C.moveEdge(cl, 'c1', 'a', 20, 60);
  assert.strictEqual(cl[0].a, 11.2);
  cl = C.moveEdge(cl, 'c1', 'b', 99, 60);
  assert.strictEqual(cl[0].b, 60);
});

test('Rand ziehen über Nachbarclip → zusammenfügen', () => {
  let cl = C.addClick([], { mediaId: 'm1', t: 10, len: 3, duration: 60, id: 'c1', view: { yaw: 1, pitch: 0, fov: 90 } }).clips;
  cl = C.addClick(cl, { mediaId: 'm1', t: 20, len: 3, duration: 60, id: 'c2', view: { yaw: 2, pitch: 0, fov: 90 } }).clips;
  cl = C.moveEdge(cl, 'c2', 'a', 11, 60);
  cl = C.mergeOverlaps(cl, 'm1', 'c2');
  assert.strictEqual(cl.length, 1);
  assert.deepStrictEqual([cl[0].id, cl[0].yaw, cl[0].a, cl[0].b], ['c2', 2, 8.5, 21.5]);
});

test('Reihenfolge: Dateien, dann Zeit', () => {
  const cl = [
    { id: 'x', mediaId: 'm2', a: 1, b: 2 },
    { id: 'y', mediaId: 'm1', a: 9, b: 10 },
    { id: 'z', mediaId: 'm1', a: 3, b: 4 }
  ];
  assert.deepStrictEqual(C.ordered(cl, ['m1', 'm2']).map((c) => c.id), ['z', 'y', 'x']);
});

test('Zeitformat', () => {
  assert.strictEqual(C.fmt(95.25), '01:35,3');
  assert.strictEqual(C.fmt(3725, 0), '1:02:05');
});

const pending = [];
function testAsync(name, fn) { pending.push(fn().then(() => { n++; console.log('ok -', name); })); }

testAsync('Export-Befehl: v360 mit Blickrichtung je Clip, concat, Farbumrechnung ins HLG', async () => {
  const ff = require('../src/main/ffmpeg');
  const os = require('os');
  const cacheDir = require('fs').mkdtempSync(require('path').join(os.tmpdir(), 'va-test-'));
  const media = [
    { id: 'm1', path: 'a.mp4', color: 'auto', info: { kind: 'equirect', is360: true, colorAuto: 'sdr', hasAudio: true, audioIndex: 0, audioChannels: 4, fps: 30, model: 'Unbekannt', duration: 10 } },
    { id: 'm2', path: 'b.mov', color: 'auto', info: { kind: 'flat', is360: false, colorAuto: 'hlg', hasAudio: false, audioIndex: -1, fps: 30, model: 'iPhone', duration: 10 } }
  ];
  const args = await ff.buildExportArgs({
    clips: [{ mediaId: 'm1', a: 1, b: 4, yaw: 45, pitch: -10, roll: 5, fov: 100 }, { mediaId: 'm2', a: 0, b: 2 }],
    media, output: 'o.mp4', width: 1920, height: 1080, codec: 'hevc', target: 'hlg', quality: 'hoch'
  }, { hevcNvenc: true, h264Nvenc: true, hevcNvenc10: true }, { useHw: false, cacheDir });
  const fc = args[args.indexOf('-filter_complex') + 1];
  assert.ok(fc.includes('v360=input=e:output=flat:yaw=45.00:pitch=-10.00:roll=5.00'));
  assert.ok(fc.includes('h_fov=100.00'));
  assert.ok(fc.includes('zscale=t=linear:npl=203'), 'SDR wird ins HLG eingepasst');
  assert.ok(fc.includes('setparams=color_primaries=bt2020:color_trc=arib-std-b67'), 'HLG bleibt HLG');
  assert.ok(fc.includes('pan=stereo'));
  assert.ok(fc.includes('anullsrc'));
  assert.ok(fc.includes('concat=n=2:v=1:a=1'));
  assert.ok(args.includes('hevc_nvenc') && args.includes('main10'));
});

testAsync('Rohdatei (zwei Objektive): Stitching-Kette mit Maske', async () => {
  const ff = require('../src/main/ffmpeg');
  const Rig = require('../src/shared/rig');
  const os = require('os');
  const fs = require('fs');
  const cacheDir = fs.mkdtempSync(require('path').join(os.tmpdir(), 'va-test-'));
  const info = { kind: 'dualfisheye', layout: 'tracks', is360: true, colorAuto: 'dlogm', hasAudio: false, audioIndex: -1, fps: 50, model: 'DJI Avata 360', duration: 5, lensSize: 3840 };
  const m = { id: 'r', path: 'x.osv', info, rig: Rig.defaultProfile('DJI Avata 360'), color: 'auto' };
  const g = await ff.sourceGraph(m, { start: 1, dur: 3, useHw: false, index: 0, tag: 't', preview: false, cacheDir, eqW: 512, eqH: 256 });
  const f = g.filters.join(';');
  assert.ok(f.includes('v360=input=fisheye:output=e:ih_fov=190.000'));
  assert.ok(f.includes('pitch=-90.000') && f.includes('pitch=90.000'), 'senkrechte Objektivachse');
  assert.ok(f.includes('alphamerge') && f.includes('overlay'));
  assert.strictEqual(g.colorSrc, 'dlogm');
  assert.ok(fs.readdirSync(cacheDir).some((x) => x.startsWith('maske-')), 'Maske wurde erzeugt');
});

test('D-Log M: 18 % Grau bei Code 0,40; HLG 0,38', () => {
  const C = require('../src/main/color');
  assert.ok(Math.abs(C.dlogmToLinear(0.4, C.DLOGM.avata360) - 0.18) < 1e-3);
  assert.ok(Math.abs(C.dlogmToLinear(0.4, C.DLOGM.osmo360) - 0.18) < 1e-3);
  assert.ok(Math.abs(C.encodeTarget([0.18, 0.18, 0.18], 'hlg')[0] - 0.38) < 0.005);
});

test('Kameramodell aus Tags', () => {
  const R = require('../src/shared/rig');
  assert.strictEqual(R.modelFrom('{"encoder":"DJI Avata360"}', 'x.osv'), 'DJI Avata 360');
  assert.strictEqual(R.modelFrom('{}', 'CAM_0001.OSV'), 'DJI Osmo 360');
  assert.strictEqual(R.modelFrom('{}', 'VID_1.insv'), 'Insta360 X');
  assert.strictEqual(R.defaultProfile('DJI Avata 360').axis, 'vertical');
  assert.strictEqual(R.defaultProfile('Insta360 X').lenses[1].rot, 180);
});

Promise.all(pending).then(() => console.log(`\n${n} Tests bestanden.`)).catch((e) => { console.error(e); process.exit(1); });
