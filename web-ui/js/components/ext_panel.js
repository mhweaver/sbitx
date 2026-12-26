/* EXT Hardware Utility Bench component:
 * - SWR SWEEP: interactive band VSWR sweep plot (wired to daemon swr.sweep)
 * - DX CLUSTER: DX spots table with one-tap Tune + manual Spot entry
 * - SYS / RIG: active backend, capability mask, VSWR status, and safe two-step Power-Down
 */

import { BAND_EDGES } from '../state.js';

const DEFAULT_SPOTS = [
  { call: 'W1AW',   freq_khz: 14074.0, mode: 'FT8', comment: 'ARRL HQ Connecticut', utc: '1802Z' },
  { call: 'K7POTA', freq_khz: 14042.5, mode: 'CW',  comment: 'POTA US-1234',        utc: '1801Z' },
  { call: 'EA8DX',  freq_khz: 21074.0, mode: 'FT8', comment: 'Canary Islands',      utc: '1758Z' },
  { call: 'JA1XYZ', freq_khz: 7074.0,  mode: 'FT8', comment: 'CQ DX Tokyo',         utc: '1755Z' },
  { call: 'G3ABC',  freq_khz: 14225.0, mode: 'USB', comment: '59+10 London',        utc: '1751Z' },
];

export class ExtPanelComponent {
  constructor({ root, client, getState }) {
    this.root = root;
    this.client = client;
    this.getState = getState || (() => ({ band: '20M', freq_hz: 14074000 }));
    this.activeTab = 'SWR';
    this.rigId = 'sbitx';
    this.capabilities = new Set();
    this.swrPoints = [];
    this.spots = DEFAULT_SPOTS.map((s) => ({ ...s }));
    this.powerConfirm = false;
    this._build();
  }

  setSwrResult(points) {
    this.swrPoints = Array.isArray(points) ? points : [];
    this._drawSwrPlot();
  }

