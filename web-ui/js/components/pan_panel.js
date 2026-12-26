/* PAN panel component: panadapter toolbar, smooth span/zoom slider + buttons,
 * SPOTS bar, RX AUD toggle, draggable divider, and PanadapterView wrapper.
 */

import { PanadapterView } from '../panadapter.js';
import { BAND_SPOTS } from '../state.js';

const PAN_SPANS = [3000, 5000, 10000, 15000, 25000, 36000, 48000];

export class PanPanelComponent {
  constructor({ root, client, getState }) {
    this.root = root;
    this.client = client;
    this.getState = getState;
    this.spanHz = 25000;
    this.centerHz = 0;
    this.spotsOpen = false;
    this.specRatio = 0.48;
    this.view = null;
    this._build();
  }

  _build() {
    this.root.innerHTML = `
      <div class="pan-wrap">
        <div class="pan-toolbar">
          <div class="pan-tb-group">
            <span id="pan-mode-bw" class="hw-flag on">FT8 · 2.8k</span>
            <span id="pan-nr-flag" class="hw-flag">NR</span>
            <span id="pan-tx-flag" class="hw-flag">RX</span>
          </div>
          <div class="pan-tb-group">
            <button id="pan-left" class="mini-btn" type="button" title="Pan left">&lt;</button>
            <button id="pan-ctr" class="mini-btn" type="button" title="Center on VFO A (or double-tap)">CTR</button>
            <button id="pan-right" class="mini-btn" type="button" title="Pan right">&gt;</button>
            <button id="pan-zoom-out" class="mini-btn" type="button" title="Zoom out (wider span)">-</button>
            <input id="pan-zoom-slider" class="pan-zoom-slider" type="range" min="2" max="48" step="1" value="25" title="Span zoom (kHz)" aria-label="Panadapter Span kHz" />
            <span id="pan-span-lbl">25k</span>
            <button id="pan-zoom-in" class="mini-btn" type="button" title="Zoom in (narrower span)">+</button>
            <button id="pan-spots-btn" class="mini-btn" type="button">SPOTS</button>
            <button id="pan-audio-btn" class="mini-btn" type="button">RX AUD</button>
          </div>
        </div>
        <div id="pan-spots-bar" class="pan-spots-bar" hidden></div>
        <div id="pan-stage" class="pan-stage">
          <div id="pan-spec-pane" class="pan-spec-pane" style="height:calc((100% - var(--pan-ruler-h, 26px)) * 0.48);">
            <canvas id="pan-spec-canvas" class="pan-canvas"></canvas>
          </div>
          <div id="pan-ruler-divider" class="pan-ruler-divider" title="Drag vertically to resize spectrum/waterfall">
            <canvas id="pan-ruler-canvas" class="pan-canvas"></canvas>
          </div>
          <div id="pan-wf-pane" class="pan-wf-pane">
            <canvas id="pan-wf-canvas" class="pan-canvas"></canvas>
          </div>
        </div>
      </div>
    `;

    const spotsBar = this.root.querySelector('#pan-spots-bar');
    for (const sp of BAND_SPOTS) {
      const b = document.createElement('button');
      b.type = 'button';
      b.className = 'spot-chip';
      b.textContent = `${sp.label} ${(sp.freq / 1000).toFixed(0)}`;
      b.addEventListener('click', () => {
        this.client.send('rig.set', { freq_hz: sp.freq, mode: sp.mode });
      });
      spotsBar.appendChild(b);
    }

    const slider = this.root.querySelector('#pan-zoom-slider');
    slider.addEventListener('input', () => {
      this.spanHz = Number(slider.value) * 1000;
      this.configureStream();
    });

    this.root.querySelector('#pan-zoom-in').addEventListener('click', () => {
      const idx = PAN_SPANS.findIndex((s) => s >= this.spanHz);
      this.spanHz = PAN_SPANS[Math.max(0, (idx < 0 ? PAN_SPANS.length - 1 : idx) - 1)];
      this.configureStream();
    });
    this.root.querySelector('#pan-zoom-out').addEventListener('click', () => {
      const idx = PAN_SPANS.findIndex((s) => s >= this.spanHz);
      this.spanHz = PAN_SPANS[Math.min(PAN_SPANS.length - 1, (idx < 0 ? PAN_SPANS.length - 1 : idx) + 1)];
      this.configureStream();
    });
    this.root.querySelector('#pan-left').addEventListener('click', () => {
      this.centerHz = Math.max(-22000, this.centerHz - Math.round(this.spanHz / 4));
      this.configureStream();
    });
    this.root.querySelector('#pan-right').addEventListener('click', () => {
      this.centerHz = Math.min(22000, this.centerHz + Math.round(this.spanHz / 4));
      this.configureStream();
    });
    this.root.querySelector('#pan-ctr').addEventListener('click', () => {
      this.centerHz = 0;
      this.configureStream();
    });
    this.root.querySelector('#pan-spots-btn').addEventListener('click', (ev) => {
      this.spotsOpen = !this.spotsOpen;
      spotsBar.hidden = !this.spotsOpen;
      ev.currentTarget.classList.toggle('on', this.spotsOpen);
    });
    this.root.querySelector('#pan-audio-btn').addEventListener('click', (ev) => {
      const next = !this.client.audioEnabled;
      this.client.setAudioRxEnabled(next);
      ev.currentTarget.classList.toggle('on', next);
    });

    const stage = this.root.querySelector('#pan-stage');
    const specPane = this.root.querySelector('#pan-spec-pane');
    const divider = this.root.querySelector('#pan-ruler-divider');
    const applySplit = (ratio, persist = false) => {
      const r = Math.max(0.10, Math.min(0.90, ratio));
      this.specRatio = r;
      specPane.style.height = `calc((100% - var(--pan-ruler-h, 26px)) * ${r.toFixed(4)})`;
      if (persist) {
        try { localStorage.setItem('sbitx_pan_split', r.toFixed(3)); } catch (_) {}
      }
      if (this.view) this.view.renderSpectrumAndRuler();
    };
    try {
      const saved = parseFloat(localStorage.getItem('sbitx_pan_split'));
      if (Number.isFinite(saved) && saved >= 0.10 && saved <= 0.90) {
        this.specRatio = saved;
      }
    } catch (_) {}
    specPane.style.height = `calc((100% - 26px) * ${this.specRatio.toFixed(4)})`;

    let resizing = false;
    let grabOffset = 0;
    divider.addEventListener('pointerdown', (ev) => {
      ev.preventDefault();
      resizing = true;
      const dRect = divider.getBoundingClientRect();
      grabOffset = ev.clientY - (dRect.top + dRect.height * 0.5);
      divider.classList.add('dragging');
      divider.setPointerCapture(ev.pointerId);
    });
    divider.addEventListener('pointermove', (ev) => {
      if (!resizing) return;
      const rect = stage.getBoundingClientRect();
      const divH = divider.offsetHeight || 26;
      const avail = Math.max(48, rect.height - divH);
      const centerY = ev.clientY - grabOffset - rect.top - divH * 0.5;
      applySplit(centerY / avail, false);
    });
    const endResize = () => {
      if (!resizing) return;
      resizing = false;
      divider.classList.remove('dragging');
      applySplit(this.specRatio, true);
    };
    divider.addEventListener('pointerup', endResize);
    divider.addEventListener('pointercancel', endResize);
    divider.addEventListener('dblclick', () => applySplit(0.48, true));

    this.view = new PanadapterView({
      specCanvas: this.root.querySelector('#pan-spec-canvas'),
      rulerCanvas: this.root.querySelector('#pan-ruler-canvas'),
      wfCanvas: this.root.querySelector('#pan-wf-canvas'),
      onTuneDeltaHz: (deltaHz) => {
        const cur = this.getState().freq_hz;
        const nextF = Math.max(500000, Math.round((cur + deltaHz) / 10) * 10);
        this.client.send('rig.set', { freq_hz: nextF });
      },
      onViewportChange: (spanHz, centerHz, commit) => {
        this.spanHz = spanHz;
        this.centerHz = centerHz;
        this._syncToolbar();
        if (commit) this._sendPanConfigure();
      },
    });
  }

