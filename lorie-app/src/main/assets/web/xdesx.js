// xdesx web display. The phone serves this page; the WebSocket at /ws says hello (JSON), then carries the
// wireless display protocol of receiver/PROTOCOL.md, one protocol message per WebSocket message, plus input messages back.
// Video: WebCodecs where the browser has it (WebKit also on plain HTTP, others only on localhost and https), otherwise
// MSE with fragmented MP4 made here. Once WebRTC connects, the phone sends the video over it (UDP) instead.
'use strict';
(() => {

// ---------------------------------------------------------------- text
const zh = /^zh/i.test(navigator.language || '');
document.documentElement.lang = zh ? 'zh' : 'en';
const T = zh ? {
  title: '连接手机', connecting: '正在连接手机…',
  foot: '画面和声音走这个页面 · 同一时间只连一个浏览器',
  busy: n => `手机正在投屏到 ${n || '别的设备'}，结束后会自动连上`,
  closed: '请在手机上打开 xdesx，打开后会自动连上', version: '手机上的 xdesx 版本不对，请更新', lost: '连接断开，正在重连…',
  noVideo: '这个浏览器不能播放 H.264 视频流，请换 Safari、Chrome、Edge 或 Firefox', connect: '连接',
  noteHttp: '提示：添加到主屏幕后，可以像 App 一样全屏使用。',
  full: '全屏', exitFull: '退出网页全屏', window: '返回窗口', kbd: '键盘', sound: '开启声音', audioReady: '声音已开启', quit: '断开', soundOn: '点一下画面，打开声音并保持屏幕常亮',
  back: '后退', tools: '工具', finger: '触屏', trackpad: '触控板',
  askControl: '要在这里操作桌面，请在手机的「更多 → 无线显示」里打开「允许它操作桌面」', control: '现在可以在这里操作桌面了',
  fingerHint: '触屏：点哪里就操作哪里，滑动滚动，长按是右键，长按再拖是拖动', trackpadHint: '触控板：单指移动光标，轻点是左键，双指轻点是右键，双指滑动滚动',
  backBlocked: '要离开，请点顶部的箭头，再点「断开」', bye: '已断开。', reconnect: '重新连接',
  lockHint: '点一下画面锁定鼠标，按 Esc 解锁', ended: '手机结束了投屏',
  noPicture: '连上了手机，但几次都没有画面，已停止重连。看一下手机上 xdesx 的提示。',
} : {
  title: 'Connect to the phone', connecting: 'Connecting to the phone…',
  foot: 'Picture and sound go through this page · one browser at a time',
  busy: n => `The phone is streaming to ${n || 'another device'}; this connects when it ends`,
  closed: 'Open xdesx on the phone; this connects once it is open', version: 'xdesx on the phone does not match, update it', lost: 'Connection lost, reconnecting…',
  noVideo: 'This browser cannot play an H.264 stream. Try Safari, Chrome, Edge or Firefox', connect: 'Connect',
  noteHttp: 'Tip: add this page to the home screen to use it full screen like an app.',
  full: 'Full screen', exitFull: 'Exit browser full screen', window: 'Restore window', kbd: 'Keyboard', sound: 'Enable sound', audioReady: 'Sound enabled', quit: 'Disconnect', soundOn: 'Tap the picture to turn on sound and keep the screen on',
  back: 'Back', tools: 'Tools', finger: 'Touch', trackpad: 'Trackpad',
  askControl: 'To use the desktop from here, turn on "Let it use the desktop" on the phone, under More, Wireless display', control: 'You can use the desktop from here now',
  fingerHint: 'Touch: tap what you want, swipe to scroll, hold for a right click, hold and move to drag', trackpadHint: 'Trackpad: one finger moves the pointer, tap to click, two fingers tap for a right click or scroll',
  backBlocked: 'To leave, tap the top arrow, then Disconnect', bye: 'Disconnected.', reconnect: 'Connect again',
  lockHint: 'Click the picture to capture the mouse, Esc to release', ended: 'The phone ended the stream',
  noPicture: 'Connected several times without a picture, so this stopped trying. Look at xdesx on the phone.',
};

// ---------------------------------------------------------------- protocol
const VIDEO_FORMAT = 1, VIDEO_FRAME = 2, AUDIO_FORMAT = 3, AUDIO_DATA = 4, PING = 5, BYE = 6, SIZE = 7, KEY_FRAME = 8, TIME = 9;
const INPUT_MODE = 14;
const IN_MOVE = 20, IN_BUTTON = 21, IN_KEY = 23, IN_TEXT = 24, IN_ABS = 25, IN_ANDROID = 27, IN_SCROLL_FINE = 33, IN_TOUCH = 34, IN_TOUCH_MODE = 35;

const $ = id => document.getElementById(id);
const stage = $('stage'), video = $('video'), rtcVideo = $('rtc'), canvas = $('canvas'), kbd = $('kbd');
// Render feedback on the receiving screen, independent of the video frame rate.
const tip = document.createElement('div');
tip.id = 'finger-tip';
tip.hidden = true;
stage.appendChild(tip);
function hideTip() { if (!tip.hidden) tip.hidden = true; }
function pointTip(e) {
  tip.style.transform = 'translate3d(' + (e.clientX - 6) + 'px,' + (e.clientY - 6) + 'px,0)';
}
const tools = $('tools'), handle = $('handle');
const panel = $('panel'), statusEl = $('status'), awake = $('awake'), noteEl = $('note');
const connectBtn = $('b-connect'), bar = $('bar'), hint = $('hint');
const titleEl = $('title'), footEl = $('foot');

let pageVersion = null;
let ws = null, live = false, quitting = false, retryTimer = 0, retryDelay = 1500;
// Keepalive without timers, which hidden tabs run once a minute: answer what the phone sends (item 10)
let lastSent = 0;
// Sessions in a row that ended before any picture: stop after 3 rather than reconnecting forever
let gotPicture = false, noPicture = 0;
// The phone takes no input from here until its user allows it
let viewOnly = true, appFullscreen = false;
let player = null, sound = null, streamW = 0, streamH = 0;

const store = {
  get(k) { try { return localStorage.getItem('xdesx.' + k); } catch (e) { return null; } },
  set(k, v) { try { localStorage.setItem('xdesx.' + k, v); } catch (e) { /* private mode: another id next time */ } },
};

function browserId() {
  let id = store.get('id');
  if (!/^[0-9a-f]{32}$/.test(id || '')) {
    const b = new Uint8Array(16);
    (window.crypto || window.msCrypto).getRandomValues(b);
    id = Array.from(b, x => x.toString(16).padStart(2, '0')).join('');
    store.set('id', id);
  }
  return id;
}

const iPad = /iPad/.test(navigator.userAgent) || (/Macintosh/.test(navigator.userAgent) && navigator.maxTouchPoints > 1);
function browserName() {
  const u = navigator.userAgent;
  const dev = iPad ? 'iPad' : /iPhone/.test(u) ? 'iPhone' : /Android/.test(u) ? 'Android'
    : /Mac OS X/.test(u) ? 'Mac' : /Windows/.test(u) ? 'Windows' : /CrOS/.test(u) ? 'ChromeOS' : /Linux/.test(u) ? 'Linux' : 'Browser';
  const br = /Edg\//.test(u) ? 'Edge' : /Firefox\//.test(u) ? 'Firefox' : /Chrome\//.test(u) ? 'Chrome' : /Safari\//.test(u) ? 'Safari' : '';
  return br ? dev + ' ' + br : dev;
}
const apple = /Mac|iPad|iPhone/.test(navigator.platform || navigator.userAgent);

const pixelRatio = () => Math.min(devicePixelRatio || 1, 3);
// The page's area in device pixels. The phone makes the desktop in this shape, so the picture fills the page
function pageSize() {
  let w = innerWidth, h = innerHeight;
  // The video alone fills the screen, whose sides iPadOS gives as held upright. A browser in a window of its own, narrower
  // than the screen, keeps the page's shape: whether its video leaves the window is not known
  if (rtcVideo.webkitDisplayingFullscreen && (w === screen.width || w === screen.height)) {
    const wide = w > h;
    [h, w] = [screen.width, screen.height].sort((a, b) => wide ? a - b : b - a);
  }
  return [Math.round(w * pixelRatio()), Math.round(h * pixelRatio())];
}

function show(text, opts = {}) {
  panel.classList.remove('hidden');
  statusEl.textContent = text;
  connectBtn.classList.toggle('hidden', !opts.button);
  connectBtn.textContent = opts.button || '';
}

function send(type, payload) {
  if (!ws || ws.readyState !== 1 || (viewOnly && type >= IN_MOVE)) return;
  const n = payload ? payload.byteLength : 0;
  const b = new Uint8Array(5 + n);
  const v = new DataView(b.buffer);
  v.setUint8(0, type);
  v.setUint32(1, n);
  if (n) b.set(payload instanceof Uint8Array ? payload : new Uint8Array(payload), 5);
  ws.send(b.buffer);
  lastSent = performance.now();
}

// ---------------------------------------------------------------- connection
// again: by itself. Otherwise the user opened or returned to this page, and an older one of this browser gives way
function connect(again) {
  clearTimeout(retryTimer);
  if (ws) { try { ws.onclose = null; ws.close(); } catch (e) { /* gone */ } }
  quitting = false;
  live = false;
  show(T.connecting);
  const proto = location.protocol === 'https:' ? 'wss:' : 'ws:';
  ws = new WebSocket(proto + '//' + location.host + '/ws');
  ws.binaryType = 'arraybuffer';
  let lastStatus = null;
  ws.onopen = () => {
    const [w, h] = pageSize();
    ws.send(JSON.stringify({ hello: 1, id: browserId(), name: browserName(), w, h, dpr: pixelRatio(), hevc: webCodecsHevc && (!rtcUsable || rtcHevc), rtc: rtcUsable, retry: again === true, hidden: document.hidden }));
  };
  ws.onmessage = e => {
    if (typeof e.data === 'string') {
      let m;
      try { m = JSON.parse(e.data); } catch (x) { return; }
      if (m.rtc) { openRtc(m.rtc); return; }
      if (m.cursor) { setCursor(m); return; }
      if (typeof m.appFullscreen === 'boolean') { showWindowAction(m.appFullscreen); return; }
      if (m.status === 'control') { setControl(!m.view); flash(m.view ? T.askControl : T.control, 4000); return; }
      lastStatus = m.status;
      onStatus(m);
    } else if (live) {
      onMessage(new DataView(e.data));
      // The phone sends at least every 100 ms while streaming: answer from here, a hidden tab's timers may not run
      if (performance.now() - lastSent > 1500) send(PING);
    }
  };
  ws.onclose = () => {
    const wasLive = live;
    live = false;
    stopSession();
    if (quitting) return;
    if (lastStatus === 'version') { show(T.version, { button: T.reconnect }); return; }
    if (lastStatus === 'busy' || lastStatus === 'closed') { retryLater(5000); return; }
    // Connected but never a picture, again and again: the phone has a lasting problem, stop and say so
    if (wasLive && !gotPicture && ++noPicture >= 3) { noPicture = 0; show(T.noPicture, { button: T.reconnect }); return; }
    show(wasLive ? T.lost : T.connecting);
    retryLater(retryDelay);
    retryDelay = Math.min(retryDelay * 1.5, 8000);
  };
}

function retryLater(ms) {
  clearTimeout(retryTimer);
  retryTimer = setTimeout(() => { if (!document.hidden) connect(true); else retryLater(1000); }, ms);
}

function onStatus(m) {
  switch (m.status) {
    case 'busy': show(T.busy(m.name)); break;
    case 'closed': show(T.closed); break;
    case 'version': show(T.version); break;
    // An ending that reconnecting would not help (no injector, no display, no foreground service)
    case 'ended': quitting = true; show(m.reason || T.ended, { button: T.reconnect }); break;
    case 'ok':
      // xdesx was updated while this page stayed open: its page may no longer fit
      if (m.version) {
        if (pageVersion && m.version !== pageVersion) { location.reload(); return; }
        pageVersion = m.version;
      }
      streamW = m.w; streamH = m.h;
      retryDelay = 1500;
      gotPicture = false;
      startSession(!m.view);
      break;
  }
}

connectBtn.addEventListener('click', () => { retryDelay = 1500; connect(); });

// ?debug: statistics on screen, and sent to the phone as text messages (it ignores them, a test server logs them)
const DEBUG = /[?&]debug\b/.test(location.search);
const stats = { path: '', framesIn: 0, keys: 0, configs: 0, decoded: 0, errors: 0, lastError: '', audio: 0 };
// Latency in ms, medians over each second, only with ?debug. The phone's clock is the frames' timestamps (capture), its
// offset from this one comes from TIME messages, keeping the sample with the shortest round trip, as NTP does.
// rttMs: to the phone and back. arriveMs: capture to here (encoding, sending, network). decodeMs: here to handed to the
// display. totalMs: capture to handed to the display. The monitor's own delay comes on top and cannot be seen from here.
const lat = { times: [], arrivals: new Map(), arrive: [], decode: [], total: [], input: [], inputAt: 0, lastInput: 0, bytes: 0, shown: 0, shownAt: 0, gap: 0, pts: 0, sourceGap: 0 };
function askTime() {
  const b = new DataView(new ArrayBuffer(8));
  b.setFloat64(0, performance.now());
  send(TIME, new Uint8Array(b.buffer));
}
function onTime(v) {
  const t0 = v.getFloat64(5), t1 = performance.now();
  const phone = Number(v.getBigUint64(13)) / 1000;
  lat.times.push({ rtt: t1 - t0, offset: phone - (t0 + t1) / 2 });
  if (lat.times.length > 16) lat.times.shift();
}
function bestTime() { return lat.times.reduce((a, b) => !a || b.rtt < a.rtt ? b : a, null); }
// How long ago the phone captured this frame, at the moment `at` on this page's clock
function ageOf(pts, at) { const t = bestTime(); return t ? at - (pts / 1000 - t.offset) : null; }
function noteArrival(pts) {
  const now = performance.now();
  if (lat.pts) lat.sourceGap = Math.max(lat.sourceGap, pts - lat.pts);
  lat.pts = pts;
  lat.arrivals.set(pts, now);
  if (lat.arrivals.size > 240) lat.arrivals.delete(lat.arrivals.keys().next().value);
  const age = ageOf(pts, now);
  if (age !== null) lat.arrive.push(age);
}
// inputMs: from the first move after a pause to the next frame shown. Only what the desktop answers shows up: the pointer
// itself is the computer's, so moving over an empty area makes no frame. Ignored if nothing came within a second.
function noteInput() {
  const now = performance.now();
  if (now - lat.lastInput > 400) lat.inputAt = now;
  lat.lastInput = now;
}
function noteShown(pts, at) {
  lat.shown++;
  if (lat.shownAt) lat.gap = Math.max(lat.gap, at - lat.shownAt);
  lat.shownAt = at;
  if (lat.inputAt && at >= lat.inputAt) {
    // A frame captured before the move reached the phone cannot be the answer to it
    const t = bestTime();
    if (at - lat.inputAt >= 1000) lat.inputAt = 0;
    else if (t && pts / 1000 - t.offset >= lat.inputAt + t.rtt / 2) { lat.input.push(at - lat.inputAt); lat.inputAt = 0; }
  }
  const came = lat.arrivals.get(pts);
  if (came === undefined) return;
  lat.arrivals.delete(pts);
  lat.decode.push(at - came);
  const age = ageOf(pts, at);
  if (age !== null) lat.total.push(age);
}
function noteRtcShown(clock, m) {
  const at = m.expectedDisplayTime || performance.now();
  for (const pts of lat.arrivals.keys()) if (rtpClock(pts) === clock) { noteShown(pts, at); return; }
}
function median(a) {
  if (!a.length) return null;
  const s = a.slice().sort((x, y) => x - y);
  a.length = 0;
  return Math.round(s[s.length >> 1]);
}
// Kept across seconds: going to the Copy button makes no frames, so a per-second value would always read null there
function recentMedian(a) {
  if (a.length > 20) a.splice(0, a.length - 20);
  if (!a.length) return null;
  const s = a.slice().sort((x, y) => x - y);
  return Math.round(s[s.length >> 1]);
}
function noteError(e) { stats.errors++; stats.lastError = String(e && e.message || e).slice(0, 160); }
let debugEl = null;
function copyText(text, button) {
  const done = () => { button.textContent = 'Copied'; setTimeout(() => { button.textContent = 'Copy'; }, 1200); };
  if (navigator.clipboard && window.isSecureContext) { navigator.clipboard.writeText(text).then(done, () => {}); return; }
  // Plain HTTP has no clipboard API
  const t = document.createElement('textarea');
  t.value = text;
  document.body.appendChild(t);
  t.select();
  try { if (document.execCommand('copy')) done(); } catch (e) { /* the text stays selectable */ }
  t.remove();
}
function debugTick() {
  if (player && player.extra) Object.assign(stats, player.extra());
  Object.assign(stats, { path: rtc && rtc.shown !== null ? 'webrtc' : player ? player.name : '' }, rtc ? rtc.info : null);
  const best = bestTime();
  Object.assign(stats, { rttMs: best ? Math.round(best.rtt) : null, arriveMs: median(lat.arrive), decodeMs: median(lat.decode), totalMs: median(lat.total), inputMs: recentMedian(lat.input) });
  // gapMs: the longest time without a new picture. While something moves it should stay near 17. sourceGapMs: the same
  // between two pictures as the phone took them, so what is above it came on the way
  Object.assign(stats, { shown: lat.shown, gapMs: Math.round(lat.gap), sourceGapMs: Math.round(lat.sourceGap / 1000), mbps: Math.round(lat.bytes * 8 / 1e5) / 10, size: streamW + 'x' + streamH, win: [innerWidth, innerHeight, outerWidth, outerHeight, screen.width, screen.height].join(' ') + (rtcVideo.webkitDisplayingFullscreen ? ' video' : fullscreenEl() ? ' page' : '') });
  lat.shown = lat.gap = lat.bytes = lat.sourceGap = 0;
  askTime();
  const s = JSON.stringify(stats);
  if (!debugEl) {
    // Outside the stage, so a click here does not take the mouse. It is rewritten every second, hence the button
    const box = document.createElement('div');
    box.style.cssText = 'position:fixed;left:6px;bottom:6px;padding:6px 8px;background:rgba(0,0,0,.7);z-index:20;max-width:90vw;pointer-events:none';
    const copy = document.createElement('button');
    copy.textContent = 'Copy';
    copy.style.cssText = 'font:12px monospace;margin-bottom:4px;pointer-events:auto';
    copy.addEventListener('click', () => copyText(JSON.stringify(stats), copy));
    debugEl = document.createElement('pre');
    debugEl.style.cssText = 'margin:0;font:12px monospace;color:#7f7;white-space:pre-wrap';
    box.append(copy, debugEl);
    document.body.appendChild(box);
  }
  debugEl.textContent = s.replace(/,/g, ', ');
  if (ws && ws.readyState === 1) ws.send(JSON.stringify({ debug: stats }));
}

let pingTimer = 0, debugTimer = 0;
function startSession(control) {
  live = true;
  setControl(control);
  panel.classList.add('hidden');
  if (!player) {
    player = makePlayer();
    if (!player) { show(T.noVideo); ws.close(); return; }
  }
  if (!sound) sound = new Sound();
  sound.unlock();
  pingTimer = setInterval(() => send(PING), 2000);
  if (DEBUG) { stats.path = player.name; debugTimer = setInterval(debugTick, 1000); askTime(); }
  trapHistory();
  flash(viewOnly ? T.soundOn + '\n' + T.askControl : LOCK ? T.lockHint : T.soundOn, 5000);
  openBar(false);
}

function stopSession() {
  openBar(false);
  showWindowAction(false);
  requestedCursor = null;
  cursorCache.clear();
  leaveCursor();
  showCursor(null);
  clearInterval(pingTimer);
  clearInterval(debugTimer);
  releaseAll();
  if (document.pointerLockElement) document.exitPointerLock();
  closeRtc();
  if (player) player.reset();
  if (sound) sound.reset();
  awake.pause();
}

function onMessage(v) {
  const type = v.getUint8(0), len = v.getUint32(1);
  const p = new Uint8Array(v.buffer, v.byteOffset + 5, len);
  switch (type) {
    case VIDEO_FORMAT: {
      const w = v.getUint16(9), h = v.getUint16(11);
      streamW = w; streamH = h;
      player.format(w, h, v.getUint32(5) === H265);
      if (sprite) positionCursor(pictureRect().scale);
      break;
    }
    case VIDEO_FRAME: {
      const pts = Number(v.getBigUint64 ? v.getBigUint64(5) : v.getUint32(5) * 4294967296 + v.getUint32(9));
      const flags = v.getUint8(13);
      stats.framesIn++;
      lat.bytes += len;
      if (!gotPicture) { gotPicture = true; noPicture = 0; }
      if (flags & 1) stats.configs++;
      if (flags & 2) stats.keys++;
      if (DEBUG && !(flags & 1)) noteArrival(pts);
      // Only says that this frame went over WebRTC
      if (flags & 4) { player.waitKey = true; if (rtc) { rtc.sent = rtpClock(pts); rtc.frames++; } break; }
      // The phone gave WebRTC up: its last picture must not stay on top of these
      if (rtc && rtc.sent && !(flags & 1)) closeRtc();
      try {
        player.frame(flags, pts, new Uint8Array(v.buffer, v.byteOffset + 14, len - 9));
      } catch (e) { noteError(e); }
      break;
    }
    case AUDIO_FORMAT: break;
    case AUDIO_DATA: sound.data(new Uint8Array(v.buffer, v.byteOffset + 13, len - 8)); break;
    case PING: break;
    case TIME: if (len >= 16) onTime(v); break;
    // INPUT_MODE 3: the picture contains the desktop's cursor; this pointer would double it
    case INPUT_MODE: {
      const inPicture = viewOnly || (len >= 1 && p[0] === 3);
      if (inPicture) lastAbs = -1;
      stage.classList.toggle('picture-cursor', inPicture);
      break;
    }
    case BYE: quitting = true; show(T.ended, { button: T.reconnect }); ws.close(); break;
  }
}

// A touchscreen laptop can still have a mouse as its primary pointer.
const coarsePointer = matchMedia('(pointer: coarse)');
function showKeyboardButton() {
  const mobile = iPad || /Android|iPhone|iPod/.test(navigator.userAgent);
  $('b-kbd').classList.toggle('hidden', viewOnly || !navigator.maxTouchPoints || !(mobile || coarsePointer.matches));
}
coarsePointer.addEventListener('change', showKeyboardButton);

// The phone's user allowed this browser to work the desktop, or took that back
function setControl(on) {
  if (!on) releaseAll();
  viewOnly = !on;
  lastAbs = -1;
  stage.classList.add('picture-cursor');
  tools.classList.toggle('control', on);
  showWindowAction(on && appFullscreen);
  $('b-back').classList.toggle('hidden', viewOnly);
  showKeyboardButton();
  $('b-touch').classList.toggle('hidden', viewOnly || !navigator.maxTouchPoints);
  showTouchMode();
}

// At most once a second, as xdesx Receiver: a decoder behind would otherwise ask with every frame, and a run of
// key frames (bigger, slower to decode) only puts it further behind
let lastKeyRequest = 0;
function needKeyFrame() {
  const now = performance.now();
  if (now - lastKeyRequest < 1000) return;
  lastKeyRequest = now;
  send(KEY_FRAME);
}

// ---------------------------------------------------------------- H.264 helpers
function nalUnits(b) {
  // Annex B: split at 00 00 01 / 00 00 00 01
  const out = [];
  let i = 0, start = -1;
  while (i + 2 < b.length) {
    if (b[i] === 0 && b[i + 1] === 0 && (b[i + 2] === 1 || (b[i + 2] === 0 && i + 3 < b.length && b[i + 3] === 1))) {
      const sc = b[i + 2] === 1 ? 3 : 4;
      if (start >= 0) out.push(b.subarray(start, i));
      i += sc;
      start = i;
    } else i++;
  }
  if (start >= 0) out.push(b.subarray(start));
  else if (b.length) out.push(b);
  return out.map(n => { let e = n.length; while (e > 0 && n[e - 1] === 0) e--; return n.subarray(0, e); }).filter(n => n.length);
}
const H265 = 0x68323635;
// Profile and level from the HEVC SPS, past its two header bytes and the one before them. Without the emulation prevention
function codecOfHevc(sps) {
  const b = [];
  for (let i = 0; i < sps.length && b.length < 15; i++) if (!(sps[i] === 3 && i > 1 && !sps[i - 1] && !sps[i - 2])) b.push(sps[i]);
  const profile = b[3] & 31;
  return `hvc1.${profile}.${profile === 2 ? 4 : 6}.${b[3] & 32 ? 'H' : 'L'}${b[14]}.B0`;
}
const hex2 = x => x.toString(16).padStart(2, '0');
function codecOf(sps) { return 'avc1.' + hex2(sps[1]) + hex2(sps[2]) + hex2(sps[3]); }

// ---------------------------------------------------------------- video: WebCodecs
class CodecsPlayer {
  constructor() {
    this.ctx = canvas.getContext('2d', { alpha: false, desynchronized: true });
    canvas.classList.add('on');
    this.decoder = null; this.config = null; this.codec = null; this.waitKey = true;
    this.name = 'webcodecs'; this.decoded = 0; this.failures = 0;
  }
  extra() { return { decoded: this.decoded, codec: this.codec, queue: this.decoder ? this.decoder.decodeQueueSize : -1, state: this.decoder ? this.decoder.state : 'none' }; }
  format(w, h, hevc) { canvas.width = w; canvas.height = h; this.hevc = hevc; this.reset(); }
  reset() {
    if (this.decoder && this.decoder.state !== 'closed') { try { this.decoder.close(); } catch (e) { /* closed */ } }
    this.decoder = null; this.waitKey = true;
  }
  frame(flags, pts, data) {
    // It failed here: the phone changes to H.264 in a moment
    if (this.hevc && !webCodecsHevc) return;
    if (flags & 1) {
      this.config = data.slice();
      const sps = nalUnits(this.config).find(n => this.hevc ? (n[0] >> 1 & 63) === 33 : (n[0] & 31) === 7);
      if (sps) this.codec = this.hevc ? codecOfHevc(sps) : codecOf(sps);
      return;
    }
    const key = (flags & 2) !== 0;
    if (!this.decoder) {
      if (!key || !this.config || !this.codec) { needKeyFrame(); return; }
      this.decoder = new VideoDecoder({
        output: f => {
          this.decoded++;
          this.ctx.drawImage(f, 0, 0, canvas.width, canvas.height);
          if (DEBUG) noteShown(f.timestamp, performance.now());
          f.close();
        },
        error: e => {
          noteError(e);
          this.decoder = null; this.waitKey = true;
          if (++this.failures >= 2 && this.decoded === 0 && fallBackToMse(this.config)) return;
          needKeyFrame();
        },
      });
      try {
        this.decoder.configure({ codec: this.codec, optimizeForLatency: true });
      } catch (e) {
        noteError(e);
        this.decoder = null;
        if (!fallBackToMse(this.config)) needKeyFrame();
        return;
      }
    }
    if (this.decoder.decodeQueueSize > 8) { this.waitKey = true; needKeyFrame(); }
    if (this.waitKey && !key) return;
    this.waitKey = false;
    let payload = data;
    if (key) { payload = new Uint8Array(this.config.length + data.length); payload.set(this.config); payload.set(data, this.config.length); }
    try {
      this.decoder.decode(new EncodedVideoChunk({ type: key ? 'key' : 'delta', timestamp: pts, data: payload }));
    } catch (e) { noteError(e); this.reset(); needKeyFrame(); }
  }
  rect() { return canvas.getBoundingClientRect(); }
}

// ---------------------------------------------------------------- video: MSE with fragmented MP4
const u32 = n => [n >>> 24 & 255, n >>> 16 & 255, n >>> 8 & 255, n & 255];
const u16 = n => [n >>> 8 & 255, n & 255];
const str = s => Array.from(s, c => c.charCodeAt(0));
function box(type, ...parts) {
  let len = 8;
  const arrs = parts.map(p => p instanceof Uint8Array ? p : new Uint8Array(p));
  arrs.forEach(a => len += a.length);
  const b = new Uint8Array(len);
  b.set(u32(len), 0); b.set(str(type), 4);
  let o = 8;
  arrs.forEach(a => { b.set(a, o); o += a.length; });
  return b;
}
const MATRIX = [0, 1, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 1, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 64, 0, 0, 0];
const TIMESCALE = 1000000;

function initSegment(w, h, sps, pps) {
  const avcC = box('avcC', [1, sps[1], sps[2], sps[3], 0xff, 0xe1, ...u16(sps.length)], sps, [1, ...u16(pps.length)], pps);
  const avc1 = box('avc1', [0, 0, 0, 0, 0, 0, 0, 1, ...new Array(16).fill(0), ...u16(w), ...u16(h),
    0, 0x48, 0, 0, 0, 0x48, 0, 0, 0, 0, 0, 0, 0, 1, ...new Array(32).fill(0), 0, 0x18, 0xff, 0xff], avcC);
  const stbl = box('stbl', box('stsd', [0, 0, 0, 0, 0, 0, 0, 1], avc1),
    box('stts', [0, 0, 0, 0, 0, 0, 0, 0]), box('stsc', [0, 0, 0, 0, 0, 0, 0, 0]),
    box('stsz', [0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0]), box('stco', [0, 0, 0, 0, 0, 0, 0, 0]));
  const minf = box('minf', box('vmhd', [0, 0, 0, 1, 0, 0, 0, 0, 0, 0, 0, 0]),
    box('dinf', box('dref', [0, 0, 0, 0, 0, 0, 0, 1], box('url ', [0, 0, 0, 1]))), stbl);
  const mdia = box('mdia', box('mdhd', [0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, ...u32(TIMESCALE), 0, 0, 0, 0, 0x55, 0xc4, 0, 0]),
    box('hdlr', [0, 0, 0, 0, 0, 0, 0, 0, ...str('vide'), ...new Array(12).fill(0), ...str('xdesx'), 0]), minf);
  const tkhd = box('tkhd', [0, 0, 0, 3, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 1, 0, 0, 0, 0, 0, 0, 0, 0,
    0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, ...MATRIX, ...u16(w), 0, 0, ...u16(h), 0, 0]);
  const mvhd = box('mvhd', [0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, ...u32(TIMESCALE), 0, 0, 0, 0, 0, 1, 0, 0, 1, 0,
    0, 0, 0, 0, 0, 0, 0, 0, 0, 0, ...MATRIX, ...new Array(24).fill(0), 0, 0, 0, 2]);
  const mvex = box('mvex', box('trex', [0, 0, 0, 0, 0, 0, 0, 1, 0, 0, 0, 1, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0]));
  return concat(box('ftyp', str('iso5'), [0, 0, 2, 0], str('iso5iso6mp41')), box('moov', mvhd, box('trak', tkhd, mdia), mvex));
}

function mediaSegment(seq, decodeTime, duration, key, sample) {
  const hi = Math.floor(decodeTime / 4294967296), lo = decodeTime >>> 0;
  const flags = key ? [2, 0, 0, 0] : [1, 1, 0, 0];
  const make = offset => box('moof', box('mfhd', [0, 0, 0, 0, ...u32(seq)]),
    box('traf', box('tfhd', [0, 2, 0, 0, 0, 0, 0, 1]), box('tfdt', [1, 0, 0, 0, ...u32(hi), ...u32(lo)]),
      box('trun', [0, 0, 7, 1, 0, 0, 0, 1, ...u32(offset), ...u32(duration), ...u32(sample.length), ...flags])));
  const size = make(0).length;
  return concat(make(size + 8), box('mdat', sample));
}

function concat(...a) {
  let n = 0; a.forEach(x => n += x.length);
  const b = new Uint8Array(n); let o = 0;
  a.forEach(x => { b.set(x, o); o += x.length; });
  return b;
}

class MsePlayer {
  constructor(MS) {
    this.MS = MS;
    video.classList.add('on');
    video.disableRemotePlayback = true;
    video.addEventListener('error', () => noteError('video: ' + (video.error && (video.error.code + ' ' + video.error.message))));
    this.w = 0; this.h = 0; this.name = 'mse';
    this.reset();
    if (DEBUG && video.requestVideoFrameCallback) {
      const shown = (now, m) => {
        if (this.base >= 0) noteShown(Math.round(this.base + m.mediaTime * TIMESCALE), m.presentationTime);
        video.requestVideoFrameCallback(shown);
      };
      video.requestVideoFrameCallback(shown);
    }
  }
  extra() {
    const q = video.getVideoPlaybackQuality ? video.getVideoPlaybackQuality() : {};
    const b = video.buffered;
    return { decoded: q.totalVideoFrames || 0, dropped: q.droppedVideoFrames || 0, codec: this.codec, ready: video.readyState,
      paused: video.paused, t: +video.currentTime.toFixed(2), end: b.length ? +b.end(b.length - 1).toFixed(2) : -1, queue: this.queue.length };
  }
  format(w, h) { this.w = w; this.h = h; this.reset(); }
  reset() {
    this.sb = null; this.queue = []; this.pending = null; this.lastT = -1; this.lastMoved = performance.now(); this.base = -1; this.seq = 1; this.waitKey = true; this.codec = null;
    if (this.ms && this.ms.readyState === 'open') { try { this.ms.endOfStream(); } catch (e) { /* closed */ } }
    this.ms = null;
    if (video.src) { URL.revokeObjectURL(video.src); video.removeAttribute('src'); video.srcObject = null; try { video.load(); } catch (e) { /* none */ } }
  }
  open(codec, init) {
    this.codec = codec;
    const ms = new this.MS();
    this.ms = ms;
    const type = 'video/mp4; codecs="' + codec + '"';
    const ready = () => {
      if (this.ms !== ms) return;
      try { this.sb = ms.addSourceBuffer(type); } catch (e) { noteError(e); show(T.noVideo); return; }
      this.sb.mode = 'segments';
      this.sb.addEventListener('error', () => noteError('sourcebuffer error'));
      this.sb.addEventListener('updateend', () => this.pump());
      ms.duration = Infinity;
      this.queue.unshift(init);
      this.pump();
    };
    ms.addEventListener('sourceopen', ready, { once: true });
    if (this.MS !== window.MediaSource && 'srcObject' in video) video.srcObject = ms;
    else video.src = URL.createObjectURL(ms);
    video.play().catch(() => { /* starts on the first tap */ });
  }
  frame(flags, pts, data) {
    if (flags & 1) {
      const nals = nalUnits(data);
      const sps = nals.find(n => (n[0] & 31) === 7), pps = nals.find(n => (n[0] & 31) === 8);
      if (!sps || !pps) return;
      const codec = codecOf(sps);
      this.reset();
      this.init = initSegment(this.w || streamW, this.h || streamH, sps, pps);
      this.open(codec, this.init);
      return;
    }
    const key = (flags & 2) !== 0;
    if (!this.ms) { needKeyFrame(); return; }
    if (this.stalled()) {
      // Frames keep coming but the picture stopped: the only way back is a new MediaSource and a key frame
      noteError('mse stalled, restarting');
      const codec = this.codec, init = this.init;
      this.reset();
      this.open(codec, init);
      needKeyFrame();
      return;
    }
    if (this.waitKey && !key) return;
    this.waitKey = false;
    // Length-prefixed NAL units, without parameter sets and delimiters
    const parts = [];
    for (const n of nalUnits(data)) {
      const t = n[0] & 31;
      if (t === 7 || t === 8 || t === 9) continue;
      parts.push(new Uint8Array(u32(n.length)), n);
    }
    if (!parts.length) return;
    const sample = concat(...parts);
    if (this.base < 0) this.base = pts;
    // A frame's duration is known when the next one comes: keep one back, so there are no gaps in the timeline
    const prev = this.pending;
    this.pending = { pts, key, sample };
    if (prev) this.append(prev, Math.max(1000, pts - prev.pts));
    if (this.queue.length > 30) { this.waitKey = true; this.pending = null; needKeyFrame(); }
  }
  // Nothing buffered although frames went in, or the position stuck for a while with data ahead of it
  stalled() {
    const now = performance.now(), t = video.currentTime;
    if (t !== this.lastT) { this.lastT = t; this.lastMoved = now; }
    if (!this.sb || this.sb.updating || this.seq < 8 || !this.ms || this.ms.readyState !== 'open') { this.lastMoved = Math.max(this.lastMoved || 0, now - 1500); return false; }
    const b = video.buffered;
    if (now - this.lastMoved < 2500) return false;
    return !b.length || b.end(b.length - 1) - t > 0.1;
  }
  append(f, duration) {
    this.queue.push(mediaSegment(this.seq++, f.pts - this.base, duration, f.key, f.sample));
    this.pump();
  }
  pump() {
    const sb = this.sb;
    if (!sb || sb.updating) return;
    const b = video.buffered;
    if (b.length) {
      const end = b.end(b.length - 1);
      // Stay at the live edge: the picture must follow the mouse, not play smoothly behind it
      if (end - video.currentTime > 0.25) video.currentTime = end - 0.04;
      if (video.paused) video.play().catch(() => {});
      if (this.seq % 300 === 0 && video.currentTime > 10) { try { sb.remove(0, video.currentTime - 5); return; } catch (e) { /* busy */ } }
    }
    const next = this.queue.shift();
    if (!next) return;
    try { sb.appendBuffer(next); } catch (e) {
      noteError(e);
      this.queue = []; this.waitKey = true;
      if (e.name === 'QuotaExceededError') { try { sb.remove(0, Math.max(0, video.currentTime - 1)); } catch (x) { /* busy */ } }
      needKeyFrame();
    }
  }
  rect() { return video.getBoundingClientRect(); }
}

// ---------------------------------------------------------------- video: WebRTC
// The phone offers, the stream goes on over the WebSocket until UDP is through, and goes back to it when UDP fails. Lost
// packets are asked for again and the decoder is the browser's own, on plain HTTP too.
let rtc = null, rtcUsable = false, rtcHevc = false, rtcProfile = '';
try {
  const codecs = RTCRtpReceiver.getCapabilities('video').codecs;
  // WebRTC compares profiles by name, decoders take any H.264: the phone's High under the highest name there is here
  rtcProfile = codecs.map(c => /packetization-mode=1/.test(c.sdpFmtpLine) && (/profile-level-id=(\w{6})/.exec(c.sdpFmtpLine) || [])[1] || '').sort().pop();
  rtcUsable = 'requestVideoFrameCallback' in rtcVideo && !!rtcProfile && !/[?&]tcp\b/.test(location.search);
  rtcHevc = rtcUsable && codecs.some(c => /h265/i.test(c.mimeType));
} catch (e) { /* no WebRTC */ }
// A frame's time as RTP counts it, to find its timestamp again when it is shown
const rtpClock = pts => Math.floor(pts * 9 / 100) % 4294967296;

async function openRtc(sdp) {
  closeRtc();
  // sent, shown: RTP clock of the newest frame the phone sent and of the newest one shown
  const r = rtc = { pc: new RTCPeerConnection(), sent: 0, shown: null, frames: 0, info: {}, last: null, still: 0, timer: 0 };
  r.pc.ontrack = e => {
    if ('jitterBufferTarget' in e.receiver) e.receiver.jitterBufferTarget = 0;
    rtcVideo.srcObject = new MediaStream([e.track]);
    rtcVideo.play().catch(() => { /* starts on the first tap */ });
    const shown = (now, m) => {
      if (rtc !== r) return;
      if (r.shown === null) rtcVideo.classList.add('on');
      r.shown = m.rtpTimestamp === undefined ? r.sent : m.rtpTimestamp;
      if (DEBUG) noteRtcShown(r.shown, m);
      rtcVideo.requestVideoFrameCallback(shown);
    };
    rtcVideo.requestVideoFrameCallback(shown);
  };
  try {
    await r.pc.setRemoteDescription({ type: 'offer', sdp: sdp.replace(/profile-level-id=\w+/, 'profile-level-id=' + rtcProfile) });
    await r.pc.setLocalDescription(await r.pc.createAnswer());
    if (/m=video 0 /.test(r.pc.localDescription.sdp)) throw new Error('rtc: codec refused');
    if (rtc !== r) return;
    ws.send(JSON.stringify({ rtc: r.pc.localDescription.sdp }));
    r.timer = setInterval(() => checkRtc(r), 1000);
  } catch (e) { noteError(e); if (rtc === r) stopRtc(); }
}

// Once a second: tells the phone when the network cannot take this much, and to go back to TCP when nothing comes through
async function checkRtc(r) {
  let now = null;
  (await r.pc.getStats()).forEach(x => { if (x.type === 'inbound-rtp' && x.kind === 'video') now = x; });
  if (rtc !== r || !now) return;
  const last = r.last || { packetsLost: 0, packetsReceived: 0, framesDecoded: 0, jitterBufferDelay: 0, jitterBufferEmittedCount: 0 };
  const of = k => (now[k] || 0) - (last[k] || 0);
  const frames = r.frames, lost = of('packetsLost'), got = of('packetsReceived'), decoded = of('framesDecoded');
  // The newest frame out of the decoder, not the newest on the screen: a covered window shows one or two a second
  const out = (r.pc.getReceivers()[0].getSynchronizationSources() || [])[0];
  const lag = out && out.rtpTimestamp !== undefined && !document.hidden ? ((r.sent - out.rtpTimestamp) | 0) / 90 : 0;
  r.last = now; r.frames = 0;
  if (r.shown === null && decoded) { r.shown = r.sent; rtcVideo.classList.add('on'); }
  if (DEBUG) {
    lat.bytes += of('bytesReceived');
    const buffered = of('jitterBufferEmittedCount');
    r.info = { lost: now.packetsLost, nack: now.nackCount, pli: now.pliCount, dropped: now.framesDropped, decoded: now.framesDecoded,
      bufferMs: buffered ? Math.round(of('jitterBufferDelay') / buffered * 1000) : null, lagMs: Math.round(lag), codec: rtcHevc && player && player.hevc ? 'h265' : 'h264' };
  }
  r.still = frames > 0 && !decoded ? r.still + 1 : 0;
  // A hidden page may not decode
  if (r.still >= 3 && !document.hidden) { noteError('rtc: no picture'); stopRtc(); return; }
  if (lost > 5 && lost > (lost + got) * 0.05 || frames > 1 && lag > 250) tellRtc('slow');
}
function tellRtc(what) { if (ws && ws.readyState === 1) ws.send(JSON.stringify({ rtc: what })); }
// Back to the WebSocket; the next connection tries again
function stopRtc() { closeRtc(); tellRtc('stop'); }
function closeRtc() {
  if (!rtc) return;
  clearInterval(rtc.timer);
  rtc.pc.close();
  rtc = null;
  // The picture goes on in the page
  if (rtcVideo.webkitDisplayingFullscreen) rtcVideo.webkitExitFullscreen();
  rtcVideo.srcObject = null;
  rtcVideo.classList.remove('on');
}

// WebCodecs only where it really decodes H.264: Chromium builds without proprietary codecs have the API, refuse
// H.264 there, and still play it through MSE. Decided once at start, before connecting.
let webCodecsH264 = false;
let webCodecsHevc = false;
const detected = (async () => {
  if (!('VideoDecoder' in window) || !('EncodedVideoChunk' in window)) return;
  try {
    const r = await Promise.all(['avc1.42e01f', 'avc1.640028'].map(codec => VideoDecoder.isConfigSupported({ codec, optimizeForLatency: true })));
    webCodecsH264 = r.every(x => x.supported);
  } catch (e) { webCodecsH264 = false; }
  if (webCodecsH264) try {
    webCodecsHevc = (await VideoDecoder.isConfigSupported({ codec: 'hvc1.1.6.L156.B0', codedWidth: 2560, codedHeight: 2560, hardwareAcceleration: 'prefer-hardware', optimizeForLatency: true })).supported === true;
  } catch (e) { /* H.264 then */ }
})();

function mseClass() {
  const MS = window.ManagedMediaSource || window.MediaSource || window.WebKitMediaSource;
  return MS && MS.isTypeSupported && MS.isTypeSupported('video/mp4; codecs="avc1.42e01f"') ? MS : null;
}
function makePlayer() {
  if (webCodecsH264) return new CodecsPlayer();
  const MS = mseClass();
  return MS ? new MsePlayer(MS) : null;
}
// WebCodecs refused this stream after all: continue with MSE, from the codec config and the next key frame
function fallBackToMse(config) {
  if (player && player.hevc) {
    // Says so in the next hello and gets H.264
    webCodecsHevc = false;
    if (ws) ws.close();
    return true;
  }
  const MS = mseClass();
  if (!MS || !player || player.name !== 'webcodecs') return false;
  canvas.classList.remove('on');
  player = new MsePlayer(MS);
  player.format(streamW, streamH);
  if (config) player.frame(1, 0, config);
  if (DEBUG) stats.path = 'mse (fallback)';
  needKeyFrame();
  return true;
}

// The picture's rectangle inside the element (object-fit: contain), for mapping pointer movement to its pixels
function pictureRect() {
  const r = player ? player.rect() : stage.getBoundingClientRect();
  if (!streamW || !streamH) return r;
  const s = Math.min(r.width / streamW, r.height / streamH);
  const w = streamW * s, h = streamH * s;
  return { left: r.left + (r.width - w) / 2, top: r.top + (r.height - h) / 2, width: w, height: h, scale: s };
}

// ---------------------------------------------------------------- sound
class Sound {
  constructor() { this.ctx = null; this.next = 0; this.warned = false; this.late = false; }
  unlock() {
    const AC = window.AudioContext || window.webkitAudioContext;
    if (!AC) return;
    if (!this.ctx) {
      try { this.ctx = new AC({ sampleRate: 48000, latencyHint: 'interactive' }); } catch (e) { this.ctx = new AC(); }
    }
    if (!this.ctx.onstatechange) {
      this.ctx.onstatechange = () => {
        if (sound === this) toolLabel('b-sound', 'sound', 'audioReady', this.ctx.state === 'running');
      };
      this.ctx.onstatechange();
    }
    if (this.ctx.state !== 'running') this.ctx.resume().catch(() => {});
  }
  reset() { this.next = 0; }
  data(pcm) {
    const c = this.ctx;
    if (!c || c.state !== 'running') {
      if (!this.warned) { this.warned = true; flash(T.soundOn, 4000); }
      return;
    }
    const frames = pcm.length >> 2;
    if (!frames) return;
    const buf = c.createBuffer(2, frames, 48000);
    const l = buf.getChannelData(0), r = buf.getChannelData(1);
    const v = new DataView(pcm.buffer, pcm.byteOffset, frames * 4);
    for (let i = 0; i < frames; i++) {
      l[i] = v.getInt16(i * 4, true) / 32768;
      r[i] = v.getInt16(i * 4 + 2, true) / 32768;
    }
    const now = c.currentTime;
    if (this.next < now + 0.01) this.next = now + 0.06;
    // More than this queued: drop until little is left, or sound would stay this late behind the picture from then on
    if (this.next - now > 0.25) this.late = true;
    if (this.late && this.next - now > 0.06) return;
    this.late = false;
    const s = c.createBufferSource();
    s.buffer = buf;
    s.connect(c.destination);
    s.start(this.next);
    this.next += frames / 48000;
  }
}

// ---------------------------------------------------------------- input: mouse
let restX = 0, restY = 0, wheelX = 0, wheelY = 0, moveQueued = false;
const buttonsDown = new Set(), keysDown = new Set(), fingers = [];

function i16(n) { return [n >> 8 & 255, n & 255]; }
function queueMove(dx, dy) {
  restX += dx; restY += dy;
  if (moveQueued) return;
  moveQueued = true;
  requestAnimationFrame(flushMove);
}
function flushMove() {
  moveQueued = false;
  let x = Math.trunc(restX), y = Math.trunc(restY);
  if (!x && !y) return;
  restX -= x; restY -= y;
  x = Math.max(-32768, Math.min(32767, x)); y = Math.max(-32768, Math.min(32767, y));
  send(IN_MOVE, new Uint8Array([...i16(x), ...i16(y)]));
}
function sendButton(b, down) {
  if (down) buttonsDown.add(b); else if (!buttonsDown.delete(b)) return;
  flushMove();
  send(IN_BUTTON, new Uint8Array([b, down ? 1 : 0]));
}
function releaseKeys() {
  for (const k of [...keysDown]) sendKey(k, false);
  typedKeys.clear();
}
function releaseAll() {
  for (const b of [...buttonsDown]) sendButton(b, false);
  releaseKeys();
  hideTip();
  stage.classList.remove('finger-active');
  if (fingers.length) sendTouches(3, 0);
  fingers.length = 0;
}
// Movement in the page's CSS pixels → the display's pixels, so the remote cursor keeps up with the hand
function toRemote() { const r = pictureRect(); return r.scale ? 1 / r.scale : 1; }

const locked = () => document.pointerLockElement === stage;
const BUTTON = [1, 2, 3];   // DOM 0 left, 1 middle, 2 right → X 1, 2, 3

// The page sends the computer pointer's absolute position. ?lock captures the mouse
// instead and sends movement, for games that need it.
const LOCK = /[?&]lock\b/.test(location.search);
if (!LOCK) stage.classList.add('free');
let lastAbs = -1;
function sendAbsolute(e) {
  const r = pictureRect();
  if (!r.width || !r.height) return;
  moveCursor(e, r.scale);
  const x = Math.round(Math.max(0, Math.min(1, (e.clientX - r.left) / r.width)) * 65535);
  const y = Math.round(Math.max(0, Math.min(1, (e.clientY - r.top) / r.height)) * 65535);
  const both = x * 65536 + y;
  if (both === lastAbs) return;
  lastAbs = both;
  if (DEBUG) noteInput();
  send(IN_ABS, new Uint8Array([x >> 8, x & 255, y >> 8, y & 255]));
}

// A system cursor can be enlarged by the browser or desktop even if its CSS
// density is correct. Put the phone's sprite in the same coordinate system as
// the picture instead. Motion is local: no network round trip or video redraw.
const cursorCache = new Map();
let requestedCursor = null, sprite = null, mouseX = null, mouseY = null;
function positionCursor(scale) {
  if (!sprite || mouseX === null) return;
  const k = scale || 1 / pixelRatio();
  const x = mouseX - sprite.x * k, y = mouseY - sprite.y * k;
  sprite.image.style.transform = 'translate3d(' + x + 'px,' + y + 'px,0) scale(' + k + ')';
}
function moveCursor(e, scale) {
  if (mouseX === null) stage.classList.remove('finger-active');
  const entering = mouseX === null;
  mouseX = e.clientX; mouseY = e.clientY;
  positionCursor(scale);
  if (entering && sprite) stage.classList.add('mouse-ready');
}
function leaveCursor() {
  mouseX = mouseY = null;
  stage.classList.remove('mouse-ready');
}
stage.addEventListener('pointerenter', e => {
  if (e.pointerType === 'mouse' && !locked() && !stage.classList.contains('finger-active')) moveCursor(e, pictureRect().scale);
});
stage.addEventListener('pointerleave', e => {
  if (e.pointerType === 'mouse') leaveCursor();
});
function showCursor(next) {
  if (sprite) sprite.image.remove();
  sprite = next;
  if (sprite) {
    positionCursor(pictureRect().scale);
    stage.appendChild(sprite.image);
  }
  stage.classList.toggle('mouse-ready', !!sprite && mouseX !== null);
}
function setCursor(m) {
  const key = m.x + ',' + m.y + ':' + m.cursor;
  if (requestedCursor && requestedCursor.key === key) return;
  const request = requestedCursor = { key };
  const cached = cursorCache.get(key);
  if (cached) { showCursor(cached); return; }
  const image = new Image();
  image.id = 'mouse';
  image.alt = '';
  const failed = image.onerror = () => {
    if (requestedCursor === request) { requestedCursor = null; showCursor(null); }
  };
  image.onload = () => {
    if (requestedCursor !== request) return;
    const w = image.naturalWidth, h = image.naturalHeight;
    if (!w || !h || w > 1024 || h > 1024 || !Number.isInteger(m.x) || !Number.isInteger(m.y) ||
        m.x < 0 || m.y < 0 || m.x >= w || m.y >= h) return failed();
    image.onload = image.onerror = null;
    const next = { image, x: m.x, y: m.y };
    if (cursorCache.size >= 16) cursorCache.delete(cursorCache.keys().next().value);
    cursorCache.set(key, next);
    showCursor(next);
  };
  image.src = m.cursor;
}

// Keeps what the hidden text field has: a click would take its focus, and with it the input method
stage.addEventListener('mousedown', e => e.preventDefault());
stage.addEventListener('pointerdown', e => {
  if (!live) return;
  if (sound) sound.unlock();
  if (e.pointerType === 'mouse') {
    e.preventDefault();
    if (!LOCK) {
      // Said again even if it did not move: the phone's touchpad may have
      lastAbs = -1;
      sendAbsolute(e);
      if (!viewOnly) {
        // An input method shows its words there
        kbd.style.left = e.clientX + 'px'; kbd.style.top = e.clientY + 'px';
        if (!navigator.maxTouchPoints) kbd.focus({ preventScroll: true });
      }
      // Keeps the moves and the release coming when the mouse leaves the window during a drag
      try { stage.setPointerCapture(e.pointerId); } catch (x) { /* it ended already */ }
    }
    if (LOCK && !locked() && stage.requestPointerLock && !mouseUnlockedOnPurpose) {
      // The first click only captures the mouse
      try {
        const p = stage.requestPointerLock({ unadjustedMovement: true });
        if (p && p.catch) p.catch(() => { try { stage.requestPointerLock(); } catch (x) { /* none */ } });
      } catch (x) {
        try { stage.requestPointerLock(); } catch (y) { /* none */ }
      }
      return;
    }
    const b = BUTTON[e.button];
    if (b) sendButton(b, true);
  } else {
    touchDown(e);
  }
});
window.addEventListener('pointerup', e => {
  if (!live) return;
  if (e.pointerType === 'mouse') {
    const b = BUTTON[e.button];
    if (b) sendButton(b, false);
  } else touchUp(e);
});
window.addEventListener('pointercancel', e => {
  if (e.pointerType !== 'mouse') touchUp(e, true);
  else { leaveCursor(); for (const b of [...buttonsDown]) sendButton(b, false); }
});
// A browser's own drag and drop would swallow the moves and the release, and leave the button held on the desktop
document.addEventListener('dragstart', e => e.preventDefault());
let mouseUnlockedOnPurpose = false;
// pointermove, not mousemove: the pointerdown above is canceled, and browsers then send no mousemove while a button is down
document.addEventListener('pointermove', e => {
  if (!live || e.pointerType !== 'mouse') return;
  if (!locked() && !stage.contains(e.target) && !buttonsDown.size) return;
  if (!locked()) {
    // A release the page never saw: the button must not stay held on the desktop
    if (!e.buttons && buttonsDown.size) for (const b of [...buttonsDown]) sendButton(b, false);
    sendAbsolute(e);
    return;
  }
  const f = toRemote();
  queueMove(e.movementX * f, e.movementY * f);
});
document.addEventListener('pointerlockchange', () => {
  if (locked()) leaveCursor();
  stage.classList.toggle('free', !locked());
  if (!locked()) releaseAll();
});
stage.addEventListener('wheel', e => {
  if (!live) return;
  e.preventDefault();
  // In 1/120 of a wheel step
  const unit = (e.deltaMode === 1 ? 1 / 3 : e.deltaMode === 2 ? 3 : 1 / 100) * 120;
  wheelY += e.deltaY * unit; wheelX += e.deltaX * unit;
  const y = Math.trunc(wheelY), x = Math.trunc(wheelX);
  if (!x && !y) return;
  wheelY -= y; wheelX -= x;
  // A trackpad's pinch comes as a wheel with a Ctrl that nobody holds
  const pinch = e.ctrlKey && !keysDown.has(29) && !keysDown.has(97);
  if (pinch) sendKey(29, true);
  send(IN_SCROLL_FINE, new Uint8Array([...i16(y), ...i16(x), 0]));
  if (pinch) sendKey(29, false);
}, { passive: false });

// ---------------------------------------------------------------- input: touch
// Only where the fingers are: the phone knows the gestures, on the picture or as a trackpad, and they are the same there
let onPicture = store.get('touch') !== 'trackpad', touchQueued = false;
function showTouchMode() {
  const b = $('b-touch');
  b.querySelector('span').textContent = b.title = onPicture ? T.finger : T.trackpad;
  b.setAttribute('aria-label', b.title);
  send(IN_TOUCH_MODE, new Uint8Array([onPicture ? 1 : 0]));
}
// A MotionEvent: its action, the finger it is about, and every finger's number and place on the picture
function sendTouches(action, index) {
  touchQueued = false;
  const r = pictureRect(), at = (v, from, size) => Math.round(Math.max(0, Math.min(1, (v - from) / size)) * 65535);
  if (!r.width || !r.height) return;
  send(IN_TOUCH, new Uint8Array([action, index, fingers.length, ...fingers.flatMap(f => [f.slot, ...i16(at(f.x, r.left, r.width)), ...i16(at(f.y, r.top, r.height))])]));
}
function touchDown(e) {
  e.preventDefault();
  if (fingers.length >= 10) return;
  if (e.pointerType === 'touch' && onPicture && !viewOnly && !appFullscreen && !fingers.length) {
    leaveCursor();
    lastAbs = -1;
    stage.classList.add('finger-active');
    pointTip(e);
    tip.hidden = false;
  } else hideTip();
  try { stage.setPointerCapture(e.pointerId); } catch (x) { /* fine */ }
  if (touchQueued) sendTouches(2, 0);
  let slot = 0;
  while (fingers.some(f => f.slot === slot)) slot++;
  fingers.push({ id: e.pointerId, slot, x: e.clientX, y: e.clientY });
  sendTouches(fingers.length === 1 ? 0 : 5, fingers.length - 1);
}
stage.addEventListener('pointermove', e => {
  const f = live && fingers.find(f => f.id === e.pointerId);
  if (!f) return;
  e.preventDefault();
  f.x = e.clientX; f.y = e.clientY;
  if (!tip.hidden) pointTip(e);
  if (DEBUG) noteInput();
  // Each finger has its own event: one message for all of them
  if (!touchQueued) { touchQueued = true; requestAnimationFrame(() => { if (touchQueued && fingers.length) sendTouches(2, 0); touchQueued = false; }); }
});
function touchUp(e, cancelled) {
  const index = fingers.findIndex(f => f.id === e.pointerId);
  if (index < 0) return;
  hideTip();
  if (cancelled) { sendTouches(3, 0); fingers.length = 0; return; }
  fingers[index].x = e.clientX; fingers[index].y = e.clientY;
  sendTouches(fingers.length === 1 ? 1 : 6, index);
  fingers.splice(index, 1);
}

// ---------------------------------------------------------------- input: keyboard
// KeyboardEvent.code → Linux input key code
const CODES = {
  Escape: 1, Digit1: 2, Digit2: 3, Digit3: 4, Digit4: 5, Digit5: 6, Digit6: 7, Digit7: 8, Digit8: 9, Digit9: 10, Digit0: 11,
  Minus: 12, Equal: 13, Backspace: 14, Tab: 15, KeyQ: 16, KeyW: 17, KeyE: 18, KeyR: 19, KeyT: 20, KeyY: 21, KeyU: 22,
  KeyI: 23, KeyO: 24, KeyP: 25, BracketLeft: 26, BracketRight: 27, Enter: 28, ControlLeft: 29, KeyA: 30, KeyS: 31,
  KeyD: 32, KeyF: 33, KeyG: 34, KeyH: 35, KeyJ: 36, KeyK: 37, KeyL: 38, Semicolon: 39, Quote: 40, Backquote: 41,
  ShiftLeft: 42, Backslash: 43, KeyZ: 44, KeyX: 45, KeyC: 46, KeyV: 47, KeyB: 48, KeyN: 49, KeyM: 50, Comma: 51,
  Period: 52, Slash: 53, ShiftRight: 54, NumpadMultiply: 55, AltLeft: 56, Space: 57, CapsLock: 58, F1: 59, F2: 60,
  F3: 61, F4: 62, F5: 63, F6: 64, F7: 65, F8: 66, F9: 67, F10: 68, NumLock: 69, ScrollLock: 70, Numpad7: 71, Numpad8: 72,
  Numpad9: 73, NumpadSubtract: 74, Numpad4: 75, Numpad5: 76, Numpad6: 77, NumpadAdd: 78, Numpad1: 79, Numpad2: 80,
  Numpad3: 81, Numpad0: 82, NumpadDecimal: 83, IntlBackslash: 86, F11: 87, F12: 88, IntlRo: 89, NumpadEnter: 96,
  ControlRight: 97, NumpadDivide: 98, PrintScreen: 99, AltRight: 100, Home: 102, ArrowUp: 103, PageUp: 104,
  ArrowLeft: 105, ArrowRight: 106, End: 107, ArrowDown: 108, PageDown: 109, Insert: 110, Delete: 111,
  AudioVolumeMute: 113, AudioVolumeDown: 114, AudioVolumeUp: 115, NumpadEqual: 117, Pause: 119, IntlYen: 124,
  MetaLeft: 125, MetaRight: 126, ContextMenu: 127,
};
// Soft keyboards (iPad) often leave code empty: named keys by their key instead
const NAMED = { Backspace: 14, Enter: 28, Tab: 15, Escape: 1, ArrowLeft: 105, ArrowRight: 106, ArrowUp: 103, ArrowDown: 108,
  Delete: 111, Home: 102, End: 107, PageUp: 104, PageDown: 109 };
// On a Mac or iPad keyboard, Command does what Ctrl does on the desktop (copy, paste, close)
const CMD_AS_CTRL = apple;

function scanOf(e) {
  let s = CODES[e.code] || NAMED[e.key] || 0;
  if (CMD_AS_CTRL && (e.code === 'MetaLeft' || e.code === 'MetaRight')) s = e.code === 'MetaLeft' ? 29 : 97;
  return s;
}
function sendKey(scan, down) {
  if (down) keysDown.add(scan); else if (!keysDown.delete(scan)) return;
  send(IN_KEY, new Uint8Array([scan >> 8, scan & 255, down ? 1 : 0]));
}
function sendText(s) {
  if (!s) return;
  send(IN_TEXT, new TextEncoder().encode(s));
}

// The desktop's shortcuts are those of a US keyboard: Ctrl+Z is the key that says Z here, wherever it is
const SHORTCUTS = { '-': 12, '=': 13, '+': 13, ',': 51, '.': 52 };
const shortcutOf = e => (/^[a-z]$/i.test(e.key) ? CODES['Key' + e.key.toUpperCase()] : SHORTCUTS[e.key]) || 0;

// A key that types a character here sends that character, whatever the layout, so Option+L on a German Mac is @.
// Shortcuts and keys that type nothing go as the key's place.
function typedChar(e) {
  if (!e.key || [...e.key].length !== 1 || e.key === ' ' || e.metaKey) return '';
  const altGr = e.getModifierState && e.getModifierState('AltGraph');
  if (e.ctrlKey && !altGr) return '';
  if (e.altKey && !altGr && !apple) return '';
  return e.key;
}
const typedKeys = new Set(), sentAs = new Map();
let dead = false;

window.addEventListener('keydown', e => {
  if (live && e.key === 'Escape' && !tools.classList.contains('hidden') && !locked()) {
    e.preventDefault();
    openBar(false);
    return;
  }
  if (!live || viewOnly || bar.contains(e.target)) return;
  // Input methods and accents need a text field; a key shows that there is a keyboard, so none opens on the screen
  if (document.activeElement !== kbd) kbd.focus({ preventScroll: true });
  if (e.isComposing || e.keyCode === 229) return;   // an input method is composing: its text comes at the end
  // An accent waits for its letter: the text field puts them together
  if (e.key === 'Dead') { dead = true; return; }
  if (dead && (typedChar(e) || e.key === ' ')) { dead = false; return; }
  const ch = typedChar(e);
  if (ch) {
    e.preventDefault();
    e.stopPropagation();
    // The Option or AltGr that made this character must not be held with it on the other side
    if (e.altKey || e.ctrlKey) for (const s of [29, 97, 56, 100]) sendKey(s, false);
    typedKeys.add(e.code || e.key);
    sendText(ch);
    return;
  }
  const scan = shortcutOf(e) || scanOf(e);
  if (!scan) return;
  e.preventDefault();
  e.stopPropagation();
  // The desktop repeats a held key itself
  if (keysDown.has(scan)) return;
  sentAs.set(e.code, scan);
  sendKey(scan, true);
}, true);
window.addEventListener('keyup', e => {
  if (!live || viewOnly) return;
  if (bar.contains(e.target) && !sentAs.has(e.code) && !typedKeys.has(e.code || e.key)) return;
  if (typedKeys.delete(e.code || e.key)) { e.preventDefault(); return; }
  const scan = sentAs.get(e.code) || scanOf(e);
  sentAs.delete(e.code);
  if (scan) { e.preventDefault(); sendKey(scan, false); }
  // Mac: no keyup for other keys while Command is held
  if (apple && (e.key === 'Meta')) releaseKeys();
}, true);

// Text from input methods and soft keyboards, through the hidden text field
let composing = false;
kbd.addEventListener('compositionstart', () => { composing = true; });
kbd.addEventListener('compositionend', e => { composing = dead = false; sendText(e.data); kbd.value = ''; });
kbd.addEventListener('input', e => {
  if (composing || e.isComposing) return;
  if (e.inputType === 'insertText' || e.inputType === 'insertReplacementText') sendText(e.data || kbd.value);
  else if (e.inputType === 'deleteContentBackward') { sendKey(14, true); sendKey(14, false); }
  else if (e.inputType === 'insertLineBreak') { sendKey(28, true); sendKey(28, false); }
  kbd.value = '';
});

// ---------------------------------------------------------------- staying on the page
let historyTrapped = false;
function trapHistory() {
  if (historyTrapped) return;
  historyTrapped = true;
  try { history.pushState({ xdesx: 1 }, '', location.href); } catch (e) { /* file */ }
}
window.addEventListener('popstate', () => {
  if (!live) return;
  try { history.pushState({ xdesx: 1 }, '', location.href); } catch (e) { /* file */ }
  flash(T.backBlocked, 2500);
});
window.addEventListener('beforeunload', e => {
  if (!live || viewOnly) return;
  e.preventDefault();
  e.returnValue = true;
});
for (const ev of ['contextmenu', 'dragstart', 'selectstart', 'gesturestart', 'gesturechange', 'gestureend', 'dblclick']) {
  document.addEventListener(ev, e => e.preventDefault(), { passive: false });
}
// No pinch zoom, pull to refresh or rubber band from the page itself
document.addEventListener('touchmove', e => e.preventDefault(), { passive: false });
document.addEventListener('touchstart', e => { if (e.touches.length > 1) e.preventDefault(); }, { passive: false });
window.addEventListener('blur', () => { leaveCursor(); releaseAll(); });
document.addEventListener('visibilitychange', () => {
  if (document.hidden) { releaseAll(); return; }
  if (!live && !quitting && (!ws || ws.readyState > 1)) connect();
  requestWakeLock();
});

let wakeLock = null;
function requestWakeLock() {
  if (!('wakeLock' in navigator) || document.hidden) return;
  navigator.wakeLock.request('screen').then(l => { wakeLock = l; }).catch(() => {});
}

// Wake lock needs https. A video with sound, playing and not looping by itself, keeps the screen on as well; its sound is
// silence. Browsers start sound only from a tap, and on a touch screen that is the finger's lift, not its landing.
fetch('/awake.mp4').then(r => r.blob()).then(b => { awake.src = URL.createObjectURL(b); }).catch(() => {});
awake.addEventListener('timeupdate', () => { if (awake.currentTime > awake.duration - 5) awake.currentTime = 0; });
// Opened from an iPad's home screen, the status bar lies over the picture until the page is full screen, which needs a tap
// too: the first one on the picture does it. Once, so that the user can leave it
let wentFull = false;
for (const ev of ['touchend', 'click']) document.addEventListener(ev, e => {
  if (!live) return;
  if (navigator.standalone && !wentFull && !bar.contains(e.target)) {
    wentFull = true;
    if (!fullscreenEl()) toggleFullscreen();
  }
  if (sound) sound.unlock();
  if (awake.paused) awake.play().catch(() => {});
});

// ---------------------------------------------------------------- toolbar
function fullscreenEl() { return document.fullscreenElement || document.webkitFullscreenElement; }
function toggleFullscreen() {
  const d = document.documentElement;
  // Chrome and the like on an iPad (CriOS, FxiOS, EdgiOS): the video itself. For a page that is full screen their toolbar
  // goes on taking its height and leaves the top empty; Safari's does not, and the page keeps its tools there.
  // An iPhone may have no other full screen
  if (apple && (/iOS\//.test(navigator.userAgent) || !(d.requestFullscreen || d.webkitRequestFullscreen)) && viewOnly && rtcVideo.classList.contains('on') && rtcVideo.webkitSupportsFullscreen) {
    try { rtcVideo.webkitEnterFullscreen(); return; } catch (e) { noteError(e); }
  }
  if (fullscreenEl()) { (document.exitFullscreen || document.webkitExitFullscreen).call(document); return; }
  const req = d.requestFullscreen || d.webkitRequestFullscreen;
  if (!req) return;
  const p = req.call(d, { navigationUI: 'hide' });
  const after = () => {
    // Chrome: Esc, Ctrl+W and the like go to the desktop instead of the browser while full screen
    if (navigator.keyboard && navigator.keyboard.lock) navigator.keyboard.lock().catch(() => {});
    if (screen.orientation && screen.orientation.lock) screen.orientation.lock('landscape').catch(() => {});
  };
  if (p && p.then) p.then(after).catch(() => {}); else after();
}
function toolLabel(id, off, on, active) {
  const button = $(id);
  button.title = button.querySelector('span').textContent = T[active ? on : off];
  button.setAttribute('aria-label', button.title);
  button.classList.toggle('on', !!active);
}
function showWindowAction(active) {
  hideTip();
  appFullscreen = active && !viewOnly;
  $('b-window').classList.toggle('hidden', !appFullscreen);
}
function onFullscreen() { toolLabel('b-full', 'full', 'exitFull', !!fullscreenEl()); }
document.addEventListener('fullscreenchange', onFullscreen);
document.addEventListener('webkitfullscreenchange', onFullscreen);

for (const key of ['back', 'window', 'full', 'kbd', 'sound', 'quit']) toolLabel('b-' + key, key);
onFullscreen();
$('handle').setAttribute('aria-label', T.tools);
// The phone does the actions for whatever is on the picture (receiver/PROTOCOL.md ANDROID)
$('b-back').addEventListener('click', () => send(IN_ANDROID, new Uint8Array([1])));
$('b-window').addEventListener('click', () => {
  if (live && !viewOnly && appFullscreen && ws && ws.readyState === 1)
    ws.send(JSON.stringify({ action: 'returnWindow' }));
});
$('b-touch').addEventListener('click', () => {
  if (fingers.length) sendTouches(3, 0);
  fingers.length = 0;
  hideTip();
  onPicture = !onPicture;
  store.set('touch', onPicture ? 'finger' : 'trackpad');
  showTouchMode();
  flash(onPicture ? T.fingerHint : T.trackpadHint, 5000);
});
$('b-full').addEventListener('click', toggleFullscreen);
$('b-kbd').addEventListener('click', () => {
  if (document.activeElement === kbd) { kbd.blur(); return; }
  kbd.value = '';
  kbd.focus();
});
$('b-sound').addEventListener('click', () => { if (sound) sound.unlock(); });
$('b-quit').addEventListener('click', () => {
  // No confirm(): the browsers in projectors and TVs often show none and answer no. "Connect again" undoes a wrong press
  quitting = true;
  // Let go of keys and buttons first: the phone stops reading at BYE (item 8)
  releaseAll();
  send(BYE);
  live = false;
  stopSession();
  if (ws) ws.close();
  show(T.bye, { button: T.reconnect });
});
// Nothing on the bar reaches the picture
bar.addEventListener('pointerdown', e => e.stopPropagation());

let barTimer = 0, overBar = false;
function idleBar() {
  clearTimeout(barTimer);
  if (!overBar && !tools.classList.contains('hidden') && !bar.contains(document.activeElement)) barTimer = setTimeout(() => openBar(false), 6000);
}
function openBar(open) {
  clearTimeout(barTimer);
  tools.classList.toggle('hidden', !open);
  handle.setAttribute('aria-expanded', String(open));
  if (open) idleBar();
  else if (bar.contains(document.activeElement)) document.activeElement.blur();
}
handle.addEventListener('click', () => openBar(tools.classList.contains('hidden')));
bar.addEventListener('pointerenter', e => {
  if (e.pointerType === 'mouse') { overBar = true; clearTimeout(barTimer); }
});
bar.addEventListener('pointerleave', () => { overBar = false; idleBar(); });
bar.addEventListener('focusin', () => clearTimeout(barTimer));
bar.addEventListener('focusout', idleBar);
bar.addEventListener('mousedown', e => e.preventDefault());
tools.addEventListener('click', idleBar);
stage.addEventListener('pointerdown', () => {
  if (!tools.classList.contains('hidden')) openBar(false);
}, true);
// Leave the pointer free after Esc so the user can click the handle.
document.addEventListener('pointerlockchange', () => {
  if (!locked() && live) { mouseUnlockedOnPurpose = true; setTimeout(() => { mouseUnlockedOnPurpose = false; }, 600); }
});

let flashTimer = 0;
function flash(text, ms) {
  if (!text) return;
  hint.textContent = text;
  hint.classList.remove('hidden');
  clearTimeout(flashTimer);
  flashTimer = setTimeout(() => hint.classList.add('hidden'), ms || 2500);
}

// ---------------------------------------------------------------- start
stage.classList.add('free');
titleEl.textContent = T.title;
footEl.textContent = T.foot;
const standalone = matchMedia('(display-mode: standalone), (display-mode: fullscreen)').matches || navigator.standalone;
noteEl.textContent = standalone ? '' : T.noteHttp;
// Once the window has its new shape, not on the way there: each size is a new desktop size and a new encoder
let resizeTimer = 0;
function resized() {
  if (sprite) positionCursor(pictureRect().scale);
  clearTimeout(resizeTimer);
  resizeTimer = setTimeout(() => { if (live) send(SIZE, new Uint8Array([...pageSize(), Math.round(160 * pixelRatio())].flatMap(u16))); }, 300);
}
window.addEventListener('resize', resized);
rtcVideo.addEventListener('webkitbeginfullscreen', resized);
// iPadOS stops a video that leaves its full screen
rtcVideo.addEventListener('webkitendfullscreen', () => { resized(); rtcVideo.play().catch(() => { /* the next tap */ }); });
requestWakeLock();
detected.then(() => connect(), () => connect());
})();
