// Phone-size screenshots of the Configuration Mode dashboard for the docs (docs/images/dashboard-*.png),
// taken from tools/dashboard_preview.py (its fake API and sample data), so no board is needed.
//
//   node tools/dashboard_screenshots.mjs [OUT_DIR]     # default docs/images
//
// Needs Node.js 22+ (built-in WebSocket) and Chrome or Chromium (CHROME=/path/to/chrome to choose).
// Run it again after changing the dashboard (firmware/src/system/dashboard_html.h).
import { spawn } from 'node:child_process';
import fs from 'node:fs';
import path from 'node:path';

const root = path.resolve(path.dirname(new URL(import.meta.url).pathname), '..');
const outDir = path.resolve(process.argv[2] || path.join(root, 'docs/images'));
const PREVIEW_PORT = 8093, DEBUG_PORT = 9334;
const WIDTH = 390, HEIGHT = 844, SCALE = 2;  // an iPhone-size viewport

// Each shot: the preview's options, the page tab, and what to set on the page before the picture.
const SHOTS = [
  { name: 'setup-node-wired', role: 'NODE', set: [['seg', 'nodemode', 'Wired']] },
  { name: 'setup-node-wireless', role: 'NODE', set: [['seg', 'nodemode', 'Wireless'], ['seg', 'role', 'Leader']] },
  { name: 'setup-node-paired', role: 'NODE',
    set: [['seg', 'nodemode', 'Paired'], ['seg', 'role', 'Leader'], ['select', 'devtype', 'SO101_ARM']] },
  { name: 'setup-hub-bridge', role: 'HUB', set: [['seg', 'hubmode', 'Bridge']] },
  { name: 'setup-hub-monitor', role: 'HUB', set: [['seg', 'hubmode', 'Monitor']] },
  { name: 'setup-hub-dongle', role: 'HUB',
    set: [['seg', 'hubmode', 'Dongle'], ['input', 'dongssid', 'HomeWiFi'], ['input', 'dongpass', 'password']] },
  { name: 'setup-hub-hotspot', role: 'HUB', set: [['seg', 'hubmode', 'Hotspot']] },
  { name: 'tools-scan', role: 'NODE', tab: 'tools', set: [['click', 'scanbtn']], wait: 3000 },
  { name: 'tools-action', role: 'NODE', tab: 'tools', set: [['select', 'devtype', 'LEAP_HAND'], ['click', 'actstart']],
    wait: 5000, card: 'actcard' },
  { name: 'tools-teach', role: 'NODE', tab: 'tools', set: [['select', 'devtype', 'SO101_ARM'], ['select', 'tslot', '1'],
    ['click', 'tloop']], wait: 4000, card: 'actcard' },
  { name: 'device', role: 'NODE', tab: 'device', set: [] },
];

function chromePath() {
  if (process.env.CHROME) return process.env.CHROME;
  const mac = '/Applications/Google Chrome.app/Contents/MacOS/Google Chrome';
  if (fs.existsSync(mac)) return mac;
  return 'google-chrome';  // Linux; CHROME=chromium for Chromium
}
const sleep = ms => new Promise(r => setTimeout(r, ms));
async function waitFor(url, ms = 15000) {
  for (const end = Date.now() + ms; Date.now() < end; await sleep(200))
    try { if ((await fetch(url)).ok) return; } catch {}
  throw new Error(`no answer from ${url}`);
}

async function cdp(wsUrl) {
  const ws = new WebSocket(wsUrl);
  await new Promise((res, rej) => { ws.onopen = res; ws.onerror = rej; });
  let id = 0; const pending = new Map();
  ws.onmessage = e => { const m = JSON.parse(e.data); if (pending.has(m.id)) { pending.get(m.id)(m); pending.delete(m.id); } };
  const send = (method, params = {}) => new Promise((res, rej) => {
    const i = ++id; pending.set(i, m => m.error ? rej(new Error(`${method}: ${m.error.message}`)) : res(m.result));
    ws.send(JSON.stringify({ id: i, method, params }));
  });
  return { send, close: () => ws.close() };
}

