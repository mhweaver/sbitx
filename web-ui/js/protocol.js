/**
 * Unified Console Protocol v1 Client (WebSocket JSON + Binary 0x01/0x02/0x03)
 * Zero external dependencies. Supports pluggable transport (window.__SBITX_TRANSPORT__)
 * for self-contained simulated demo builds.
 */

export const BIN_SPECTRUM_FRAME = 0x01;
export const BIN_AUDIO_RX = 0x02;
export const BIN_AUDIO_TX = 0x03;

export class RadioClient extends EventTarget {
  constructor() {
    super();
    this.ws = null;
    this.url = '';
    this.passkey = '123';
    this.connected = false;
    this.reqSeq = 0;
    this.pttLeaseId = null;
    this.pttHeartbeatTimer = null;
    this.pttHeartbeatSeq = 0;
    this.pttTtlMs = 5000;
    this.pttLastHbAt = 0;
    this.audioCtx = null;
    this.audioNextTime = 0;
    this.audioEnabled = false;
    this.reconnectTimer = null;
    this.simTransport = null;
  }

  defaultWsUrl() {
    if (window.location.protocol === 'http:' || window.location.protocol === 'https:') {
      const proto = window.location.protocol === 'https:' ? 'wss:' : 'ws:';
      return `${proto}//${window.location.host}/ws/v1`;
    }
    return 'ws://127.0.0.1:8080/ws/v1';
  }

  connect(url, passkey = '123') {
    this.disconnect();
    this.url = url || this.defaultWsUrl();
    this.passkey = passkey;

    if (typeof window.__SBITX_TRANSPORT__ === 'function') {
      this.simTransport = window.__SBITX_TRANSPORT__(
        (jsonMsg) => this._handleJson(jsonMsg),
        (binBuf) => this._handleBinary(binBuf)
      );
      this.connected = true;
      this.dispatchEvent(new CustomEvent('connection', { detail: { state: 'sim' } }));
      this.send('session.hello', {
        client: 'web-ui',
        client_version: '0.1.0',
        passkey: this.passkey,
        subscriptions: ['state', 'meter', 'console', 'digi', 'spectrum'],
      });
      return;
    }

    this.dispatchEvent(new CustomEvent('connection', { detail: { state: 'connecting' } }));
    try {
      const ws = new WebSocket(this.url);
      ws.binaryType = 'arraybuffer';
      this.ws = ws;

      ws.addEventListener('open', () => {
        this.connected = true;
        this.dispatchEvent(new CustomEvent('connection', { detail: { state: 'connected' } }));
        this.send('session.hello', {
          client: 'web-ui',
          client_version: '0.1.0',
          passkey: this.passkey,
          subscriptions: ['state', 'meter', 'console', 'digi', 'spectrum'],
        });
      });

      ws.addEventListener('message', (ev) => {
        if (typeof ev.data === 'string') {
          try {
            this._handleJson(JSON.parse(ev.data));
          } catch (_) { /* ignore malformed */ }
        } else if (ev.data instanceof ArrayBuffer) {
          this._handleBinary(ev.data);
        }
      });

      ws.addEventListener('close', () => {
        this._stopPttHeartbeat();
        this.connected = false;
        this.dispatchEvent(new CustomEvent('connection', { detail: { state: 'error' } }));
      });

      ws.addEventListener('error', () => {
        this._stopPttHeartbeat();
        this.connected = false;
        this.dispatchEvent(new CustomEvent('connection', { detail: { state: 'error' } }));
      });
    } catch (_) {
      this.dispatchEvent(new CustomEvent('connection', { detail: { state: 'error' } }));
    }
  }

  disconnect() {
    this._stopPttHeartbeat();
    if (this.simTransport) {
      this.simTransport.close();
      this.simTransport = null;
    }
    if (this.ws) {
      try { this.ws.close(); } catch (_) {}
      this.ws = null;
    }
    this.connected = false;
  }

  send(type, payload = {}) {
    const id = String(++this.reqSeq);
    const msg = { v: 1, type, id, ts_ms: Date.now(), payload };
    if (this.simTransport) {
      this.simTransport.sendJson(msg);
      return id;
    }
    if (this.ws && this.ws.readyState === WebSocket.OPEN) {
      this.ws.send(JSON.stringify(msg));
    }
    return id;
  }

  acquirePtt(mode = 'tx', ttlMs = 5000) {
    this.pttTtlMs = ttlMs;
    this.send('ptt.acquire', { mode, ttl_ms: ttlMs });
  }

  releasePtt() {
    const leaseId = this.pttLeaseId;
    this._stopPttHeartbeat();
    this.send('ptt.release', { lease_id: leaseId || '' });
  }

