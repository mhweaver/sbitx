import assert from 'node:assert/strict';
import { spawn } from 'node:child_process';
import fs from 'node:fs';
import net from 'node:net';
import os from 'node:os';
import path from 'node:path';

const ROOT = process.cwd();
const BIN = path.join(ROOT, 'sbitxd-mock');
const HTTP_PORT = Number(process.env.SBITXD_HTTP_PORT || 18080);
const RIG_PORT = Number(process.env.SBITXD_RIG_PORT || 14532);
const PASSKEY = process.env.SBITXD_PASSKEY || 'secret';
const BASE_HTTP = `http://127.0.0.1:${HTTP_PORT}`;
const BASE_WS = `ws://127.0.0.1:${HTTP_PORT}/ws/v1`;

function sleep(ms) {
  return new Promise((r) => setTimeout(r, ms));
}

class WsClient {
  constructor(url) {
    this.url = url;
    this.ws = null;
    this.jsonQueue = [];
    this.binQueue = [];
    this.waiters = [];
  }

  connect() {
    return new Promise((resolve, reject) => {
      const ws = new WebSocket(this.url);
      ws.binaryType = 'arraybuffer';
      this.ws = ws;
      ws.addEventListener('open', () => resolve());
      ws.addEventListener('error', (e) => reject(e));
      ws.addEventListener('message', (ev) => {
        if (typeof ev.data === 'string') {
          const msg = JSON.parse(ev.data);
          this.jsonQueue.push(msg);
          this._notify();
        } else {
          const buf = Buffer.from(ev.data);
          this.binQueue.push(buf);
          this._notify();
        }
      });
    });
  }

  _notify() {
    const remaining = [];
    for (const w of this.waiters) {
      if (w.check()) {
        clearTimeout(w.timer);
      } else {
        remaining.push(w);
      }
    }
    this.waiters = remaining;
  }

  sendJson(type, payload = {}, id = undefined) {
    const msg = { v: 1, type, payload };
    if (id !== undefined) msg.id = String(id);
    this.ws.send(JSON.stringify(msg));
  }

  sendBin(buf) {
    this.ws.send(buf);
  }

  waitJson(predicate, timeoutMs = 4000, label = 'json message') {
    const existingIdx = this.jsonQueue.findIndex(predicate);
    if (existingIdx >= 0) {
      const [item] = this.jsonQueue.splice(existingIdx, 1);
      return Promise.resolve(item);
    }
    return new Promise((resolve, reject) => {
      const waiter = {
        check: () => {
          const idx = this.jsonQueue.findIndex(predicate);
          if (idx >= 0) {
            const [item] = this.jsonQueue.splice(idx, 1);
            resolve(item);
            return true;
          }
          return false;
        },
        timer: setTimeout(() => {
          reject(new Error(`Timeout waiting for ${label} (${timeoutMs}ms)`));
        }, timeoutMs),
      };
      this.waiters.push(waiter);
    });
  }

  waitBin(frameType, timeoutMs = 4000, label = `binary 0x${frameType.toString(16)}`) {
    const pred = (b) => b.length > 0 && b[0] === frameType;
    const existingIdx = this.binQueue.findIndex(pred);
    if (existingIdx >= 0) {
      const [item] = this.binQueue.splice(existingIdx, 1);
      return Promise.resolve(item);
    }
    return new Promise((resolve, reject) => {
      const waiter = {
        check: () => {
          const idx = this.binQueue.findIndex(pred);
          if (idx >= 0) {
            const [item] = this.binQueue.splice(idx, 1);
            resolve(item);
            return true;
          }
          return false;
        },
        timer: setTimeout(() => {
          reject(new Error(`Timeout waiting for ${label} (${timeoutMs}ms)`));
        }, timeoutMs),
      };
      this.waiters.push(waiter);
    });
  }

  drainBin(frameType) {
    this.binQueue = this.binQueue.filter((b) => b[0] !== frameType);
  }

  close() {
    if (this.ws && this.ws.readyState <= 1) {
      this.ws.close();
    }
  }
}