// Runs in the page: set one control the way a user would, so the page's own handlers run.
const APPLY = `(([kind, id, value]) => {
  const el = document.getElementById(id);
  if (!el) return 'no element #' + id;
  if (kind === 'seg') {
    const b = [...el.querySelectorAll('button')].find(b => b.textContent.trim() === value);
    if (!b) return 'no button ' + value + ' in #' + id;
    b.click();
  } else if (kind === 'select' || kind === 'input') {
    el.value = value;
    el.dispatchEvent(new Event('input', { bubbles: true }));
    el.dispatchEvent(new Event('change', { bubbles: true }));
  } else if (kind === 'click') el.click();
  return 'ok';
})`;

async function shoot(shot) {
  const preview = spawn('python3', [path.join(root, 'tools/dashboard_preview.py'), '--port', String(PREVIEW_PORT),
    '--role', shot.role, '--board', 'c5', '--healthy'], { stdio: 'ignore' });
  try {
    await waitFor(`http://127.0.0.1:${PREVIEW_PORT}/`);
    const target = await (await fetch(`http://127.0.0.1:${DEBUG_PORT}/json/new?about:blank`, { method: 'PUT' })).json();
    const page = await cdp(target.webSocketDebuggerUrl);
    await page.send('Emulation.setDeviceMetricsOverride', { width: WIDTH, height: HEIGHT, deviceScaleFactor: SCALE, mobile: true });
    await page.send('Emulation.setEmulatedMedia', { features: [{ name: 'prefers-color-scheme', value: 'light' }] });
    await page.send('Page.enable');
    await page.send('Page.navigate', { url: `http://127.0.0.1:${PREVIEW_PORT}/#${shot.tab || 'setup'}` });
    await sleep(2000);
    for (const step of shot.set) {
      const r = await page.send('Runtime.evaluate', { expression: `${APPLY}(${JSON.stringify(step)})`, returnByValue: true });
      if (r.result.value !== 'ok') throw new Error(`${shot.name}: ${r.result.value}`);
      await sleep(300);
    }
    await sleep(shot.wait || 800);
    // Fit the picture to the page: the Save bar (fixed to the screen's bottom on a phone) goes into the
    // page flow, the viewport shrinks, and the page's own height is what's left.
    await page.send('Runtime.evaluate', { expression: `document.head.insertAdjacentHTML('beforeend',
      '<style>.savebar{position:static!important}main{padding-bottom:4px!important}</style>')` });
    await page.send('Emulation.setDeviceMetricsOverride', { width: WIDTH, height: 100, deviceScaleFactor: SCALE, mobile: true });
    await sleep(200);
    const h = await page.send('Runtime.evaluate', { expression: 'document.documentElement.scrollHeight', returnByValue: true });
    const height = h.result.value;
    await page.send('Emulation.setDeviceMetricsOverride', { width: WIDTH, height, deviceScaleFactor: SCALE, mobile: true });
    await sleep(300);
    // A shot with `card` is just that card, cut from the page.
    let clip;
    if (shot.card) {
      const r = await page.send('Runtime.evaluate', { returnByValue: true, expression:
        `(() => { const b = document.getElementById('${shot.card}').getBoundingClientRect();
          return { x: 0, y: Math.max(0, b.top - 8), width: ${WIDTH}, height: b.height + 16, scale: 1 }; })()` });
      clip = r.result.value;
    }
    const png = await page.send('Page.captureScreenshot', { format: 'png', ...(clip ? { clip } : {}) });
    const file = path.join(outDir, `dashboard-${shot.name}.png`);
    fs.writeFileSync(file, Buffer.from(png.data, 'base64'));
    console.log(`${path.relative(process.cwd(), file)} (${WIDTH}x${clip ? Math.round(clip.height) : height})`);
    page.close();
    await fetch(`http://127.0.0.1:${DEBUG_PORT}/json/close/${target.id}`);
  } finally {
    preview.kill();
    await sleep(300);
  }
}

fs.mkdirSync(outDir, { recursive: true });
const profile = fs.mkdtempSync(path.join(fs.realpathSync(process.env.TMPDIR || '/tmp'), 'cereb-shots-'));
const chrome = spawn(chromePath(), ['--headless=new', '--disable-gpu', '--hide-scrollbars', '--no-first-run',
  `--remote-debugging-port=${DEBUG_PORT}`, `--user-data-dir=${profile}`, 'about:blank'], { stdio: 'ignore' });
try {
  await waitFor(`http://127.0.0.1:${DEBUG_PORT}/json/version`);
  for (const shot of SHOTS) await shoot(shot);
} finally {
  chrome.kill();
  await sleep(500);
  fs.rmSync(profile, { recursive: true, force: true });
}
