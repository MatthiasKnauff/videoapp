'use strict';
/*
 * Baut das Windows-Programm (64 Bit) in dist/Video-App-win32-x64
 * und legt FFmpeg (mit Nvidia-NVENC) in resources/ffmpeg.
 *
 *   node tools/pack-win.js <Ordner mit ffmpeg.exe, ffprobe.exe und DLLs>
 */
const path = require('path');
const fs = require('fs');
const { packager } = require('@electron/packager');

const root = path.join(__dirname, '..');
const ffDir = process.argv[2] || path.join(root, 'vendor', 'ffmpeg-win');

(async () => {
  if (!fs.existsSync(path.join(ffDir, 'ffmpeg.exe'))) {
    console.error('ffmpeg.exe nicht gefunden in ' + ffDir);
    process.exit(1);
  }
  const pkg = require(path.join(root, 'package.json'));
  const [appPath] = await packager({
    dir: root,
    out: path.join(root, 'dist'),
    platform: 'win32',
    arch: 'x64',
    overwrite: true,
    asar: true,
    prune: true,
    name: 'Video-App',
    executableName: 'Video-App',
    appVersion: pkg.version,
    ignore: [/^\/dist($|\/)/, /^\/vendor($|\/)/, /^\/vendor-ffmpeg($|\/)/, /^\/\.github($|\/)/, /^\/tools($|\/)/, /^\/test($|\/)/, /\.zip$/]
  });
  const target = path.join(appPath, 'resources', 'ffmpeg');
  fs.mkdirSync(target, { recursive: true });
  for (const f of fs.readdirSync(ffDir)) {
    if (f === 'ffplay.exe') continue;
    if (/\.(exe|dll)$/i.test(f)) fs.copyFileSync(path.join(ffDir, f), path.join(target, f));
  }
  const lic = path.join(ffDir, '..', 'LICENSE.txt');
  if (fs.existsSync(lic)) fs.copyFileSync(lic, path.join(target, 'FFmpeg-LIZENZ.txt'));
  console.log('Fertig: ' + appPath);
})().catch((e) => {
  console.error(e);
  process.exit(1);
});