  _build() {
    this.root.innerHTML = `
      <div class="pane-pad ext-pane">
        <div class="digi-subbar">
          <button class="mini-btn on" type="button" data-ext-tab="SWR">SWR SWEEP</button>
          <button class="mini-btn" type="button" data-ext-tab="DX">DX CLUSTER</button>
          <button class="mini-btn" type="button" data-ext-tab="SYS">SYS / RIG</button>
        </div>

        <div class="ext-tab-body" data-ext-view="SWR">
          <div class="digi-controls-row">
            <select id="swr-band-sel" class="mini-select">
              ${Object.keys(BAND_EDGES).map((b) => `<option value="${b}"${b === '20M' ? ' selected' : ''}>${b}</option>`).join('')}
            </select>
            <label style="font-size:10px;color:var(--text-muted);">STEPS
              <input id="swr-steps" type="number" min="7" max="41" step="2" value="21" style="width:46px;margin-left:4px;" />
            </label>
            <button id="swr-run-btn" class="mini-btn on" type="button">RUN SWEEP</button>
            <span id="swr-summary" style="font-family:var(--font-mono);font-size:10px;color:var(--accent);margin-left:auto;">Ready</span>
          </div>
          <div class="swr-canvas-wrap">
            <canvas id="swr-canvas" width="520" height="170"></canvas>
          </div>
        </div>

        <div class="ext-tab-body" data-ext-view="DX" hidden>
          <div class="digi-controls-row">
            <input id="dx-spot-call" type="text" placeholder="DX CALL" maxlength="14" class="log-in-sm" />
            <input id="dx-spot-comm" type="text" placeholder="Spot comment..." maxlength="48" class="log-in-grow" />
            <button id="dx-spot-btn" class="mini-btn on" type="button">SPOT</button>
          </div>
          <div class="log-table-wrap">
            <table class="hw-table">
              <thead><tr><th>UTC</th><th>CALL</th><th>kHz</th><th>MODE</th><th>INFO</th><th></th></tr></thead>
              <tbody id="dx-tbody"></tbody>
            </table>
          </div>
        </div>

        <div class="ext-tab-body" data-ext-view="SYS" hidden>
          <div id="ext-sys-info" class="set-row"></div>
          <div class="digi-controls-row" style="margin-top:8px;">
            <button id="ext-vswr-rst" class="mini-btn" type="button">RESET VSWR TRIP</button>
            <button id="ext-pwrdwn-btn" class="mini-btn danger-btn" type="button">PWR-DWN</button>
          </div>
        </div>
      </div>
    `;

    this.root.querySelectorAll('[data-ext-tab]').forEach((btn) => {
      btn.addEventListener('click', () => {
        this.activeTab = btn.dataset.extTab;
        this.root.querySelectorAll('[data-ext-tab]').forEach((b) => b.classList.toggle('on', b === btn));
        this.root.querySelectorAll('[data-ext-view]').forEach((v) => {
          v.hidden = v.dataset.extView !== this.activeTab;
        });
        if (this.activeTab === 'SWR') this._drawSwrPlot();
        if (this.activeTab === 'DX') this._renderSpots();
      });
    });

    this.root.querySelector('#swr-run-btn').addEventListener('click', () => {
      const band = this.root.querySelector('#swr-band-sel').value || '20M';
      const [start_hz, stop_hz] = BAND_EDGES[band] || [14000000, 14350000];
      const steps = Number(this.root.querySelector('#swr-steps').value) || 21;
      this.root.querySelector('#swr-summary').textContent = `Sweeping ${band}...`;
      this.client.send('swr.sweep', { start_hz, stop_hz, steps });
    });

    this.root.querySelector('#dx-spot-btn').addEventListener('click', () => {
      const call = this.root.querySelector('#dx-spot-call').value.trim().toUpperCase();
      if (!call) return;
      const st = this.getState();
      const now = new Date();
      const utc = `${String(now.getUTCHours()).padStart(2, '0')}${String(now.getUTCMinutes()).padStart(2, '0')}Z`;
      this.spots.unshift({
        call,
        freq_khz: Number((st.freq_hz / 1000).toFixed(1)),
        mode: st.mode || 'USB',
        comment: this.root.querySelector('#dx-spot-comm').value.trim() || 'Spot',
        utc,
      });
      this.root.querySelector('#dx-spot-call').value = '';
      this.root.querySelector('#dx-spot-comm').value = '';
      this._renderSpots();
    });

    this.root.querySelector('#ext-vswr-rst').addEventListener('click', () => {
      this.client.send('rig.set', { vswr_reset: true });
    });

    const pwrBtn = this.root.querySelector('#ext-pwrdwn-btn');
    pwrBtn.addEventListener('click', () => {
      if (!this.powerConfirm) {
        this.powerConfirm = true;
        pwrBtn.textContent = 'CONFIRM SHUTDOWN';
        setTimeout(() => { this.powerConfirm = false; pwrBtn.textContent = 'PWR-DWN'; }, 4000);
      } else {
        this.powerConfirm = false;
        pwrBtn.textContent = 'PWR-DWN';
        this.client.send('tx.abort', {});
        this.client.send('cmd.exec', { command: '\\shutdown' });
      }
    });

    this._renderSpots();
    this._drawSwrPlot();
  }

  _renderSpots() {
    const tbody = this.root.querySelector('#dx-tbody');
    if (!tbody) return;
    tbody.innerHTML = '';
    for (const sp of this.spots) {
      const tr = document.createElement('tr');
      tr.innerHTML = `<td>${sp.utc}</td><td><strong>${sp.call}</strong></td><td>${sp.freq_khz.toFixed(1)}</td><td>${sp.mode}</td><td>${sp.comment}</td><td><button type="button" class="mini-btn">TUNE</button></td>`;
      tr.querySelector('button').addEventListener('click', () => {
        this.client.send('rig.set', { freq_hz: Math.round(sp.freq_khz * 1000), mode: sp.mode });
      });
      tbody.appendChild(tr);
    }
  }

