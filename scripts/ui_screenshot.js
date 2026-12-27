'use strict';
/*
 * Headless Edge/CDP smoke test + screenshots for the G7615 V1 FTTR LuCI pages.
 * Usage: set ONT_SSH_PASS and run:
 *   node ui_screenshot.js <output-dir>
 */
const { spawn, spawnSync } = require('child_process');
const fs = require('fs');
const path = require('path');
const os = require('os');

const EDGE = 'C:\\Program Files (x86)\\Microsoft\\Edge\\Application\\msedge.exe';
const PORT = 9223;
const PASSWORD = process.env.ONT_SSH_PASS || '';
const OUT = process.argv[2] || path.join(__dirname, '..', 'logs', 'ui');
const BASE = 'http://192.168.1.1';

if (!PASSWORD) {
  console.error('ONT_SSH_PASS is required');
  process.exit(1);
}
fs.mkdirSync(OUT, { recursive: true });

const sleep = (ms) => new Promise((r) => setTimeout(r, ms));

async function waitJson(url, tries = 100) {
  for (let i = 0; i < tries; i++) {
    try {
      const r = await fetch(url);
      if (r.ok) return await r.json();
    } catch (e) {}
    await sleep(250);
  }
  throw new Error('timeout waiting for ' + url);
}

(async () => {
  const profile = path.join(os.tmpdir(), 'g7615-ui-edge-' + Date.now());
  const edge = spawn(EDGE, [
    '--headless=new',
    `--remote-debugging-port=${PORT}`,
    `--user-data-dir=${profile}`,
    '--remote-allow-origins=*',
    '--no-first-run',
    '--no-default-browser-check',
    '--disable-gpu',
    '--hide-scrollbars',
    '--window-size=1440,1600',
    'about:blank'
  ], { stdio: 'ignore' });

  let ws = null;
  try {
    await waitJson(`http://127.0.0.1:${PORT}/json/version`);
    const list = await (await fetch(`http://127.0.0.1:${PORT}/json/list`)).json();
    const target = list.find((t) => t.type === 'page') || list[0];
    if (!target || !target.webSocketDebuggerUrl)
      throw new Error('no page target');

    ws = new WebSocket(target.webSocketDebuggerUrl);
    await new Promise((resolve, reject) => {
      ws.onopen = resolve;
      ws.onerror = (e) => reject(new Error('websocket error'));
    });

    let nextId = 0;
    const pending = new Map();
    const listeners = new Set();
    ws.onmessage = (ev) => {
      const m = JSON.parse(ev.data);
      if (m.id) {
        const p = pending.get(m.id);
        if (!p) return;
        pending.delete(m.id);
        if (m.error) p.reject(new Error(JSON.stringify(m.error)));
        else p.resolve(m.result);
      } else {
        for (const h of Array.from(listeners)) {
          try { h(m); } catch (e) {}
        }
      }
    };

    const send = (method, params = {}) => new Promise((resolve, reject) => {
      const id = ++nextId;
      pending.set(id, { resolve, reject });
      ws.send(JSON.stringify({ id, method, params }));
    });

    const waitEvent = (method, timeout = 20000) => new Promise((resolve, reject) => {
      const h = (m) => {
        if (m.method === method) {
          listeners.delete(h);
          clearTimeout(t);
          resolve(m.params);
        }
      };
      listeners.add(h);
      const t = setTimeout(() => {
        listeners.delete(h);
        reject(new Error('timeout waiting for ' + method));
      }, timeout);
    });

    const errors = [];
    const consoleMsgs = [];
    listeners.add((m) => {
      if (m.method === 'Runtime.exceptionThrown') {
        const d = m.params.exceptionDetails || {};
        errors.push('EXCEPTION ' + (d.exception && (d.exception.description || d.exception.value) || d.text || JSON.stringify(d)));
      } else if (m.method === 'Runtime.consoleAPICalled' && (m.params.type === 'error' || m.params.type === 'warning')) {
        const text = (m.params.args || []).map((a) => a.value || a.description || '').join(' ');
        consoleMsgs.push(m.params.type + ': ' + text);
      } else if (m.method === 'Log.entryAdded') {
        const e = m.params.entry || {};
        if (e.level === 'error')
          errors.push('LOG ' + (e.text || '') + (e.url ? ' @ ' + e.url : ''));
      }
    });

    await send('Page.enable');
    await send('Runtime.enable');
    await send('Log.enable');
    await send('Network.enable');
    await send('Emulation.setDeviceMetricsOverride', { width: 1440, height: 1600, deviceScaleFactor: 1, mobile: false });
    await send('Emulation.setEmulatedMedia', { features: [ { name: 'prefers-color-scheme', value: 'light' } ] });

    const evaluate = async (expression) => {
      const r = await send('Runtime.evaluate', { expression, returnByValue: true, awaitPromise: true });
      if (r.exceptionDetails)
        throw new Error('evaluate failed: ' + JSON.stringify(r.exceptionDetails));
      return r.result.value;
    };

    const navigate = async (url, waitAfter = 3000) => {
      const loaded = waitEvent('Page.loadEventFired', 25000).catch(() => null);
      await send('Page.navigate', { url });
      await loaded;
      await sleep(waitAfter);
    };

    // Login through the normal LuCI form.
    await navigate(BASE + '/cgi-bin/luci/', 1200);
    const loginState = await evaluate(`(function(){
      var u=document.getElementsByName('luci_username')[0];
      var p=document.getElementsByName('luci_password')[0];
      if(!u||!p) return 'not-login-form:' + location.href;
      u.value='root';
      p.value=${JSON.stringify(PASSWORD)};
      var f=p.form||document.querySelector('form');
      f.submit();
      return 'submitted';
    })()`);
    console.log('login:', loginState);
    await sleep(2500);
    const afterLogin = await evaluate(`JSON.stringify({href:location.href, title:document.title, hasLogin:!!document.getElementsByName('luci_password')[0]})`);
    console.log('after login:', afterLogin);
    if (JSON.parse(afterLogin).hasLogin)
      throw new Error('login failed');

    const pages = [
      { name: 'overview', path: '/cgi-bin/luci/admin/network/zte-fttr/overview' },
      { name: 'provision', path: '/cgi-bin/luci/admin/network/zte-fttr/provision' },
      { name: 'optical', path: '/cgi-bin/luci/admin/network/zte-fttr/optical' }
    ];

    for (const pg of pages) {
      errors.length = 0;
      consoleMsgs.length = 0;
      await navigate(BASE + pg.path, 4200);
      const raw = await evaluate(`JSON.stringify({
        href: location.href,
        title: document.title,
        text: document.body.innerText,
        root: !!document.querySelector('.zfttr-root'),
        cards: document.querySelectorAll('.zfttr-card').length,
        svgNodes: document.querySelectorAll('.zfttr-topo-svg .zfttr-node-box').length,
        menu: document.querySelector('#mainmenu') ? document.querySelector('#mainmenu').innerText : '',
        htmlClass: document.documentElement.className
      })`);
      const info = JSON.parse(raw);
      fs.writeFileSync(path.join(OUT, `ui_${pg.name}_page.json`), JSON.stringify({ info, errors: [ ...errors ], console: [ ...consoleMsgs ] }, null, 2));
      fs.writeFileSync(path.join(OUT, `ui_${pg.name}_text.txt`), info.text || '');
      console.log(`=== ${pg.name} === href=${info.href} root=${info.root} cards=${info.cards} svgNodes=${info.svgNodes}`);
      console.log('text head:', (info.text || '').slice(0, 400).replace(/\n+/g, ' | '));
      console.log('runtime errors:', errors.length, errors);
      if (consoleMsgs.length)
        console.log('console warnings/errors:', consoleMsgs.slice(0, 10));

      const metrics = await send('Page.getLayoutMetrics');
      const cw = Math.ceil(metrics.cssContentSize.width || 1440);
      const ch = Math.ceil(metrics.cssContentSize.height || 1600);
      const shot = await send('Page.captureScreenshot', {
        format: 'png',
        captureBeyondViewport: true,
        clip: { x: 0, y: 0, width: Math.min(cw, 1440), height: Math.min(ch, 5000), scale: 1 }
      });
      fs.writeFileSync(path.join(OUT, `ui_${pg.name}.png`), Buffer.from(shot.data, 'base64'));
      console.log(`screenshot ui_${pg.name}.png ${Math.min(cw, 1440)}x${Math.min(ch, 5000)}`);

      if (pg.name === 'overview') {
        // Open the ONU detail modal through the actual topology node click.
        await evaluate(`(function(){
          var n = document.querySelector('.zfttr-topo-svg .zfttr-node-box');
          if (!n) return 'no-node';
          n.dispatchEvent(new MouseEvent('click', {bubbles:true, cancelable:true}));
          return 'clicked';
        })()`);
        await sleep(800);
        const modal = await evaluate(`(function(){
          var m = document.querySelector('.zfttr-modal');
          return m ? m.innerText : '';
        })()`);
        fs.writeFileSync(path.join(OUT, 'ui_overview_modal.txt'), modal || '');
        console.log('overview modal:', (modal || '').slice(0, 500).replace(/\n+/g, ' | '));
        console.log('errors after modal:', errors.length, errors);
        const shot2 = await send('Page.captureScreenshot', { format: 'png' });
        fs.writeFileSync(path.join(OUT, 'ui_overview_modal.png'), Buffer.from(shot2.data, 'base64'));
      }
    }
  } finally {
    try { if (ws) ws.close(); } catch (e) {}
    await sleep(300);
    if (edge.pid) {
      try { spawnSync('taskkill', [ '/PID', String(edge.pid), '/T', '/F' ], { stdio: 'ignore' }); } catch (e) {}
    }
  }
})().catch((err) => {
  console.error('FATAL', err && err.stack || err);
  process.exit(1);
});
