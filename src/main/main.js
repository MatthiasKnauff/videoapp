'use strict';
const { app, BrowserWindow, ipcMain, dialog, shell, Menu } = require('electron');
const path = require('path');
const fs = require('fs');
const ff = require('./ffmpeg');

let win = null;
const exportSignals = new Map();

// Falls die Grafikkarte für WebGL gesperrt ist, rechnet Chromium die
// 360°-Vorschau per Software (langsamer, aber sie funktioniert).
app.commandLine.appendSwitch('enable-unsafe-swiftshader');

function createWindow() {
  win = new BrowserWindow({
    width: 1500,
    height: 940,
    minWidth: 1100,
    minHeight: 700,
    backgroundColor: '#F6F7F9',
    title: 'Video-App',
    show: false,
    webPreferences: {
      preload: path.join(__dirname, 'preload.js'),
      contextIsolation: true,
      nodeIntegration: false,
      sandbox: false
    }
  });
  Menu.setApplicationMenu(null);
  win.loadFile(path.join(__dirname, '..', 'renderer', 'index.html'));
  win.once('ready-to-show', () => win.show());
  // Links nie im App-Fenster öffnen
  win.webContents.setWindowOpenHandler(({ url }) => {
    shell.openExternal(url);
    return { action: 'deny' };
  });
  win.webContents.on('will-navigate', (e) => e.preventDefault());
  if (process.env.VIDEOAPP_DEVTOOLS) win.webContents.openDevTools({ mode: 'detach' });
}

app.whenReady().then(() => {
  if (app.isPackaged) ff.setResourcesDir(process.resourcesPath);
  createWindow();
});

app.on('window-all-closed', () => {
  for (const s of exportSignals.values()) { s.cancelled = true; if (s.kill) s.kill(); }
  app.quit();
});

const cacheDir = () => path.join(app.getPath('userData'), 'proxys');

ipcMain.handle('encoders', () => ff.detectEncoders());

ipcMain.handle('probe', (_e, file) => ff.probe(file));

ipcMain.handle('proxy', async (e, media) => {
  try {
    const r = await ff.makeProxy(media, cacheDir(), (p) => {
      if (!e.sender.isDestroyed()) e.sender.send('proxy-progress', { mediaId: media.id, progress: p });
    });
    return { ok: true, ...r };
  } catch (err) {
    return { ok: false, error: err.message };
  }
});

ipcMain.handle('calibrate', async (_e, { media, search }) => {
  try {
    return { ok: true, ...(await ff.calibrate(media, { search: !!search })) };
  } catch (err) {
    return { ok: false, error: err.message };
  }
});

ipcMain.handle('stitch-still', async (_e, { media, time }) => {
  try {
    return { ok: true, file: await ff.stitchStill(media, time, path.join(cacheDir(), 'standbilder')) };
  } catch (err) {
    return { ok: false, error: err.message };
  }
});

// Kameraprofile (Stitching-Einstellungen je Kameramodell)
const profilesFile = () => path.join(app.getPath('userData'), 'kameraprofile.json');
ipcMain.handle('profiles-get', () => {
  try { return JSON.parse(fs.readFileSync(profilesFile(), 'utf8')); } catch (_) { return {}; }
});
ipcMain.handle('profiles-set', (_e, { model, profile }) => {
  let all = {};
  try { all = JSON.parse(fs.readFileSync(profilesFile(), 'utf8')); } catch (_) { all = {}; }
  if (profile) all[model] = profile; else delete all[model];
  fs.writeFileSync(profilesFile(), JSON.stringify(all, null, 2), 'utf8');
  return all;
});

ipcMain.handle('choose-lut', async () => {
  const r = await dialog.showOpenDialog(win, {
    title: 'LUT-Datei wählen',
    properties: ['openFile'],
    filters: [{ name: 'LUT (.cube)', extensions: ['cube'] }]
  });
  return r.canceled ? null : r.filePaths[0];
});

ipcMain.handle('open-files', async () => {
  const r = await dialog.showOpenDialog(win, {
    title: 'Videos hinzufügen',
    properties: ['openFile', 'multiSelections'],
    filters: [
      { name: 'Videos', extensions: ['mp4', 'mov', 'm4v', 'mkv', 'insv', 'osv', 'MP4', 'MOV', 'OSV'] },
      { name: 'Alle Dateien', extensions: ['*'] }
    ]
  });
  return r.canceled ? [] : r.filePaths;
});

ipcMain.handle('choose-export', async (_e, suggested) => {
  const r = await dialog.showSaveDialog(win, {
    title: 'Video exportieren',
    defaultPath: suggested,
    filters: [{ name: 'MP4-Video', extensions: ['mp4'] }]
  });
  return r.canceled ? null : r.filePath;
});

ipcMain.handle('export', async (e, job) => {
  const signal = { cancelled: false };
  exportSignals.set(job.id, signal);
  try {
    const r = await ff.exportVideo(job, cacheDir(), (p) => {
      if (!e.sender.isDestroyed()) e.sender.send('export-progress', { id: job.id, progress: p });
    }, signal);
    return { ok: true, ...r };
  } catch (err) {
    return { ok: false, error: err.message, cancelled: signal.cancelled };
  } finally {
    exportSignals.delete(job.id);
  }
});

ipcMain.handle('export-cancel', (_e, id) => {
  const s = exportSignals.get(id);
  if (s) { s.cancelled = true; if (s.kill) s.kill(); }
  return true;
});

ipcMain.handle('show-file', (_e, file) => shell.showItemInFolder(file));

// ---------------------------------------------------------------- Projekte

ipcMain.handle('project-save', async (_e, { data, file }) => {
  let target = file;
  if (!target) {
    const r = await dialog.showSaveDialog(win, {
      title: 'Projekt speichern',
      defaultPath: 'Projekt.vaprojekt',
      filters: [{ name: 'Video-App-Projekt', extensions: ['vaprojekt'] }]
    });
    if (r.canceled) return null;
    target = r.filePath;
  }
  fs.writeFileSync(target, JSON.stringify(data, null, 2), 'utf8');
  return target;
});

ipcMain.handle('project-open', async () => {
  const r = await dialog.showOpenDialog(win, {
    title: 'Projekt öffnen',
    properties: ['openFile'],
    filters: [{ name: 'Video-App-Projekt', extensions: ['vaprojekt'] }]
  });
  if (r.canceled || !r.filePaths[0]) return null;
  const file = r.filePaths[0];
  return { file, data: JSON.parse(fs.readFileSync(file, 'utf8')) };
});

ipcMain.handle('file-exists', (_e, file) => fs.existsSync(file));