  _drawSwrPlot() {
    const canvas = this.root.querySelector('#swr-canvas');
    if (!canvas) return;
    const ctx = canvas.getContext('2d');
    const w = canvas.width;
    const h = canvas.height;
    ctx.clearRect(0, 0, w, h);
    ctx.fillStyle = '#080e16';
    ctx.fillRect(0, 0, w, h);

    const padL = 36, padR = 12, padT = 14, padB = 22;
    const pw = w - padL - padR;
    const ph = h - padT - padB;

    /* Grid lines SWR 1.0 to 5.0 */
    ctx.font = '10px monospace';
    for (let swr = 1; swr <= 5; swr++) {
      const y = padT + ph - ((swr - 1) / 4) * ph;
      ctx.strokeStyle = swr === 2 ? 'rgba(255,193,7,0.35)' : (swr === 3 ? 'rgba(255,70,70,0.4)' : 'rgba(255,255,255,0.1)');
      ctx.beginPath(); ctx.moveTo(padL, y); ctx.lineTo(w - padR, y); ctx.stroke();
      ctx.fillStyle = '#8fa4bd';
      ctx.fillText(`${swr}.0`, 4, y + 3);
    }

    if (this.swrPoints.length < 2) {
      ctx.fillStyle = '#8fa4bd';
      ctx.fillText('Tap RUN SWEEP to plot antenna VSWR across the selected band', padL + 16, padT + ph / 2);
      return;
    }

    let minPt = this.swrPoints[0];
    ctx.strokeStyle = '#38b6ff';
    ctx.lineWidth = 2;
    ctx.beginPath();
    this.swrPoints.forEach((p, idx) => {
      if (p.vswr < minPt.vswr) minPt = p;
      const x = padL + (idx / (this.swrPoints.length - 1)) * pw;
      const clamped = Math.min(5, Math.max(1, p.vswr));
      const y = padT + ph - ((clamped - 1) / 4) * ph;
      if (idx === 0) ctx.moveTo(x, y); else ctx.lineTo(x, y);
    });
    ctx.stroke();

    const minIdx = this.swrPoints.indexOf(minPt);
    const mx = padL + (minIdx / (this.swrPoints.length - 1)) * pw;
    const my = padT + ph - ((Math.min(5, Math.max(1, minPt.vswr)) - 1) / 4) * ph;
    ctx.fillStyle = '#40d680';
    ctx.beginPath(); ctx.arc(mx, my, 4, 0, Math.PI * 2); ctx.fill();

    const fStart = (this.swrPoints[0].freq_hz / 1e6).toFixed(3);
    const fEnd = (this.swrPoints[this.swrPoints.length - 1].freq_hz / 1e6).toFixed(3);
    ctx.fillStyle = '#8fa4bd';
    ctx.fillText(`${fStart} MHz`, padL, h - 6);
    ctx.fillText(`${fEnd} MHz`, w - padR - 64, h - 6);

    const sum = this.root.querySelector('#swr-summary');
    if (sum) sum.textContent = `Min ${minPt.vswr.toFixed(2)}:1 @ ${(minPt.freq_hz / 1e6).toFixed(3)} MHz`;
  }

  render(rigId, capabilities) {
    this.rigId = rigId || this.rigId;
    if (capabilities) this.capabilities = capabilities;
    const el = this.root.querySelector('#ext-sys-info');
    if (!el) return;
    const st = this.getState();
    const caps = Array.from(this.capabilities).sort().join(' · ');
    el.innerHTML = `
      <label>ACTIVE RIG BACKEND & HARDWARE STATUS</label>
      <div style="font-family:var(--font-mono);font-size:11px;line-height:1.6;">
        <div><strong>RIG:</strong> ${this.rigId.toUpperCase()} · <strong>VSWR PROTECT:</strong> ${st.vswr_on ? `ON (max ${st.max_vswr || 3.0}:1)` : 'OFF'} ${st.vswr_tripped ? '· ⚠ TRIPPED' : ''}</div>
        <div><strong>TELNET CLUSTER:</strong> ${st.telnet_url || '—'} · <strong>UDP:</strong> ${st.udp_enable ? 'ON' : 'OFF'} · <strong>ADIF:</strong> ${st.adif_enable ? 'ON' : 'OFF'}</div>
        <div><strong>CAPABILITIES (${this.capabilities.size}):</strong> ${caps}</div>
      </div>
    `;
  }
}
