// SPDX-License-Identifier: GPL-3.0-only OR LicenseRef-Nuski-Commercial
// SPDX-FileCopyrightText: 2026 Cyber System Technologies LLC
'use strict';

if (!globalThis.__fractureGetLinksLoaded) {
  globalThis.__fractureGetLinksLoaded = true;

  const browserApi = globalThis.browser || globalThis.chrome;

  function transportUrl(value) {
    if (typeof value !== 'string' || value.length === 0 || value.length > 8192) return null;
    if (/[\u0000-\u0020\u007f]/.test(value)) return null;
    try {
      const parsed = new URL(value, document.baseURI);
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

  function cleanText(value, limit) {
    return String(value || '').replace(/\s+/g, ' ').trim().slice(0, limit);
  }

  function elementUrl(element) {
    if (element instanceof HTMLAnchorElement) return element.getAttribute('href');
    return element.currentSrc || element.getAttribute('src');
  }

  function elementTitle(element) {
    const title = cleanText(element.textContent, 1024)
      || cleanText(element.getAttribute('alt'), 1024)
      || cleanText(element.getAttribute('title'), 1024)
      || cleanText(element.getAttribute('aria-label'), 1024);
    return title;
  }

  function collectLinks() {
    const selected = document.querySelectorAll(
      'a[href], img[src], video[src], audio[src], source[src], track[src]',
    );
    const byUrl = new Map();
    for (const element of selected) {
      const url = transportUrl(elementUrl(element));
      if (!url) continue;
      const item = byUrl.get(url) || {
        url,
        title: '',
        filename: filenameFromUrl(url),
      };
      if (!item.title) item.title = elementTitle(element);
      byUrl.set(url, item);
      if (byUrl.size >= 512) break;
    }
    return [...byUrl.values()];
  }

  browserApi.runtime.onMessage.addListener((message, sender, sendResponse) => {
    void sender;
    if (!message || message.type !== 'fractureget.collectLinks') return false;
    sendResponse({ links: collectLinks() });
    return true;
  });
}
