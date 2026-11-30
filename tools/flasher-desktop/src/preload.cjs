'use strict';

const { contextBridge, ipcRenderer, webUtils } = require('electron');

contextBridge.exposeInMainWorld('flasherDesktop', {
  isDesktop: true,
  platform: process.platform,

  getAppInfo: () => ipcRenderer.invoke('app:info'),
  getInitialSettings: () => ipcRenderer.invoke('settings:get'),
  saveLastPort: (portName) => ipcRenderer.invoke('settings:save-last-port', portName),

  listSerialPorts: () => ipcRenderer.invoke('serial:list-ports'),
  selectPendingPort: (portName) => ipcRenderer.invoke('serial:select-pending-port', portName),
  clearPendingPort: () => ipcRenderer.invoke('serial:clear-pending-port'),
  onPortsChanged: (callback) => {
    if (typeof callback !== 'function') return () => {};
    const handler = (_event, ports) => callback(ports);
    ipcRenderer.on('serial:ports-changed', handler);
    return () => ipcRenderer.removeListener('serial:ports-changed', handler);
  },

  pickFirmwareDir: () => ipcRenderer.invoke('firmware:pick-dir'),
  scanFirmwareDir: (dirPath) => ipcRenderer.invoke('firmware:scan-dir', dirPath),
  pickFirmwareFile: (options) => ipcRenderer.invoke('firmware:pick-file', options || {}),
  registerDroppedFile: (file, options) => {
    const filePath = file ? webUtils.getPathForFile(file) : '';
    return ipcRenderer.invoke('firmware:register-dropped-file', filePath, options || {});
  },
  readFirmwareFile: (filePath) => ipcRenderer.invoke('firmware:read-file', filePath),
  checkFilesExist: (filePaths) => ipcRenderer.invoke('firmware:check-exist', filePaths),
});