function parseSpectrumFrame(buf) {
  assert.ok(buf.length >= 48, 'spectrum frame must be >= 48 bytes');
  const frameType = buf.readUInt8(0);
  const flags = buf.readUInt8(1);
  const count = buf.readUInt16LE(2);
  const fftBins = buf.readUInt16LE(4);
  const decimation = buf.readUInt16LE(6);
  const firstHz = buf.readDoubleLE(8);
  const binStepHz = buf.readDoubleLE(16);
  const vfoHz = Number(buf.readBigUInt64LE(24));
  const sampleEnd = Number(buf.readBigUInt64LE(32));
  const sampleEndMs = Number(buf.readBigUInt64LE(40));
  assert.equal(buf.length, 48 + count * 2, 'spectrum payload must match count * 2 bytes');
  return { frameType, flags, count, fftBins, decimation, firstHz, binStepHz, vfoHz, sampleEnd, sampleEndMs };
}

function rigctldCmd(cmd) {
  return new Promise((resolve, reject) => {
    const sock = net.createConnection({ host: '127.0.0.1', port: RIG_PORT });
    let data = '';
    const timer = setTimeout(() => {
      sock.destroy();
      reject(new Error(`rigctld timeout for "${cmd}"`));
    }, 3000);
    sock.on('connect', () => sock.write(cmd + '\n'));
    sock.on('data', (chunk) => {
      data += chunk.toString('utf8');
      const lines = data.split('\n').filter(Boolean);
      const expectedLines = (cmd === 'm' || cmd === 's') ? 2 : 1;
      if (lines.length >= expectedLines) {
        clearTimeout(timer);
        sock.end();
        resolve(lines);
      }
    });
    sock.on('error', (err) => {
      clearTimeout(timer);
      reject(err);
    });
  });
}

let passed = 0;
let failed = 0;
async function runTest(name, fn) {
  try {
    await fn();
    passed++;
    console.log(`  [PASS] ${name}`);
  } catch (err) {
    failed++;
    console.error(`  [FAIL] ${name}: ${err.message}`);
  }
}

await runTest('http_health_and_auth_rejection', async () => {
  const res = await fetch(`${BASE_HTTP}/api/v1/health`);
  assert.equal(res.status, 200);
  const body = await res.json();
  assert.equal(body.ok, true);
  assert.equal(body.rig, 'sbitx');
  assert.equal(body.tx, false);

  const bad = new WsClient(BASE_WS);
  await bad.connect();
  bad.sendJson('session.hello', { client: 'test', passkey: 'wrong-key' }, 'bad-1');
  const err = await bad.waitJson((m) => m.type === 'error', 3000, 'AUTH_FAILED');
  assert.equal(err.payload.code, 'AUTH_FAILED');
  bad.close();
});

await runTest('ws_state_sync_and_rig_set_multi_client', async () => {
  const a = new WsClient(BASE_WS);
  const b = new WsClient(BASE_WS);
  await Promise.all([a.connect(), b.connect()]);

  a.sendJson('session.hello', { client: 'test-a', passkey: PASSKEY }, 'a1');
  b.sendJson('session.hello', { client: 'test-b', passkey: PASSKEY }, 'b1');
  const wa = await a.waitJson((m) => m.type === 'session.welcome');
  await b.waitJson((m) => m.type === 'session.welcome');
  assert.equal(wa.payload.protocol_version, 1);
  assert.ok(wa.payload.capabilities.controls.includes('IF'));
  assert.ok(wa.payload.capabilities.controls.includes('DRIVE'));

  await a.waitJson((m) => m.type === 'state.snapshot');
  await b.waitJson((m) => m.type === 'state.snapshot');

  a.sendJson('rig.set', { freq_hz: 14200000, mode: 'USB', bw_low_hz: 200, bw_high_hz: 2800 }, 'r1');
  const patchB = await b.waitJson((m) => m.type === 'state.patch' && m.payload.freq_hz === 14200000, 3000, 'freq patch');
  assert.equal(patchB.payload.mode, 'USB');
  assert.equal(patchB.payload.bw_high_hz, 2800);

  a.sendJson('rig.set', { vfo_swap: true }, 'r2');
  const swapB = await b.waitJson((m) => m.type === 'state.patch' && m.payload.vfo_b_hz === 14200000, 3000, 'vfo_swap patch');
  assert.equal(swapB.payload.freq_hz, 7074000);

  // Restore to 14074000 FT8 for subsequent tests
  a.sendJson('rig.set', { freq_hz: 14074000, mode: 'FT8' }, 'r3');
  await b.waitJson((m) => m.type === 'state.patch' && m.payload.freq_hz === 14074000 && m.payload.mode === 'FT8');

  a.close();
  b.close();
});

