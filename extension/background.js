// SPDX-License-Identifier: GPL-3.0-only OR LicenseRef-Nuski-Commercial
// SPDX-FileCopyrightText: 2026 Cyber System Technologies LLC
'use strict';

const browserApi = globalThis.browser || globalThis.chrome;
const promiseApi = typeof globalThis.browser !== 'undefined';
const hostName = 'com.fractureget.host';

const defaultSettings = Object.freeze({
  captureEnabled: false,
  forwardCookies: false,
  extensionFilters:
    'zip\nrar\n7z\ntar\ntar.gz\ngz\nxz\nbz2\nzst\niso\nimg\nexe\nmsi\ndmg\npkg\ndeb\nrpm\nappimage\npdf\nmp3\nflac\nmp4\nmkv\navi\nmov',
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

function transportUrl(value) {
  if (typeof value !== 'string' || value.length === 0 || value.length > 8192) return null;
  if (/[\u0000-\u0020\u007f]/.test(value)) return null;
  try {
    const parsed = new URL(value);
    if (!['http:', 'https:', 'ftp:'].includes(parsed.protocol)) return null;
    return parsed.href;
  } catch {
    return null;
  }
}

function filenameFromUrl(url) {
  try {
    const pathname = new URL(url).pathname;
    const leaf = pathname.slice(pathname.lastIndexOf('/') + 1);
    return decodeURIComponent(leaf).slice(0, 255);
  } catch {
    return '';
  }
}

function headerSafe(value) {
  return typeof value === 'string' && !/[\u0000-\u001f\u007f]/.test(value);
}

async function loadSettings() {
  const stored = await invoke(browserApi.storage.local, 'get', defaultSettings);
  return { ...defaultSettings, ...(stored || {}) };
}

async function saveHostStatus(state, detail) {
  try {
    await invoke(browserApi.storage.local, 'set', {
      hostStatus: { state, detail, at: Date.now() },
    });
  } catch {
    // Popup status is informational; native delivery errors are returned to callers.
  }
}

async function sendNativeMessage(message) {
  const response = await invoke(browserApi.runtime, 'sendNativeMessage', hostName, message);
  if (!response || typeof response !== 'object' || typeof response.ok !== 'boolean') {
    throw new Error('FractureGet returned an invalid response');
  }
  if (response.requestId !== message.requestId) {
    throw new Error('FractureGet response did not match the request');
  }
  return response;
}

async function readCookieHeader(url, enabled) {
  if (!enabled) return { includeCookies: false, cookies: '' };
  if (!browserApi.cookies || typeof browserApi.cookies.getAll !== 'function') {
    return { includeCookies: true, cookies: '' };
  }
  try {
    const cookies = await invoke(browserApi.cookies, 'getAll', { url });
    const pairs = (cookies || [])
      .filter((cookie) => headerSafe(cookie.name) && headerSafe(cookie.value))
      .map((cookie) => `${cookie.name}=${cookie.value}`);
    return { includeCookies: true, cookies: pairs.join('; ').slice(0, 64 * 1024) };
  } catch {
    return { includeCookies: true, cookies: '' };
  }
}

async function buildEnqueueMessage(url, context = {}) {
  const settings = context.settings || await loadSettings();
  const message = {
    version: 1,
    requestId: uuidV4(),
    action: 'enqueue',
    url,
  };
  const referer = transportUrl(context.referer || '');
  if (referer) message.referer = referer;
  if (typeof navigator !== 'undefined' && headerSafe(navigator.userAgent)) {
    message.userAgent = navigator.userAgent.slice(0, 1024);
  }
  const filename = filenameFromUrl(url);
  if (filename) message.filename = filename;
  const cookieState = await readCookieHeader(url, settings.forwardCookies === true);
  if (cookieState.includeCookies) {
    message.includeCookies = true;
    message.cookies = cookieState.cookies;
  }
  return message;
}

async function enqueueOne(url, context = {}) {
  const safeUrl = transportUrl(url);
  if (!safeUrl) throw new Error('Only http, https, and ftp URLs can be sent to FractureGet');
  const message = await buildEnqueueMessage(safeUrl, context);
  return sendNativeMessage(message);
}

function filterList(text) {
  return String(text || '')
    .split(/[\s,;]+/)
    .map((entry) => entry.trim().replace(/^\.+/, '').toLowerCase())
    .filter(Boolean);
}

function matchesExtensionFilter(url, text) {
  const filters = filterList(text);
  if (filters.length === 0) return true;
  try {
    const pathname = new URL(url).pathname.toLowerCase();
    return filters.some((extension) => pathname.endsWith(`.${extension}`));
  } catch {
    return false;
  }
}

async function pauseDownload(id) {
  try {
    await invoke(browserApi.downloads, 'pause', id);
    return true;
  } catch {
    return false;
  }
}

async function resumeDownload(id) {
  try {
    await invoke(browserApi.downloads, 'resume', id);
  } catch {
    // The download may already have completed or been removed.
  }
}

async function cancelAndEraseDownload(id) {
  await invoke(browserApi.downloads, 'cancel', id);
  try {
    await invoke(browserApi.downloads, 'erase', { id });
  } catch {
    // Cancellation is authoritative; erasing the history entry is best effort.
  }
}

async function captureDownload(item) {
  const settings = await loadSettings();
  if (settings.captureEnabled !== true) return;
  if (!item || typeof item.id !== 'number') return;
  if (String(item.method || 'GET').toUpperCase() !== 'GET') return;

  const url = transportUrl(item.finalUrl || item.url);
  if (!url || !matchesExtensionFilter(url, settings.extensionFilters)) return;

  const paused = await pauseDownload(item.id);
  if (!paused) {
    await saveHostStatus('error', 'Could not pause this download. It remains in the browser.');
    return;
  }
  try {
    const response = await enqueueOne(url, {
      referer: item.referrer,
      settings,
    });
    if (response.ok !== true) throw new Error(response.error || 'FractureGet rejected the download');
    await cancelAndEraseDownload(item.id);
    await saveHostStatus('ok', 'Download sent to FractureGet');
  } catch (error) {
    await resumeDownload(item.id);
    await saveHostStatus('error', error instanceof Error ? error.message : 'FractureGet is unavailable');
  }
}

async function collectPageLinks(tabId) {
  const request = { type: 'fractureget.collectLinks' };
  try {
    return await invoke(browserApi.tabs, 'sendMessage', tabId, request);
  } catch {
    await invoke(browserApi.scripting, 'executeScript', {
      target: { tabId },
      files: ['content_links.js'],
    });
    return invoke(browserApi.tabs, 'sendMessage', tabId, request);
  }
}

async function enqueueAllLinks(tab) {
  if (!tab || typeof tab.id !== 'number') throw new Error('No active tab is available');
  const result = await collectPageLinks(tab.id);
  const links = (result && Array.isArray(result.links) ? result.links : [])
    .map((link) => ({
      url: transportUrl(link.url),
      title: typeof link.title === 'string' ? link.title.slice(0, 1024) : '',
      filename: typeof link.filename === 'string' ? link.filename.slice(0, 255) : '',
    }))
    .filter((link) => link.url)
    .slice(0, 512);
  if (links.length === 0) throw new Error('No downloadable links were found on this page');
  const message = {
    version: 1,
    requestId: uuidV4(),
    action: 'enqueue_links',
    links,
  };
  const referer = transportUrl(tab.url || '');
  if (referer) message.referer = referer;
  return sendNativeMessage(message);
}

async function handleMenuClick(info, tab) {
  try {
    if (info.menuItemId === 'fractureget-download-link') {
      const url = info.linkUrl || info.srcUrl;
      const response = await enqueueOne(url, { referer: info.pageUrl || (tab && tab.url) });
      if (response.ok !== true) throw new Error(response.error || 'FractureGet rejected the link');
    } else if (info.menuItemId === 'fractureget-download-all') {
      const response = await enqueueAllLinks(tab);
      if (response.ok !== true) throw new Error(response.error || 'FractureGet rejected the links');
    }
    await saveHostStatus('ok', 'Request sent to FractureGet');
  } catch (error) {
    await saveHostStatus('error', error instanceof Error ? error.message : 'FractureGet is unavailable');
  }
}

async function resetContextMenus() {
  try {
    await invoke(browserApi.contextMenus, 'removeAll');
  } catch {
    // Some implementations recreate immutable menu entries on startup.
  }
  const menus = [
    {
      id: 'fractureget-download-link',
      title: 'Download with FractureGet',
      contexts: ['link', 'image', 'audio', 'video'],
    },
    {
      id: 'fractureget-download-all',
      title: 'Download All Links with FractureGet',
      contexts: ['page'],
    },
  ];
  for (const menu of menus) {
    try {
      browserApi.contextMenus.create(menu, () => void browserApi.runtime.lastError);
    } catch {
      // A duplicate immutable entry is equivalent to the desired registration.
    }
  }
}

browserApi.runtime.onInstalled.addListener(() => {
  resetContextMenus();
});
browserApi.runtime.onStartup.addListener(() => {
  resetContextMenus();
});
browserApi.contextMenus.onClicked.addListener((info, tab) => {
  handleMenuClick(info, tab);
});
browserApi.downloads.onCreated.addListener((item) => {
  captureDownload(item);
});
