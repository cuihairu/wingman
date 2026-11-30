// capture-config-gifs.mjs — settings-toggle off/on screenshots and toggle GIF pipeline
//
// Purpose: render the boolean settings toggles on the apps/gui settings page, capture an off/on
// screenshot pair plus a looping toggle GIF for each, into docs/public/config-effects/, for the
// docs "config toggle effects" bilingual page to embed.
// Rerunnable and doubles as a regression: re-executing regenerates everything with a fixed
// viewport/fixed initial state, so settings-page layout or toggle semantic changes show up
// as artifact diffs.
//
// Prerequisites:
//   1. Start the GUI dev server: cd apps/gui && npm run dev (default http://localhost:5173)
//   2. playwright-core: cd apps/gui && npm i -D playwright-core
//   3. Local chromium: by default uses the platform chrome under ~/.cache/ms-playwright/chromium-*,
//      overridable via CHROME_PATH; must support headless (--no-sandbox).
//   4. GIF assembly: ImageMagick `magick` or ffmpeg (automatic fallback).
//
// Env vars: GUI_DEV_URL (default http://localhost:5173), OUT_DIR (default repo docs/public/config-effects),
//          CHROME_PATH, MAGICK_BIN, FFMPEG_BIN, DWELL_MS (dwell per state in ms, default 1000).
import { createRequire } from 'node:module';
import fs from 'node:fs';
import path from 'node:path';
import os from 'node:os';
import { execFileSync } from 'node:child_process';

// Resolve playwright-core: walk up node_modules from the script directory; print install guidance when missing.
let chromium;
try {
  ({ chromium } = createRequire(import.meta.url)('playwright-core'));
} catch (e) {
  console.error('[capture-config-gifs] playwright-core not found; run: cd apps/gui && npm i -D playwright-core');
  process.exit(2);
}

// Toggle manifest: one-to-one with the boolean settings toggles in src/routes/settings/+page.svelte.
// Labels must stay in sync with the (kept-Chinese) form-label text, since they are used as DOM matchers.
const SWITCHES = [
  { key: 'auto-reconnect', label: '自动重连' }, // i18n-keep
  { key: 'auto-start', label: '启动后自动加载当前配置脚本' }, // i18n-keep
  { key: 'minimize-to-tray', label: '启动时最小化到托盘' }, // i18n-keep
  { key: 'challenge-auth', label: 'Challenge 注册鉴权（A3-P2）' }, // i18n-keep
];

const BASE = process.env.GUI_DEV_URL || 'http://localhost:5173';
const OUT_DIR = path.resolve(process.env.OUT_DIR || path.join(import.meta.dirname, '..', '..', '..', 'docs', 'public', 'config-effects'));
const DWELL_MS = Number(process.env.DWELL_MS || 1000);

function findChrome() {
  if (process.env.CHROME_PATH) return process.env.CHROME_PATH;
  const roots = [
    path.join(os.homedir(), '.cache', 'ms-playwright'),
    process.env.PLAYWRIGHT_BROWSERS_PATH || '',
  ].filter(Boolean);
  const executables = {
    darwin: ['chrome-mac/Chromium.app/Contents/MacOS/Chromium', 'chrome-mac-arm/Chromium.app/Contents/MacOS/Chromium'],
    linux: ['chrome-linux64/chrome', 'chrome-linux/chrome'],
    win32: ['chrome-win64/chrome.exe', 'chrome-win/chrome.exe'],
  };
  for (const root of roots) {
    if (!fs.existsSync(root)) continue;
    const directories = fs.readdirSync(root)
      .filter((entry) => entry.startsWith('chromium-'))
      .sort()
      .reverse();
    for (const directory of directories) {
      for (const relativePath of executables[process.platform] ?? []) {
        const executable = path.join(root, directory, relativePath);
        if (fs.existsSync(executable)) return executable;
      }
    }
  }
  return null;
}