await runTest('native_binary_spectrum_preserves_resolution_across_zoom', async () => {
  const c = new WsClient(BASE_WS);
  await c.connect();
  c.sendJson('session.hello', {
    client: 'spec-test',
    passkey: PASSKEY,
    subscriptions: ['state', 'spectrum'],
  }, 's1');
  await c.waitJson((m) => m.type === 'session.welcome');

  c.sendJson('pan.configure', {
    enabled: true,
    display_span_hz: 48000,
    center_hz: 0,
    display_width_px: 1024,
    max_bins: 0,
    refresh_ms: 40,
  });
  c.drainBin(0x01);
  const fullBuf = await c.waitBin(0x01, 4000, 'full-span 0x01');
  const full = parseSpectrumFrame(fullBuf);
  assert.ok(full.count > 100 && full.count <= 2048);
  assert.ok(full.fftBins >= 1024);
  assert.ok(full.binStepHz < 0);

  // Zoom into 10 kHz span and verify bin step becomes strictly finer (native FFT, not resampled!)
  c.sendJson('pan.configure', {
    enabled: true,
    display_span_hz: 10000,
    center_hz: 1500,
    display_width_px: 1024,
    max_bins: 0,
    refresh_ms: 40,
  });
  await sleep(120);
  c.drainBin(0x01);
  let zoomed = null;
  for (let i = 0; i < 6; i++) {
    const zBuf = await c.waitBin(0x01, 3000, 'zoomed 0x01');
    const cand = parseSpectrumFrame(zBuf);
    if (Math.abs(cand.binStepHz) < Math.abs(full.binStepHz) * 0.6) {
      zoomed = cand;
      break;
    }
  }
  assert.ok(zoomed, 'zoomed native FFT frame should have strictly finer bin_step_hz');
  assert.ok(zoomed.decimation >= full.decimation);
  c.close();
});

await runTest('binary_audio_rx_stream_and_tx_ptt_gate', async () => {
  const c = new WsClient(BASE_WS);
  await c.connect();
  c.sendJson('session.hello', {
    client: 'audio-test',
    passkey: PASSKEY,
    subscriptions: ['state', 'audio_rx'],
  }, 'aud1');
  await c.waitJson((m) => m.type === 'session.welcome');

  const rxBuf = await c.waitBin(0x02, 4000, 'RX audio 0x02');
  assert.ok(rxBuf.length > 16);
  assert.equal(rxBuf.readUInt8(0), 0x02);
  assert.equal(rxBuf.readUInt8(1), 0x01); // PCM16
  assert.equal(rxBuf.readUInt16LE(2), 16000);
  const nSamples = rxBuf.readUInt16LE(12);
  const payloadBytes = rxBuf.readUInt16LE(14);
  assert.equal(payloadBytes, nSamples * 2);
  assert.equal(rxBuf.length, 16 + payloadBytes);

  // Sending 0x03 TX audio without holding PTT lease must be rejected
  const txPkt = Buffer.alloc(16 + 320 * 2);
  txPkt.writeUInt8(0x03, 0);
  txPkt.writeUInt8(0x01, 1);
  txPkt.writeUInt16LE(16000, 2);
  txPkt.writeUInt32LE(1, 4);
  txPkt.writeUInt32LE(100, 8);
  txPkt.writeUInt16LE(320, 12);
  txPkt.writeUInt16LE(640, 14);
  c.sendBin(txPkt);
  const err = await c.waitJson((m) => m.type === 'error' && m.payload.code === 'PTT_NOT_OWNER', 3000, 'TX audio gate');
  assert.equal(err.payload.code, 'PTT_NOT_OWNER');
  c.close();
});

