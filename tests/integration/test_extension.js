// SPDX-License-Identifier: GPL-3.0-only OR LicenseRef-Nuski-Commercial
// SPDX-FileCopyrightText: 2026 Cyber System Technologies LLC
const fs = require('node:fs');
const vm = require('node:vm');
const assert = require('node:assert/strict');
const crypto = require('node:crypto').webcrypto;
const source = fs.readFileSync(require.resolve('../../extension/background.js'), 'utf8');

async function exercise(scenario, expected) {
  const actions = [];
  const event = {addListener() {}};
  const browser = {
    contextMenus: {onClicked: event},
    storage: {local: {
      async get() { return {captureEnabled: scenario !== 'off'}; },
      async set() {},
    }},
    runtime: {
      onStartup: event, onInstalled: event,
      async sendNativeMessage(host, msg) {
        actions.push('request');
        assert.equal(host, 'com.fractureget.host');
        assert.equal(msg.cookies, undefined);
        if (scenario === 'offline') throw Error('offline');
        return {ok: scenario !== 'reject', requestId: scenario === 'invalid' ? '?' : msg.requestId};
      },
    },
    downloads: {
      onCreated: event,
      async pause() { actions.push('pause'); if (scenario === 'busy') throw Error('busy'); },
      async resume() { actions.push('resume'); },
      async cancel() { actions.push('cancel'); },
      async erase() { actions.push('erase'); },
    },
  };
  const context = vm.createContext({URL, crypto, browser});
  vm.runInContext(source, context);
  await context.captureDownload({id: 1, url: 'https://example.org/sample.zip',
                                 method: scenario === 'post' ? 'POST' : 'GET'});
  assert.deepEqual(actions, expected, scenario);
}

(async () => {
  for (const name of ['off', 'post']) await exercise(name, []);
  await exercise('busy', ['pause']);
  for (const name of ['offline', 'invalid', 'reject']) {
    await exercise(name, ['pause', 'request', 'resume']);
  }
  await exercise('accept', ['pause', 'request', 'cancel', 'erase']);
})().catch(error => { console.error(error); process.exitCode = 1; });