function gifBin() {
  const magick = process.env.MAGICK_BIN || 'magick';
  const ffmpeg = process.env.FFMPEG_BIN || 'ffmpeg';
  try { execFileSync(magick, ['-version'], { stdio: 'ignore' }); return { bin: magick, kind: 'magick' }; } catch {}
  try { execFileSync(ffmpeg, ['-version'], { stdio: 'ignore' }); return { bin: ffmpeg, kind: 'ffmpeg' }; } catch {}
  return null;
}

function makeGif(gif, off, on, bin) {
  const hold = String(Math.round(DWELL_MS / 10)); // ImageMagick delay unit = 1/100s
  const frames = [off, on, off, on]; // off->on round-trip loop to emphasize the toggle
  if (bin.kind === 'magick') {
    const args = frames.flatMap((f) => ['-delay', hold, f]).concat(['-loop', '0', gif]);
    execFileSync(bin.bin, args, { stdio: 'ignore' });
  } else {
    const inputs = [];
    for (let i = 0; i < frames.length; i++) inputs.push('-loop', '1', '-t', String(DWELL_MS / 1000), frames[i]);
    const fc = frames.map((_, i) => `[${i}]`).join('');
    execFileSync(bin.bin, [
      '-y', ...inputs,
      '-filter_complex', `${fc}concat=n=${frames.length}:v=1:a=0,split[s0][s1];[s0]palettegen[p];[s1][p]paletteuse`,
      '-loop', '0', gif,
    ], { stdio: 'ignore' });
  }
}

async function main() {
  const chrome = findChrome();
  if (!chrome) { console.error('[capture-config-gifs] local chromium not found (~/.cache/ms-playwright)'); process.exit(3); }
  const gif = gifBin();
  if (!gif) { console.error('[capture-config-gifs] magick or ffmpeg not found'); process.exit(4); }

  fs.mkdirSync(OUT_DIR, { recursive: true });
  const browser = await chromium.launch({ executablePath: chrome, headless: true, args: ['--no-sandbox'] });
  const page = await browser.newPage({ viewport: { width: 1200, height: 900 } });

  for (const sw of SWITCHES) {
    // Deterministic initial state: all booleans off, then reload (Svelte store initializes from localStorage).
    await page.goto(BASE + '/#/settings', { waitUntil: 'domcontentloaded' });
    await page.evaluate(() => {
      localStorage.setItem('wingman-settings', JSON.stringify({
        ipcEndpoint: 'wingman', orchestratorUrl: 'http://localhost:9527',
        autoReconnect: false, autoStart: false, minimizeOnStart: false,
        logLevel: 'info', theme: 'dark',
      }));
    });
    await page.reload({ waitUntil: 'networkidle' });

    const xpath = `//div[contains(@class,'form-group')][.//span[contains(@class,'form-label')][normalize-space()='${sw.label}']]`;
    const row = page.locator(`xpath=${xpath}`);
    await row.waitFor({ state: 'visible', timeout: 10000 });
    await row.scrollIntoViewIfNeeded();

    const offPng = path.join(OUT_DIR, `${sw.key}-off.png`);
    const onPng = path.join(OUT_DIR, `${sw.key}-on.png`);
    const gifPng = path.join(OUT_DIR, `${sw.key}.gif`);

    await row.screenshot({ path: offPng });

    const cb = row.locator('input[type="checkbox"]');
    const before = await cb.isChecked();
    await cb.click(); // click the checkbox directly to hit the toggle itself
    await page.waitForTimeout(400); // Svelte reactivity + repaint
    const after = await cb.isChecked();
    if (before === after) {
      throw new Error(`${sw.key}: toggle state did not flip after click (before=${before}, after=${after})`);
    }
    await row.screenshot({ path: onPng });

    makeGif(gifPng, offPng, onPng, gif);
    console.log(`[capture-config-gifs] ${sw.key}: off/on/gif -> ${path.basename(offPng)} / ${path.basename(onPng)} / ${path.basename(gifPng)}`);
  }

  await browser.close();
  console.log(`[capture-config-gifs] done, output dir: ${OUT_DIR}`);
}

main().catch((e) => { console.error('[capture-config-gifs] failed:', e); process.exit(1); });
