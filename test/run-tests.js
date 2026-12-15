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

test('Export-Befehl: v360 mit Blickrichtung je Clip, concat, Farbraum', () => {
  const ff = require('../src/main/ffmpeg');
  const media = [
    { id: 'm1', path: 'a.mp4', info: { is360: true, hdr: 'HLG', hasAudio: true, audioChannels: 4, fps: 30 } },
    { id: 'm2', path: 'b.mp4', info: { is360: false, hdr: null, hasAudio: false, fps: 30 } }
  ];
  const args = ff.buildExportArgs({
    clips: [{ mediaId: 'm1', a: 1, b: 4, yaw: 45, pitch: -10, fov: 100 }, { mediaId: 'm2', a: 0, b: 2 }],
    media, output: 'o.mp4', width: 1920, height: 1080, codec: 'hevc', mode: 'sdr', quality: 'hoch'
  }, { hevcNvenc: true, h264Nvenc: true, hevcNvenc10: true }, { useHw: false });
  const fc = args[args.indexOf('-filter_complex') + 1];
  assert.ok(fc.includes('v360=input=e:output=flat:yaw=45.00:pitch=-10.00'));
  assert.ok(fc.includes('h_fov=100.00'));
  assert.ok(fc.includes('tonemap'));
  assert.ok(fc.includes('pan=stereo'));
  assert.ok(fc.includes('anullsrc'));
  assert.ok(fc.includes('concat=n=2:v=1:a=1'));
  assert.ok(args.includes('hevc_nvenc'));
});

console.log(`\n${n} Tests bestanden.`);
