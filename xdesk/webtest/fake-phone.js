#!/usr/bin/env node
// Test the web display page without a phone: serves lorie-app/src/main/assets/web/ and speaks its WebSocket protocol,
// answering the hello and streaming an Annex B H.264 or HEVC (.h265) file (with access unit delimiters, no B-frames) in a
// loop at its frame rate.
// RTC=path/to/xdeskrtc (webrtc/check.sh builds it) moves the video to WebRTC as the phone does; DROP=2 loses that many
// percent of its packets, DELAY=20 holds each back that many ms, both towards the browser, and DEAD=8 lets nothing through
// from 8 s on.
// CLOSE=3 cuts a page's first connection after 3 s: it must come back by itself, as a retry.
// INPUT=1 lets the page work the desktop, LOG_INPUT=1 prints what it sends, CURSOR=file.png is the desktop's cursor.
// Pages opened with ?debug send their decoder statistics, which are printed here.
//
//   node fake-phone.js stream.h264 [port=47199] [fps=30]
//   ffmpeg -f lavfi -i testsrc2=size=1280x720:rate=30 -t 10 -c:v libx264 -bf 0 -g 60 -x264-params aud=1 -f h264 stream.h264
'use strict';
const http = require('http'), fs = require('fs'), path = require('path'), crypto = require('crypto');

const file = process.argv[2], port = +(process.argv[3] || 47199), fps = +(process.argv[4] || 30);
if (!file) { console.error('usage: node fake-phone.js stream.h264 [port] [fps]'); process.exit(2); }
const web = path.join(__dirname, '../../lorie-app/src/main/assets/web');

// Access units, split at access unit delimiters; parameter sets go out separately as codec config, as from MediaCodec
const data = fs.readFileSync(file);
function nals(b) {
  const out = []; let i = 0, start = -1;
  while (i + 2 < b.length) {
    if (b[i] === 0 && b[i + 1] === 0 && b[i + 2] === 1) { if (start >= 0) out.push(b.subarray(start, i > 0 && b[i - 1] === 0 ? i - 1 : i)); i += 3; start = i; } else i++;
  }
  if (start >= 0) out.push(b.subarray(start));
  return out;
}
const sc = Buffer.from([0, 0, 0, 1]), hevc = file.endsWith('.h265');
let config = [], units = [], cur = null;
for (const n of nals(data)) {
  // HEVC: 35 delimiter, 32 to 34 parameter sets, 16 to 21 key pictures
  const h = n[0] >> 1 & 63, t = !hevc ? n[0] & 31 : h === 35 ? 9 : h >= 32 && h <= 34 ? 7 : h >= 16 && h <= 21 ? 5 : 1;
  if (t === 9) { if (cur && cur.parts.length) units.push(cur); cur = { key: false, parts: [] }; continue; }
  if (t === 7 || t === 8) { if (config.length < (hevc ? 6 : 4)) config.push(sc, n); continue; }
  if (!cur) cur = { key: false, parts: [] };
  if (t === 5) cur.key = true;
  cur.parts.push(sc, n);
}
if (cur && cur.parts.length) units.push(cur);
config = Buffer.concat(config);
units = units.map(u => ({ key: u.key, data: Buffer.concat(u.parts) }));
console.log(`${units.length} frames, ${units.filter(u => u.key).length} key, ${hevc ? 'HEVC' : 'H.264'}`);
const W = +(process.env.W || 1280), H = +(process.env.H || 720);

function message(type, payload) {
  const b = Buffer.alloc(5 + payload.length);
  b[0] = type; b.writeUInt32BE(payload.length, 1); payload.copy(b, 5);
  return b;
}
function wsFrame(op, payload) {
  const n = payload.length;
  const head = n < 126 ? Buffer.from([0x80 | op, n]) : n < 65536 ? Buffer.from([0x80 | op, 126, n >> 8, n & 255])
    : (() => { const h = Buffer.alloc(10); h[0] = 0x80 | op; h[1] = 127; h.writeBigUInt64BE(BigInt(n), 2); return h; })();
  return Buffer.concat([head, payload]);
}