await runTest('digi_ftx_queue_and_logbook_adif', async () => {
  const c = new WsClient(BASE_WS);
  await c.connect();
  c.sendJson('session.hello', { client: 'digi-test', passkey: PASSKEY }, 'd1');
  await c.waitJson((m) => m.type === 'session.welcome');

  const dec = await c.waitJson((m) => m.type === 'digi.decode' && m.payload.spans.length > 0, 6000, 'sim digi.decode');
  assert.ok(dec.payload.row > 0);
  c.sendJson('digi.click_row', { row: dec.payload.row }, 'd2');
  const q = await c.waitJson((m) => m.type === 'digi.queue' && m.payload.selected.call.length > 0, 3000, 'digi.queue selected');
  assert.ok(q.payload.selected.call.length >= 3);

  c.sendJson('log.add', { call: 'W1AW', grid: 'FN31', rst_sent: '-05', rst_rcvd: '-08', comments: 'int-test' }, 'l1');
  const lr = await c.waitJson((m) => m.type === 'log.results', 3000, 'log.results');
  assert.ok(lr.payload.rows.some((r) => r.call === 'W1AW'));

  const adifRes = await fetch(`${BASE_HTTP}/api/v1/adif`);
  assert.equal(adifRes.status, 200);
  const adifText = await adifRes.text();
  assert.ok(adifText.includes('<CALL:4>W1AW'));
  assert.ok(adifText.includes('<GRIDSQUARE:4>FN31'));
  assert.ok(adifText.includes('<EOR>'));
  c.close();
});

await runTest('rigctld_tcp_parity', async () => {
  assert.deepEqual(await rigctldCmd('F 7074000'), ['RPRT 0']);
  assert.deepEqual(await rigctldCmd('f'), ['7074000']);
  assert.deepEqual(await rigctldCmd('M USB 2400'), ['RPRT 0']);
  const m = await rigctldCmd('m');
  assert.equal(m[0], 'USB');
  assert.equal(m[1], '2400');

  // Persistent rigctld session for PTT lease
  const sock = net.createConnection({ host: '127.0.0.1', port: RIG_PORT });
  await new Promise((res, rej) => { sock.once('connect', res); sock.once('error', rej); });
  const sendLine = (cmd) => new Promise((res, rej) => {
    const timer = setTimeout(() => rej(new Error(`rigctld persistent timeout: ${cmd}`)), 2000);
    sock.once('data', (chunk) => {
      clearTimeout(timer);
      res(chunk.toString('utf8').trim());
    });
    sock.write(cmd + '\n');
  });

  assert.equal(await sendLine('t'), '0');
  assert.equal(await sendLine('T 1'), 'RPRT 0');
  assert.equal(await sendLine('t'), '1');
  assert.equal(await sendLine('T 0'), 'RPRT 0');
  assert.equal(await sendLine('t'), '0');

  // Also verify closing rigctld socket while keyed drops TX automatically
  assert.equal(await sendLine('T 1'), 'RPRT 0');
  sock.destroy();
  await sleep(150);
  assert.deepEqual(await rigctldCmd('t'), ['0']);
});

await runTest('ptt_watchdog_heartbeat_hold_and_clean_release', async () => {
  const c = new WsClient(BASE_WS);
  await c.connect();
  c.sendJson('session.hello', { client: 'wd-hold', passkey: PASSKEY }, 'w1');
  await c.waitJson((m) => m.type === 'session.welcome');

  c.sendJson('ptt.acquire', { mode: 'tx', ttl_ms: 1000 }, 'p1');
  const granted = await c.waitJson((m) => m.type === 'ptt.granted', 3000, 'ptt.granted');
  const leaseId = granted.payload.lease_id;
  assert.equal(granted.payload.ttl_ms, 1000);

  // Send heartbeats for 1500ms (> 1000ms TTL) -> must stay keyed!
  for (let i = 0; i < 5; i++) {
    await sleep(300);
    c.sendJson('ptt.heartbeat', { lease_id: leaseId, seq: i + 1 });
  }
  const health = await (await fetch(`${BASE_HTTP}/api/v1/health`)).json();
  assert.equal(health.tx, true, 'TX must stay active while heartbeats arrive');

  c.sendJson('ptt.release', { lease_id: leaseId }, 'p2');
  await c.waitJson((m) => m.type === 'state.patch' && m.payload.tx === false, 3000, 'clean TX release');
  c.close();
});

