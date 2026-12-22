#!/usr/bin/env node
// Run with Playwright and Chrome installed: node xdesk/webtest/cursor-test.js
// Compare visible pixels, not a cursor CSS declaration which the host may rescale.
'use strict';
const assert = require('node:assert/strict');
const path = require('node:path');
const { chromium } = require('playwright');
const web = path.resolve(__dirname, '../../lorie-app/src/main/assets/web');

async function check(browser, dpr) {
  const page = await browser.newPage({ viewport: { width: 2504 / dpr, height: 1362 / dpr }, deviceScaleFactor: dpr });
  page.setDefaultTimeout(5000);
  await page.route('https://desk.test/**', route => {
    const file = new URL(route.request().url()).pathname.slice(1) || 'index.html';
    if (!['index.html', 'xdesx.js', 'xdesx.css', 'manifest.webmanifest', 'awake.mp4'].includes(file)) return route.abort();
    return route.fulfill({ path: path.join(web, file) });
  });
  let phone;
  const mode = n => phone.send(Buffer.from([14, 0, 0, 0, 1, n]));
  await page.routeWebSocket('**/ws', ws => {
    phone = ws;
    ws.onMessage(m => {
      if (typeof m !== 'string' || !JSON.parse(m).hello) return;
      ws.send(JSON.stringify({ status: 'ok', view: false, w: 2504, h: 1362 }));
      const fmt = Buffer.from([1, 0, 0, 0, 8, 0x68, 0x32, 0x36, 0x34, 0, 0, 0, 0]);
      fmt.writeUInt16BE(2504, 9); fmt.writeUInt16BE(1362, 11);
      ws.send(fmt);
      mode(3);
    });
  });
  await page.goto('https://desk.test/');
  await page.waitForSelector('#canvas.on');
  await page.mouse.move(400, 290);
  // Asymmetric, off-centre hotspot. Bake the same sprite into a still video
  // frame first, then deliver it separately for absolute mouse placement.
  const shape = await page.evaluate(d => {
    const tile = document.createElement('canvas');
    tile.width = 24; tile.height = 24;
    const p = tile.getContext('2d');
    p.fillRect(1, 1, 4, 22); p.fillRect(1, 1, 15, 6);
    const ctx = document.getElementById('canvas').getContext('2d');
    ctx.fillStyle = 'white'; ctx.fillRect(0, 0, 2504, 1362);
    ctx.drawImage(tile, 400 * d - 2, 290 * d - 4);
    return { cursor: tile.toDataURL(), x: 2, y: 4 };
  }, dpr);
  const clip = { x: 390, y: 280, width: 50, height: 50 };
  const pad = await page.screenshot({ clip });
  await page.evaluate(() => document.getElementById('canvas').getContext('2d').fillRect(0, 0, 2504, 1362));
  phone.send(JSON.stringify(shape));
  mode(1);
  const mouse = page.locator('#mouse');
  await mouse.waitFor({ state: 'visible' });
  assert.equal(await page.locator('#stage').evaluate(el => getComputedStyle(el).cursor), 'none');
  assert.ok(pad.equals(await page.screenshot({ clip })), 'mouse differs from video cursor at DPR ' + dpr);
  mode(3);
  await mouse.waitFor({ state: 'hidden' });
  mode(1);
  await page.setViewportSize({ width: 1252, height: 800 });
  await page.mouse.move(200, 300);
  await page.waitForFunction(() => document.getElementById('mouse').getBoundingClientRect().width === 12);
  assert.deepEqual(await mouse.boundingBox(), { x: 199, y: 298, width: 12, height: 12 });
  phone.send(JSON.stringify({ status: 'control', view: true }));
  mode(1);
  await mouse.waitFor({ state: 'hidden' });
  await page.close();
  console.log('PASS web cursor, 2504 × 1362 at DPR ' + dpr);
}

(async () => {
  const browser = await chromium.launch({ channel: 'chrome' });
  try { for (const dpr of [1, 2]) await check(browser, dpr); }
  finally { await browser.close(); }
})().catch(error => { console.error(error); process.exitCode = 1; });
