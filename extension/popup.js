// SPDX-License-Identifier: GPL-3.0-only OR LicenseRef-Nuski-Commercial
// SPDX-FileCopyrightText: 2026 Cyber System Technologies LLC
'use strict';

const browserApi = globalThis.browser || globalThis.chrome;
const promiseApi = typeof globalThis.browser !== 'undefined';
const hostName = 'com.fractureget.host';

const defaults = Object.freeze({
  captureEnabled: false,
  forwardCookies: false,
  extensionFilters:
    'zip\nrar\n7z\ntar\ntar.gz\ngz\nxz\nbz2\nzst\niso\nimg\nexe\nmsi\ndmg\npkg\ndeb\nrpm\nappimage\npdf\nmp3\nflac\nmp4\nmkv\navi\nmov',
  hostStatus: null,
});

function invoke(target, method, ...args) {
  if (!target || typeof target[method] !== 'function') {
    return Promise.reject(new Error(`Browser API ${method} is unavailable`));
  }
  if (promiseApi) return target[method](...args);
  return new Promise((resolve, reject) => {
    try {
      target[method](...args, (result) => {
        const error = browserApi.runtime.lastError;
        if (error) reject(new Error(error.message));
        else resolve(result);
      });
    } catch (error) {
      reject(error);
    }
  });
}

function uuidV4() {
  if (globalThis.crypto && typeof globalThis.crypto.randomUUID === 'function') {
    return globalThis.crypto.randomUUID();
  }
  const bytes = new Uint8Array(16);
  globalThis.crypto.getRandomValues(bytes);
  bytes[6] = (bytes[6] & 0x0f) | 0x40;
  bytes[8] = (bytes[8] & 0x3f) | 0x80;
  const hex = [...bytes].map((byte) => byte.toString(16).padStart(2, '0')).join('');
  return `${hex.slice(0, 8)}-${hex.slice(8, 12)}-${hex.slice(12, 16)}-${hex.slice(16, 20)}-${hex.slice(20)}`;
}

function element(id) {
  return document.getElementById(id);
}

function setStatus(text) {
  element('hostStatus').textContent = `Host status: ${text}`;
}

async function savePatch(patch) {
  await invoke(browserApi.storage.local, 'set', patch);
}

async function requestCookiePermission() {
  if (!browserApi.permissions || typeof browserApi.permissions.request !== 'function') return false;
  try {
    return await invoke(browserApi.permissions, 'request', {
      permissions: ['cookies'],
      origins: ['http://*/*', 'https://*/*'],
    });
  } catch {
    return false;
  }
}

async function pingHost() {
  const requestId = uuidV4();
  setStatus('pinging…');
  try {
    const response = await invoke(browserApi.runtime, 'sendNativeMessage', hostName, {
      version: 1,
      requestId,
      action: 'ping',
    });
    if (response && response.ok === true && response.requestId === requestId) {
      setStatus('online');
      return;
    }
    setStatus((response && response.error) || 'unexpected response');
  } catch (error) {
    setStatus(error instanceof Error ? error.message : 'unavailable');
  }
}

async function restoreSettings() {
  const stored = await invoke(browserApi.storage.local, 'get', defaults);
  const settings = { ...defaults, ...(stored || {}) };
  element('captureEnabled').checked = settings.captureEnabled === true;
  element('forwardCookies').checked = settings.forwardCookies === true;
  element('extensionFilters').value = typeof settings.extensionFilters === 'string'
    ? settings.extensionFilters
    : '';
  if (settings.hostStatus && settings.hostStatus.detail) {
    setStatus(`${settings.hostStatus.state} (${settings.hostStatus.detail})`);
  }
}

function installHandlers() {
  let extensionFilterTimer = 0;
  const saveExtensionFilters = (value) => {
    globalThis.clearTimeout(extensionFilterTimer);
    extensionFilterTimer = globalThis.setTimeout(() => {
      savePatch({ extensionFilters: value }).catch(() => {
        setStatus('extension filters could not be saved');
      });
    }, 300);
  };

  element('captureEnabled').addEventListener('change', async (event) => {
    await savePatch({ captureEnabled: event.target.checked === true });
  });

  element('forwardCookies').addEventListener('change', async (event) => {
    const enabled = event.target.checked === true;
    if (enabled && !await requestCookiePermission()) {
      event.target.checked = false;
      await savePatch({ forwardCookies: false });
      setStatus('cookie permission was not granted');
      return;
    }
    await savePatch({ forwardCookies: enabled });
  });

  element('extensionFilters').addEventListener('input', (event) => {
    saveExtensionFilters(event.target.value);
  });

  element('extensionFilters').addEventListener('change', async (event) => {
    globalThis.clearTimeout(extensionFilterTimer);
    await savePatch({ extensionFilters: event.target.value });
  });

  element('pingHost').addEventListener('click', () => {
    pingHost();
  });
}

document.addEventListener('DOMContentLoaded', async () => {
  installHandlers();
  try {
    await restoreSettings();
  } catch {
    setStatus('settings unavailable');
  }
  pingHost();
});