await runTest('ptt_watchdog_heartbeat_timeout_and_non_owner_isolation', async () => {
  const owner = new WsClient(BASE_WS);
  const other = new WsClient(BASE_WS);
  await Promise.all([owner.connect(), other.connect()]);
  owner.sendJson('session.hello', { client: 'wd-owner', passkey: PASSKEY }, 'o1');
  other.sendJson('session.hello', { client: 'wd-other', passkey: PASSKEY }, 'o2');
  await owner.waitJson((m) => m.type === 'session.welcome');
  await other.waitJson((m) => m.type === 'session.welcome');

  owner.sendJson('ptt.acquire', { mode: 'tx', ttl_ms: 1000 }, 'pa1');
  const g = await owner.waitJson((m) => m.type === 'ptt.granted');
  const t0 = Date.now();

  // Non-owner cannot acquire, spoof heartbeat, or release owner's lease
  other.sendJson('ptt.acquire', { mode: 'tx', ttl_ms: 1000 }, 'po1');
  const busy = await other.waitJson((m) => m.type === 'error' && m.id === 'po1');
  assert.equal(busy.payload.code, 'PTT_BUSY');

  other.sendJson('ptt.heartbeat', { lease_id: g.payload.lease_id, seq: 99 }, 'po2');
  const badHb = await other.waitJson((m) => m.type === 'error' && m.id === 'po2');
  assert.equal(badHb.payload.code, 'PTT_NOT_OWNER');

  // Stop sending owner heartbeats -> daemon MUST trip watchdog around 1000ms
  const trip = await other.waitJson((m) => m.type === 'ptt.watchdog_trip', 2500, 'heartbeat_timeout trip');
  const elapsed = Date.now() - t0;
  assert.equal(trip.payload.reason, 'heartbeat_timeout');
  assert.ok(elapsed >= 950 && elapsed <= 1800, `unexpected trip elapsed ${elapsed}ms`);

  const health = await (await fetch(`${BASE_HTTP}/api/v1/health`)).json();
  assert.equal(health.tx, false);
  owner.close();
  other.close();
});

await runTest('ptt_watchdog_immediate_drop_on_socket_disconnect', async () => {
  const owner = new WsClient(BASE_WS);
  const observer = new WsClient(BASE_WS);
  await Promise.all([owner.connect(), observer.connect()]);
  owner.sendJson('session.hello', { client: 'wd-crash', passkey: PASSKEY }, 'c1');
  observer.sendJson('session.hello', { client: 'wd-obs', passkey: PASSKEY }, 'c2');
  await owner.waitJson((m) => m.type === 'session.welcome');
  await observer.waitJson((m) => m.type === 'session.welcome');

  owner.sendJson('ptt.acquire', { mode: 'tune', ttl_ms: 5000 }, 'cp1');
  await owner.waitJson((m) => m.type === 'ptt.granted');

  // Abruptly drop owner socket without ptt.release
  const t0 = Date.now();
  owner.close();

  const trip = await observer.waitJson((m) => m.type === 'ptt.watchdog_trip', 1500, 'socket_closed trip');
  const elapsed = Date.now() - t0;
  assert.equal(trip.payload.reason, 'socket_closed');
  assert.ok(elapsed < 500, `socket_closed drop must be immediate, took ${elapsed}ms`);

  const health = await (await fetch(`${BASE_HTTP}/api/v1/health`)).json();
  assert.equal(health.tx, false);
  observer.close();
});

