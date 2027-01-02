#!/usr/bin/env node
// Run with Playwright and Chrome installed: node xdesk/webtest/cursor-test.js
// Compare visible pixels, not a cursor CSS declaration which the host may rescale.
'use strict';
const assert = require('node:assert/strict');
const path = require('node:path');
const { chromium } = require('playwright');
const web = path.resolve(__dirname, '../../lorie-app/src/main/assets/web');

async function connect(page) {
  page.setDefaultTimeout(5000);
  await page.route('https://desk.test/**', route => {
    const file = new URL(route.request().url()).pathname.slice(1) || 'index.html';
    if (!['index.html', 'xdesx.js', 'xdesx.css', 'manifest.webmanifest', 'awake.mp4'].includes(file)) return route.abort();
    return route.fulfill({ path: path.join(web, file) });
  });
  let phone;
  const actions = [];
  const mode = n => phone.send(Buffer.from([14, 0, 0, 0, 1, n]));
  await page.routeWebSocket('**/ws', ws => {
    phone = ws;
    ws.onMessage(m => {
      if (typeof m !== 'string') {
        if (m[0] === 27) actions.push(m[5]);
        if (m[0] === 24) actions.push(m.subarray(5).toString());
        return;
      }
      if (JSON.parse(m).action) actions.push(JSON.parse(m).action);
      if (!JSON.parse(m).hello) return;
      ws.send(JSON.stringify({ status: 'ok', view: false, w: 2504, h: 1362 }));
      const fmt = Buffer.from([1, 0, 0, 0, 8, 0x68, 0x32, 0x36, 0x34, 0, 0, 0, 0]);
      fmt.writeUInt16BE(2504, 9); fmt.writeUInt16BE(1362, 11);
      ws.send(fmt);
      mode(3);
    });
  });
  await page.goto('https://desk.test/');
  await page.waitForSelector('#canvas.on');
  return { phone, actions, mode };
}

async function check(browser, dpr) {
  const page = await browser.newPage({ viewport: { width: 2504 / dpr, height: 1362 / dpr }, deviceScaleFactor: dpr });
  const { phone, actions, mode } = await connect(page);
  await page.keyboard.press('a');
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
  const tools = page.locator('#tools');
  await page.hover('#handle');
  // Stay past the old 350 ms auto-open interval, including after releasing mouse capture.
  await page.waitForTimeout(600);
  assert.equal(await tools.isVisible(), false, 'hover must not open the toolbar');
  await page.evaluate(() => document.dispatchEvent(new Event('pointerlockchange')));
  assert.equal(await tools.isVisible(), false, 'unlock must not open the toolbar');
  await page.click('#handle');
  await tools.waitFor();
  assert.equal((await tools.boundingBox()).y, 50);
  assert.equal(await page.locator('#b-home').count(), 0);
  assert.equal(await page.isVisible('#b-kbd'), false);
  assert.equal(await page.isVisible('#b-window'), false);
  await page.click('#b-back');
  phone.send(JSON.stringify({ appFullscreen: true }));
  await page.waitForSelector('#b-window');
  await page.click('#b-full');
  await page.waitForSelector('#b-full.on');
  await page.click('#b-window');
  phone.send(JSON.stringify({ appFullscreen: false }));
  await page.waitForSelector('#b-window', { state: 'hidden' });
  assert.ok(await page.isVisible('#b-full.on'), 'restoring the app keeps browser fullscreen');
  await page.click('#b-full');
  await page.waitForSelector('#b-full:not(.on)');
  assert.deepEqual(actions, ['a', 1, 'returnWindow']);
  await page.mouse.click(100, 200);
  assert.equal(await tools.isVisible(), false);
  await page.click('#handle');
  await tools.waitFor();
  phone.send(JSON.stringify({ status: 'control', view: true }));
  await page.waitForSelector('#tools:not(.control)');
  phone.send(JSON.stringify({ appFullscreen: true }));
  await page.locator('#b-window').dispatchEvent('click');
  assert.deepEqual(await tools.locator('button:visible').evaluateAll(bs => bs.map(b => b.id)),
    ['b-full', 'b-sound', 'b-quit']);
  assert.deepEqual(actions, ['a', 1, 'returnWindow']);
  mode(1);
  await mouse.waitFor({ state: 'hidden' });
  await page.close();
  console.log('PASS web toolbar and cursor, 2504 × 1362 at DPR ' + dpr);
}

async function checkKeyboard(browser, userAgent, hasTouch, keyboard) {
  const page = await browser.newPage({ userAgent, hasTouch });
  // A mouse can be primary even when a touchscreen is present.
  await page.addInitScript(() => Object.defineProperty(navigator, 'maxTouchPoints', { value: 5 }));
  const { phone } = await connect(page);
  await page.click('#handle');
  assert.equal(await page.isVisible('#b-kbd'), keyboard);
  assert.ok(await page.isVisible('#b-touch'));
  if (keyboard) {
    await page.click('#b-kbd');
    assert.ok(await page.locator('#kbd').evaluate(el => el === document.activeElement));
  }
  phone.send(JSON.stringify({ status: 'control', view: true }));
  await page.waitForSelector('#tools:not(.control)');
  assert.equal(await page.isVisible('#b-kbd'), false);
  console.log('PASS keyboard visibility and view-only mode', userAgent, { hasTouch, keyboard });
  await page.close();
}

(async () => {
  const browser = await chromium.launch({ channel: 'chrome' });
  try {
    for (const dpr of [1, 2]) await check(browser, dpr);
    await checkKeyboard(browser, 'Mozilla/5.0 (Windows NT 10.0)', false, false);
    await checkKeyboard(browser, 'Mozilla/5.0 (Windows NT 10.0)', true, true);
    await checkKeyboard(browser, 'Mozilla/5.0 (Macintosh; Intel Mac OS X)', false, true);
    await checkKeyboard(browser, 'Mozilla/5.0 (Linux; Android 14)', true, true);
  }
  finally { await browser.close(); }
})().catch(error => { console.error(error); process.exitCode = 1; });
