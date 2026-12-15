'use strict';
const { contextBridge, ipcRenderer, webUtils } = require('electron');
const { pathToFileURL } = require('url');

contextBridge.exposeInMainWorld('api', {
  encoders: () => ipcRenderer.invoke('encoders'),
  probe: (file) => ipcRenderer.invoke('probe', file),
  proxy: (media) => ipcRenderer.invoke('proxy', media),
  calibrate: (media, search) => ipcRenderer.invoke('calibrate', { media, search }),
  stitchStill: (media, time) => ipcRenderer.invoke('stitch-still', { media, time }),
  getProfiles: () => ipcRenderer.invoke('profiles-get'),
  setProfile: (model, profile) => ipcRenderer.invoke('profiles-set', { model, profile }),
  chooseLut: () => ipcRenderer.invoke('choose-lut'),
  openFiles: () => ipcRenderer.invoke('open-files'),
  chooseExport: (suggested) => ipcRenderer.invoke('choose-export', suggested),
  exportVideo: (job) => ipcRenderer.invoke('export', job),
  cancelExport: (id) => ipcRenderer.invoke('export-cancel', id),
  showFile: (file) => ipcRenderer.invoke('show-file', file),
  saveProject: (data, file) => ipcRenderer.invoke('project-save', { data, file }),
  openProject: () => ipcRenderer.invoke('project-open'),
  fileExists: (file) => ipcRenderer.invoke('file-exists', file),
  pathForFile: (file) => webUtils.getPathForFile(file),
  fileUrl: (p) => pathToFileURL(p).href,
  onProxyProgress: (cb) => ipcRenderer.on('proxy-progress', (_e, d) => cb(d)),
  onExportProgress: (cb) => ipcRenderer.on('export-progress', (_e, d) => cb(d))
});