await runTest('legacy_parity_controls_vfo_lock_eq_macros_swr_and_log_crud', async () => {
  const c = new WsClient(BASE_WS);
  await c.connect();
  c.sendJson('session.hello', { client: 'parity-test', passkey: PASSKEY }, 'p0');
  const w = await c.waitJson((m) => m.type === 'session.welcome');
  for (const cap of ['MUTE', 'REC', 'APF', 'TXMON', 'SIDETONE', 'ZEROBEAT', 'DECODE', 'TXEQ', 'RXEQ', 'VFOLK', 'PAD', 'CTCSS_TX', 'CTCSS_RX', 'SNAP', 'ESC']) {
    assert.ok(w.payload.capabilities.controls.includes(cap), `missing capability ${cap}`);
  }
  await c.waitJson((m) => m.type === 'state.snapshot');

  // Round-trip all legacy parity DSP/RF/CW/FTX controls
  c.sendJson('rig.set', {
    rec: true, apf: true, apf_gain_db: 9, apf_width_hz: 80,
    txmon: 40, sidetone: 65, zerobeat: true, cw_decode: true,
    tx_eq: true, rx_eq: true, notch_bw_hz: 150,
    ctcss_tx: '88.5', ctcss_rx: '100.0',
    cw_input: 'IAMBICB', cw_delay_ms: 250, bfo_offset_hz: 120,
    tune_power: 25, tune_duration_s: 8, max_vswr: 2.5,
    ftx_repeat: 5, ftx_queue_max: 10, xota: 'POTA',
  }, 'p1');
  const st = await c.waitJson((m) => m.type === 'state.patch' && m.payload.ctcss_tx === '88.5', 3000, 'parity patch');
  assert.equal(st.payload.rec, true);
  assert.equal(st.payload.apf, true);
  assert.equal(st.payload.apf_gain_db, 9);
  assert.equal(st.payload.apf_width_hz, 80);
  assert.equal(st.payload.txmon, 40);
  assert.equal(st.payload.sidetone, 65);
  assert.equal(st.payload.zerobeat, true);
  assert.equal(st.payload.cw_decode, true);
  assert.equal(st.payload.tx_eq, true);
  assert.equal(st.payload.rx_eq, true);
  assert.equal(st.payload.notch_bw_hz, 150);
  assert.equal(st.payload.ctcss_rx, '100.0');
  assert.equal(st.payload.cw_input, 'IAMBICB');
  assert.equal(st.payload.cw_delay_ms, 250);
  assert.equal(st.payload.bfo_offset_hz, 120);
  assert.equal(st.payload.tune_power, 25);
  assert.equal(st.payload.xota, 'POTA');
  // Turn rec back off so no WAV file lingers
  c.sendJson('rig.set', { rec: false, bfo_offset_hz: 0 }, 'p1b');
  await c.waitJson((m) => m.type === 'state.patch' && m.payload.rec === false);

  // VFO Lock blocks frequency changes until unlocked
  c.sendJson('rig.set', { freq_hz: 14074000, vfo_lock: true }, 'p2');
  await c.waitJson((m) => m.type === 'state.patch' && m.payload.vfo_lock === true);
  c.sendJson('rig.set', { freq_hz: 7074000 }, 'p3');
  await sleep(150);
  c.sendJson('rig.set', { vfo_lock: false }, 'p4');
  const unlk = await c.waitJson((m) => m.type === 'state.patch' && m.payload.vfo_lock === false);
  assert.equal(unlk.payload.freq_hz, 14074000, 'VFO lock must reject freq changes while locked');

  // 5-band TX/RX Parametric EQ round-trip
  c.sendJson('eq.set', { which: 'tx', band: 2, freq: 650, gain: 4, bw: 1.5 }, 'eq1');
  const eqRes = await c.waitJson((m) => m.type === 'eq.state' && m.id === 'eq1');
  assert.equal(eqRes.payload.tx.length, 5);
  assert.equal(eqRes.payload.tx[2].freq, 650);
  assert.equal(eqRes.payload.tx[2].gain, 4);

  // .mc macro list & load
  c.sendJson('macro.list', {}, 'ml1');
  const mlist = await c.waitJson((m) => m.type === 'macro.list' && m.id === 'ml1');
  assert.ok(mlist.payload.files.includes('CW1.mc'), 'CW1.mc should be listed from web/');
  c.sendJson('macro.load', { file: 'CW1.mc' }, 'ml2');
  const mdata = await c.waitJson((m) => m.type === 'macro.data' && m.id === 'ml2');
  assert.equal(mdata.payload.macros.length, 12);
  assert.ok(mdata.payload.macros[0].text.toLowerCase().includes('cq'));

  // CW send + emergency ESC abort
  c.sendJson('cw.send', { text: 'CQ DE N0CALL K' }, 'cw1');
  c.sendJson('tx.abort', {}, 'ab1');
  await sleep(80);

  // SWR sweep
  c.sendJson('swr.sweep', { start_hz: 14000000, stop_hz: 14350000, steps: 11 }, 'swr1');
  const swrRes = await c.waitJson((m) => m.type === 'swr.result' && m.id === 'swr1', 3000, 'swr.result');
  assert.equal(swrRes.payload.points.length, 11);
  assert.ok(swrRes.payload.points[5].vswr >= 1.0 && swrRes.payload.points[5].vswr < 2.0);

  // Manual QSO add + delete
  c.sendJson('log.add', { call: 'K6PARITY', rst_sent: '599', rst_rcvd: '579', grid: 'CM87', comments: 'parity test' }, 'la1');
  const afterAdd = await c.waitJson((m) => m.type === 'log.results' && m.id === 'la1');
  const added = afterAdd.payload.rows.find((r) => r.call === 'K6PARITY');
  assert.ok(added, 'manually added QSO must appear in log.results');
  c.sendJson('log.delete', { id: added.id }, 'ld1');
  const afterDel = await c.waitJson((m) => m.type === 'log.results' && m.id === 'ld1');
  assert.ok(!afterDel.payload.rows.some((r) => r.id === added.id), 'deleted QSO must be removed');

  c.close();
});