  setAudioRxEnabled(enabled) {
    this.audioEnabled = Boolean(enabled);
    if (this.audioEnabled && !this.audioCtx) {
      const AC = window.AudioContext || window.webkitAudioContext;
      if (AC) {
        this.audioCtx = new AC();
        this.audioNextTime = this.audioCtx.currentTime + 0.05;
      }
    }
    if (this.audioCtx && this.audioEnabled && this.audioCtx.state === 'suspended') {
      this.audioCtx.resume().catch(() => {});
    }
    this.send('audio.configure', { rx_enabled: this.audioEnabled });
  }

  _startPttHeartbeat(leaseId, ttlMs, intervalMs) {
    this._stopPttHeartbeat();
    this.pttLeaseId = leaseId;
    this.pttTtlMs = ttlMs;
    this.pttHeartbeatSeq = 0;
    this.pttLastHbAt = performance.now();
    const period = Math.max(250, Math.min(intervalMs || Math.floor(ttlMs / 3), 2000));
    this.pttHeartbeatTimer = setInterval(() => {
      if (!this.pttLeaseId) return;
      this.pttLastHbAt = performance.now();
      this.send('ptt.heartbeat', { lease_id: this.pttLeaseId, seq: ++this.pttHeartbeatSeq });
    }, period);
  }

  _stopPttHeartbeat() {
    if (this.pttHeartbeatTimer) {
      clearInterval(this.pttHeartbeatTimer);
      this.pttHeartbeatTimer = null;
    }
    this.pttLeaseId = null;
  }

  _handleJson(msg) {
    if (!msg || !msg.type) return;
    if (msg.type === 'ptt.granted') {
      const p = msg.payload || {};
      this._startPttHeartbeat(p.lease_id, p.ttl_ms || 5000, p.heartbeat_interval_ms);
    } else if (msg.type === 'ptt.watchdog_trip') {
      this._stopPttHeartbeat();
    } else if (msg.type === 'state.patch' && msg.payload && msg.payload.tx === false) {
      this._stopPttHeartbeat();
    }
    this.dispatchEvent(new CustomEvent('message', { detail: msg }));
  }

  _handleBinary(buf) {
    const dv = new DataView(buf);
    if (dv.byteLength < 1) return;
    const frameType = dv.getUint8(0);
    if (frameType === BIN_SPECTRUM_FRAME && dv.byteLength >= 48) {
      const flags = dv.getUint8(1);
      const count = dv.getUint16(2, true);
      if (dv.byteLength < 48 + count * 2) return;
      const fftBins = dv.getUint16(4, true);
      const decimation = dv.getUint16(6, true);
      const firstHz = dv.getFloat64(8, true);
      const binStepHz = dv.getFloat64(16, true);
      const vfoHz = Number(dv.getBigUint64(24, true));
      const sampleEnd = Number(dv.getBigUint64(32, true));
      const sampleEndMs = Number(dv.getBigUint64(40, true));
      const bins = new Float32Array(count);
      for (let i = 0; i < count; i++) {
        bins[i] = dv.getInt16(48 + i * 2, true) * 0.1;
      }
      this.dispatchEvent(new CustomEvent('spectrum', {
        detail: { flags, count, fftBins, decimation, firstHz, binStepHz, vfoHz, sampleEnd, sampleEndMs, bins },
      }));
    } else if (frameType === BIN_AUDIO_RX && dv.byteLength >= 16) {
      const sampleRate = dv.getUint16(2, true);
      const frameSamples = dv.getUint16(12, true);
      const payloadBytes = dv.getUint16(14, true);
      if (!this.audioEnabled || !this.audioCtx || dv.byteLength < 16 + payloadBytes) return;
      this._playPcm16(dv, 16, frameSamples, sampleRate);
    }
  }

  _playPcm16(dv, offset, nSamples, sampleRate) {
    if (!this.audioCtx || this.audioCtx.state !== 'running') return;
    const abuf = this.audioCtx.createBuffer(1, nSamples, sampleRate);
    const ch = abuf.getChannelData(0);
    for (let i = 0; i < nSamples; i++) {
      ch[i] = dv.getInt16(offset + i * 2, true) / 32768.0;
    }
    const src = this.audioCtx.createBufferSource();
    src.buffer = abuf;
    src.connect(this.audioCtx.destination);
    const now = this.audioCtx.currentTime;
    if (this.audioNextTime < now || this.audioNextTime > now + 0.25) {
      this.audioNextTime = now + 0.03;
    }
    src.start(this.audioNextTime);
    this.audioNextTime += nSamples / sampleRate;
  }
}