  _syncToolbar() {
    const khz = Math.round(this.spanHz / 1000);
    this.root.querySelector('#pan-span-lbl').textContent = `${khz}k`;
    const slider = this.root.querySelector('#pan-zoom-slider');
    if (slider) slider.value = String(Math.max(2, Math.min(48, khz)));
    const ctr = this.root.querySelector('#pan-ctr');
    if (ctr) ctr.classList.toggle('on', Math.abs(this.centerHz) > 50);
  }

  _sendPanConfigure(defaultWidthPx) {
    const widthPx = defaultWidthPx || Math.min(2048, Math.max(480, this.root.clientWidth || 800));
    this.client.send('pan.configure', {
      enabled: true,
      display_span_hz: this.spanHz,
      center_hz: this.centerHz,
      display_width_px: widthPx,
      max_bins: 0,
      refresh_ms: 50,
    });
  }

  configureStream(defaultWidthPx) {
    if (this.view) this.view.setViewport(this.spanHz, this.centerHz);
    this._syncToolbar();
    this._sendPanConfigure(defaultWidthPx);
  }

  pushFrame(frame) {
    if (this.view) this.view.pushFrame(frame);
  }

  setPalette(palette) {
    if (this.view) this.view.setPalette(palette);
  }

  applyDisplayOpts(opts) {
    if (!this.view || !opts) return;
    if (typeof opts.wfMin === 'number') this.view.manualMinDb = opts.wfMin;
    if (typeof opts.wfMax === 'number') this.view.manualMaxDb = opts.wfMax;
    if (typeof opts.autoScope === 'boolean') this.view.autoScale = opts.autoScope;
    if (typeof opts.scopeAvg === 'number') this.view.smoothAlpha = 1 - Math.min(0.9, Math.max(0.1, opts.scopeAvg));
    if (typeof opts.wfSpeed === 'number') this.view.wfSpeed = Math.max(1, Math.min(4, Math.round(opts.wfSpeed)));
    if (opts.panDir) this.view.panDir = opts.panDir;
    this.view.renderSpectrumAndRuler();
  }