await runTest('user_settings_ini_load_and_non_sim_hw_poll_boot', async () => {
  const tmpHome = fs.mkdtempSync(path.join(os.tmpdir(), 'sbitxd-ini-'));
  const dataDir = path.join(tmpHome, 'sbitx', 'data');
  fs.mkdirSync(dataDir, { recursive: true });
  fs.copyFileSync(path.join(ROOT, 'data', 'default_hw_settings.ini'), path.join(dataDir, 'default_hw_settings.ini'));
  fs.writeFileSync(path.join(dataDir, 'user_settings.ini'), [
    'r1:freq=7032000',
    'r1:mode=CW',
    '#mycallsign=W6TEST',
    '#mygrid=CM87',
    '#notch_bandwidth=175',
    '#cwinput=IAMBIC',
    '#cwdelay=220',
    'ctcss_tx=77.0',
  ].join('\n') + '\n');

  const iniPort = 18995;
  const iniRigPort = 14995;
  let iniLogs = '';
  const iniProc = spawn(BIN, [
    '--mock-hw', // NOTE: intentionally NO --sim-rf to exercise hw_poll_thread_fn!
    '--port', String(iniPort),
    '--rigctld-port', String(iniRigPort),
    '--passkey', PASSKEY,
    '--db', path.join(tmpHome, 'ini.db'),
    '--web-root', path.join(ROOT, 'web-ui'),
  ], {
    cwd: ROOT,
    env: { ...process.env, HOME: tmpHome },
    stdio: ['ignore', 'pipe', 'pipe'],
  });
  iniProc.stdout.on('data', (d) => { iniLogs += d.toString(); });
  iniProc.stderr.on('data', (d) => { iniLogs += d.toString(); });

  try {
    // Wait for health endpoint (fresh HOME generates FFTW wisdom files)
    let ready = false;
    for (let i = 0; i < 120; i++) {
      try {
        const r = await fetch(`http://127.0.0.1:${iniPort}/api/v1/health`);
        if (r.ok) { ready = true; break; }
      } catch (_) {}
      await sleep(100);
    }
    assert.ok(ready, `non-sim hw_poll daemon failed to start: ${iniLogs}`);

    const c = new WsClient(`ws://127.0.0.1:${iniPort}/ws/v1`);
    await c.connect();
    c.sendJson('session.hello', { client: 'ini-test', passkey: PASSKEY }, 'i1');
    await c.waitJson((m) => m.type === 'session.welcome');
    const snap = await c.waitJson((m) => m.type === 'state.snapshot');
    assert.equal(snap.payload.freq_hz, 7032000);
    assert.equal(snap.payload.mode, 'CW');
    assert.equal(snap.payload.mycall, 'W6TEST');
    assert.equal(snap.payload.mygrid, 'CM87');
    assert.equal(snap.payload.notch_bw_hz, 175);
    assert.equal(snap.payload.cw_input, 'IAMBIC');
    assert.equal(snap.payload.cw_delay_ms, 220);
    assert.equal(snap.payload.ctcss_tx, '77.0');
    c.close();
  } finally {
    iniProc.kill('SIGTERM');
    await sleep(250);
    fs.rmSync(tmpHome, { recursive: true, force: true });
  }
});

