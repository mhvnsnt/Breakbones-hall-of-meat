// Interactive screenshot driver for Breakbones (Playwright, headless Chromium).
// Usage: node shots.mjs <baseUrl> <outPrefix> <mode: baseline|upgraded>
import { chromium } from 'playwright';
const [url, prefix, mode] = process.argv.slice(2);
const browser = await chromium.launch({ args: ['--disable-dev-shm-usage', '--no-sandbox', '--use-gl=swiftshader'] });
const ctx = await browser.newContext({ ignoreHTTPSErrors: true, viewport: { width: 1280, height: 800 } });
const page = await ctx.newPage();
const errors = [];
page.on('pageerror', e => errors.push('PAGEERROR: ' + String(e.message).slice(0, 200)));
page.on('console', m => { if (m.type() === 'error') errors.push('CONSOLE: ' + m.text().slice(0, 200)); });
await page.goto(url, { waitUntil: 'load', timeout: 45000 });
await page.waitForTimeout(5000);
await page.screenshot({ path: `${prefix}-1-menu.png` });
console.log('shot1 menu done');

// Open Drop Zones (location select)
try {
  await page.getByRole('button', { name: /Drop Zones/i }).click({ timeout: 4000 });
  await page.waitForTimeout(1200);
  await page.screenshot({ path: `${prefix}-2-locations.png` });
  console.log('shot2 locations done');
  // pick the first spot card button if present, else close
  const closeBtn = page.locator('button').filter({ hasText: /✕|Close/i }).first();
  if (await closeBtn.count()) await closeBtn.click().catch(() => {});
  await page.waitForTimeout(600);
} catch (e) { console.log('locations step failed: ' + String(e.message).slice(0, 160)); }

// Drive forward to build speed, then BAIL
await page.keyboard.down('w');
await page.waitForTimeout(1800);
await page.keyboard.up('w');
await page.keyboard.press('b');
await page.waitForTimeout(700);
await page.keyboard.press('2'); // spread eagle pose
await page.waitForTimeout(1600);
await page.screenshot({ path: `${prefix}-3-midcrash.png` });
console.log('shot3 midcrash done');

// Let the crash settle (get-up or results screen)
await page.waitForTimeout(7000);
await page.screenshot({ path: `${prefix}-4-settled.png` });
console.log('shot4 settled done');
console.log(JSON.stringify({ title: await page.title().catch(() => ''), errors: errors.slice(0, 6) }));
await browser.close();