  snapshotPng() {
    const spec = this.root.querySelector('#pan-spec-canvas');
    const ruler = this.root.querySelector('#pan-ruler-canvas');
    const wf = this.root.querySelector('#pan-wf-canvas');
    if (!spec || !ruler || !wf) return;
    const out = document.createElement('canvas');
    out.width = Math.max(spec.width, wf.width, 640);
    out.height = spec.height + ruler.height + wf.height;
    const ctx = out.getContext('2d');
    ctx.fillStyle = '#080e16';
    ctx.fillRect(0, 0, out.width, out.height);
    ctx.drawImage(spec, 0, 0);
    ctx.drawImage(ruler, 0, spec.height);
    ctx.drawImage(wf, 0, spec.height + ruler.height);
    const a = document.createElement('a');
    a.download = `sbitx_pan_${Date.now()}.png`;
    a.href = out.toDataURL('image/png');
    a.click();
  }

  redraw() {
    if (this.view) this.view.renderSpectrumAndRuler();
  }

  render(state) {
    const bwK = (((state.bw_high_hz || 3000) - (state.bw_low_hz || 200)) / 1000).toFixed(1);
    this.root.querySelector('#pan-mode-bw').textContent = `${state.mode} · ${bwK}k`;
    this.root.querySelector('#pan-nr-flag').classList.toggle('on', Boolean(state.nr));
    const txFlag = this.root.querySelector('#pan-tx-flag');
    txFlag.textContent = state.tx ? (state.tune ? 'TUNE' : 'TX') : 'RX';
    txFlag.classList.toggle('on', Boolean(state.tx));
    if (this.view) this.view.setState(state);
  }
}