const types = { '.html': 'text/html; charset=utf-8', '.js': 'text/javascript', '.css': 'text/css', '.webmanifest': 'application/manifest+json', '.mp4': 'video/mp4' };
const server = http.createServer((req, res) => {
  const p = req.url.split('?')[0];
  const f = p === '/' ? 'index.html' : p.slice(1);
  if (f === 'icon.png') { res.writeHead(404); return res.end(); }
  fs.readFile(path.join(web, path.basename(f)), (e, b) => {
    if (e) { res.writeHead(404); return res.end(); }
    res.writeHead(200, { 'Content-Type': types[path.extname(f)] || 'application/octet-stream', 'Cache-Control': 'no-cache' });
    res.end(b);
  });
});

server.on('upgrade', (req, sock) => {
  const accept = crypto.createHash('sha1').update(req.headers['sec-websocket-key'] + '258EAFA5-E914-47DA-95CA-C5AB0DC85B11').digest('base64');
  sock.write(`HTTP/1.1 101 Switching Protocols\r\nUpgrade: websocket\r\nConnection: Upgrade\r\nSec-WebSocket-Accept: ${accept}\r\n\r\n`);
  sock.setNoDelay(true);
  let rtc = null, rtcOn = false, placed = false;
  let buf = Buffer.alloc(0), timer = null, live = false, inputs = 0, t0 = Date.now(), i = 0;
  const send = (op, b) => { if (!sock.destroyed) sock.write(wsFrame(op, b)); };
  sock.on('data', d => {
    buf = Buffer.concat([buf, d]);
    while (buf.length >= 2) {
      let n = buf[1] & 127, o = 2;
      if (n === 126) { if (buf.length < 4) return; n = buf.readUInt16BE(2); o = 4; } else if (n === 127) { if (buf.length < 10) return; n = Number(buf.readBigUInt64BE(2)); o = 10; }
      if (buf.length < o + 4 + n) return;
      const mask = buf.subarray(o, o + 4), p = Buffer.from(buf.subarray(o + 4, o + 4 + n));
      for (let i = 0; i < n; i++) p[i] ^= mask[i & 3];
      const op = buf[0] & 15;
      buf = buf.subarray(o + 4 + n);
      if (op === 8) { sock.end(); return; }
      if (op === 1) {
        const m = JSON.parse(p.toString());
        if (m.hello) {
          console.log('hello', m.name, m.w + 'x' + m.h, 'hevc', m.hevc, 'retry', m.retry, 'hidden', m.hidden);
          if (process.env.CLOSE && !m.retry) setTimeout(() => sock.destroy(), process.env.CLOSE * 1000);
          send(1, Buffer.from(JSON.stringify({ status: 'ok', view: !process.env.INPUT, phone: 'fake phone', w: W, h: H })));
          live = true; start();
          if (process.env.RTC && m.rtc) rtc = openRtc(sock.localAddress.replace('::ffff:', ''), sdp => send(1, Buffer.from(JSON.stringify({ rtc: sdp }))));
        } else if (m.rtc === 'slow') console.log('rtc slow');
        else if (m.rtc === 'stop') { console.log('rtc stop'); if (rtc) rtc.close(); rtc = null; rtcOn = false; i = 0;
        } else if (m.rtc) { console.log('rtc answer', /m=video 0 /.test(m.rtc) ? 'refused' : 'ok'); if (process.env.LOG_SDP) console.log(m.rtc); if (rtc) rtc.put('A', Buffer.from(m.rtc));
        } else if (m.debug) console.log('debug', JSON.stringify(m.debug));
      } else if (op === 2 && p.length >= 5) {
        const t = p[0];
        if (t === 8) { console.log('KEY_FRAME requested'); i = 0; }
        else if (t === 7) console.log('SIZE', p.readUInt16BE(5) + 'x' + p.readUInt16BE(7), p.readUInt16BE(9));
        else if (t === 9) { const c = Buffer.alloc(8); c.writeBigUInt64BE(BigInt(Math.round((Date.now() - t0) * 1000))); send(2, message(9, Buffer.concat([p.subarray(5, 13), c]))); }
        else if (t === 25 && process.env.CURSOR && !placed) {
          // The first placement of the pointer: the browser shows its own from now on, with the desktop's shape
          placed = true;
          send(2, message(14, Buffer.from([1])));
          send(1, Buffer.from(JSON.stringify({ cursor: 'data:image/png;base64,' + fs.readFileSync(process.env.CURSOR).toString('base64'), x: 4, y: 4 })));
        } else if (t >= 20 && process.env.LOG_INPUT) console.log('in', t, p.subarray(5).toString('hex'));
        else if (t >= 20) { inputs++; if (inputs % 50 === 1) console.log('input type', t, 'count', inputs); }
      }
    }
  });
  sock.on('close', () => { clearInterval(timer); if (rtc) rtc.close(); console.log('closed'); });
  sock.on('error', () => {});
  function start() {
    const fmt = Buffer.alloc(8); fmt.writeUInt32BE(hevc ? 0x68323635 : 0x68323634, 0); fmt.writeUInt16BE(W, 4); fmt.writeUInt16BE(H, 6);
    send(2, message(1, fmt));
    const head = (pts, flags) => { const h = Buffer.alloc(9); h.writeBigUInt64BE(BigInt(pts), 0); h[8] = flags; return h; };
    send(2, message(2, Buffer.concat([head(0, 1), config])));
    t0 = Date.now();
    timer = setInterval(() => {
      const u = units[i % units.length];
      // Loop from the first frame again: it is a key frame
      const pts = Math.round((Date.now() - t0) * 1000);
      if (rtc && rtc.open && u.key && !rtcOn) { rtcOn = true; console.log('video over rtc'); }
      // As on the phone, a lost connection ends it there too
      if (rtcOn && !rtc.open) { rtcOn = false; i = 0; console.log('video over tcp'); }
      if (rtcOn) {
        const clock = Buffer.alloc(4); clock.writeUInt32BE(Math.floor(pts * 9 / 100) % 4294967296);
        rtc.put('V', Buffer.concat(u.key ? [clock, config, u.data] : [clock, u.data]));
        send(2, message(2, head(pts, (u.key ? 2 : 0) | 4)));
      } else send(2, message(2, Buffer.concat([head(pts, u.key ? 2 : 0), u.data])));
      if (i % 25 === 0) { const pcm = Buffer.alloc(3840 * 2); send(2, message(4, Buffer.concat([Buffer.alloc(8), pcm]))); }
      i++;
    }, 1000 / fps);
  }
});
// The phone's side of WebRTC, and between it and the browser a network that loses and delays
function openRtc(address, offer) {
  const child = require('child_process').spawn(process.env.RTC, [address, hevc ? 'h265' : 'h264'], { stdio: ['pipe', 'pipe', 'inherit'] });
  const drop = +(process.env.DROP || 0) / 100, delay = +(process.env.DELAY || 0);
  const dead = process.env.DEAD ? Date.now() + process.env.DEAD * 1000 : Infinity;
  const dgram = require('dgram'), front = dgram.createSocket('udp4'), back = dgram.createSocket('udp4');
  let peer = null, real = 0, buf = Buffer.alloc(0);
  const r = { open: false,
    put(type, b) { const h = Buffer.alloc(5); h[0] = type.charCodeAt(0); h.writeUInt32BE(b.length, 1); if (child.stdin.writable) child.stdin.write(Buffer.concat([h, b])); },
    close() { child.stdin.end(); try { front.close(); back.close(); } catch (e) { /* closed */ } } };
  front.on('message', (m, from) => { if (Date.now() > dead) return; peer = from; back.send(m, real, address); });
  back.on('message', m => {
    if (!peer || Math.random() < drop || Date.now() > dead) return;
    const go = () => { try { front.send(m, peer.port, peer.address); } catch (e) { /* closed */ } };
    if (delay) setTimeout(go, delay); else go();
  });
  back.bind(0, address);
  child.stdin.on('error', () => {});
  child.on('exit', () => { r.open = false; });
  child.stdout.on('data', d => {
    buf = Buffer.concat([buf, d]);
    while (buf.length >= 5 && buf.length >= 5 + buf.readUInt32BE(1)) {
      const type = String.fromCharCode(buf[0]), b = buf.subarray(5, 5 + buf.readUInt32BE(1));
      buf = buf.subarray(5 + b.length);
      if (type === 'S') { r.open = (b[0] & 3) === 1; console.log('rtc state', b[0]); continue; }
      let sdp = b.toString();
      if (!drop && !delay && dead === Infinity) { offer(sdp); continue; }
      real = +sdp.match(/a=candidate:\S+ 1 UDP \d+ \S+ (\d+)/i)[1];
      front.bind(0, address, () => offer(sdp.replace(/(a=candidate:\S+ 1 UDP \d+ \S+ )\d+/i, '$1' + front.address().port)));
    }
  });
  return r;
}
server.listen(port, '0.0.0.0', () => console.log('fake phone on port ' + port));