await runTest('mfk_encoder_follows_ui_focus_and_returns_to_af', async () => {
  const c1 = new WsClient(BASE_WS);
  const c2 = new WsClient(BASE_WS);
  await Promise.all([c1.connect(), c2.connect()]);
  c1.sendJson('session.hello', { client: 'mfk-ui', passkey: PASSKEY }, 'm1');
  c2.sendJson('session.hello', { client: 'mfk-obs', passkey: PASSKEY }, 'm2');
  await c1.waitJson((m) => m.type === 'session.welcome');
  await c2.waitJson((m) => m.type === 'session.welcome');
  const snap = await c1.waitJson((m) => m.type === 'state.snapshot');
  await c2.waitJson((m) => m.type === 'state.snapshot');

  assert.equal(snap.payload.mfk_target, 'AF', 'MFK must default to AF');

  // Establish deterministic starting values
  c1.sendJson('rig.set', { af_gain: 50, if_gain: 40, drive: 30, mic_gain: 25, mute: false, rit_on: false, rit_hz: 0 }, 'ms0');
  await c1.waitJson((m) => m.type === 'state.patch' && m.payload.af_gain === 50 && m.payload.if_gain === 40);

  // 1. Default AF behavior: turning ENC1 (+3 ticks) adjusts AF (+6), NOT IF
  c1.sendJson('mfk.step', { ticks: 3 }, 'ms1');
  const pAf = await c1.waitJson((m) => m.type === 'state.patch' && m.payload.af_gain === 56, 3000, 'default AF step');
  assert.equal(pAf.payload.if_gain, 40, 'IF must not change while MFK is on AF');

  // 2. Focus IF (simulating UI FOCUS strip opening for IF): turning ENC1 (+4 ticks) adjusts IF (+8), NOT AF
  c1.sendJson('mfk.focus', { control: 'IF' }, 'mf1');
  await c1.waitJson((m) => m.type === 'state.patch' && m.payload.mfk_target === 'IF', 3000, 'focus IF');
  c1.sendJson('mfk.step', { ticks: 4 }, 'ms2');
  const pIf = await c1.waitJson((m) => m.type === 'state.patch' && m.payload.if_gain === 48, 3000, 'focused IF step');
  assert.equal(pIf.payload.af_gain, 56, 'AF must not change while MFK is focused on IF');

  // 3. Disarm focus (back to AF): turning ENC1 (-2 ticks) returns to AF (-4), NOT IF
  c1.sendJson('mfk.focus', { control: 'AF' }, 'mf2');
  await c1.waitJson((m) => m.type === 'state.patch' && m.payload.mfk_target === 'AF', 3000, 'return to AF');
  c1.sendJson('mfk.step', { ticks: -2 }, 'ms3');
  const pAf2 = await c1.waitJson((m) => m.type === 'state.patch' && m.payload.af_gain === 52, 3000, 'AF restored step');
  assert.equal(pAf2.payload.if_gain, 48, 'IF must stay unchanged after returning to AF');

  // 4. Focus RIT: step enables RIT & shifts Hz; ENC1 button press toggles RIT off
  c1.sendJson('mfk.focus', { control: 'RIT' }, 'mf3');
  await c1.waitJson((m) => m.type === 'state.patch' && m.payload.mfk_target === 'RIT', 3000, 'focus RIT');
  c1.sendJson('mfk.step', { ticks: -5 }, 'ms4');
  const pRit = await c1.waitJson((m) => m.type === 'state.patch' && m.payload.rit_on === true && m.payload.rit_hz === -50, 3000, 'RIT step');
  assert.equal(pRit.payload.rit_hz, -50);
  c1.sendJson('mfk.press', {}, 'mp1');
  await c1.waitJson((m) => m.type === 'state.patch' && m.payload.rit_on === false, 3000, 'RIT press toggle');

  // 5. Focus DRIVE: ENC1 button press snaps MFK back to AF; next press toggles MUTE
  c1.sendJson('mfk.focus', { control: 'DRIVE' }, 'mf4');
  await c1.waitJson((m) => m.type === 'state.patch' && m.payload.mfk_target === 'DRIVE', 3000, 'focus DRIVE');
  c1.sendJson('mfk.press', {}, 'mp2');
  await c1.waitJson((m) => m.type === 'state.patch' && m.payload.mfk_target === 'AF', 3000, 'DRIVE press returns AF');
  c1.sendJson('mfk.press', {}, 'mp3');
  await c1.waitJson((m) => m.type === 'state.patch' && m.payload.mute === true, 3000, 'AF press toggles mute');
  c1.sendJson('mfk.press', {}, 'mp4');
  await c1.waitJson((m) => m.type === 'state.patch' && m.payload.mute === false, 3000, 'AF press unmutes');

  // 6. Owner client disconnect while holding non-AF focus automatically returns MFK to AF
  c1.sendJson('mfk.focus', { control: 'MIC' }, 'mf5');
  await c2.waitJson((m) => m.type === 'state.patch' && m.payload.mfk_target === 'MIC', 3000, 'c2 sees MIC focus');
  c1.close();
  await c2.waitJson((m) => m.type === 'state.patch' && m.payload.mfk_target === 'AF', 3000, 'disconnect resets MFK to AF');
  c2.close();
});

console.log(`Integration suite: ${passed}/${passed + failed} passed`);
process.exit(failed === 0 ? 0 : 1);
