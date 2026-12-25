/* PAN panel component: panadapter toolbar, span/center controls, SPOTS bar,
 * RX AUD toggle, draggable spectrum/waterfall divider, and PanadapterView wrapper.
 */

import { PanadapterView } from '../panadapter.js';
import { BAND_SPOTS } from '../state.js';

const PAN_SPANS = [5000, 10000, 15000, 25000, 36000, 48000];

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
            <button id="pan-left" class="mini-btn" type="button">&lt;</button>
            <button id="pan-ctr" class="mini-btn" type="button">CTR</button>
            <button id="pan-right" class="mini-btn" type="button">&gt;</button>
            <button id="pan-zoom-out" class="mini-btn" type="button">-</button>
            <span id="pan-span-lbl">25k</span>
            <button id="pan-zoom-in" class="mini-btn" type="button">+</button>
            <button id="pan-spots-btn" class="mini-btn" type="button">SPOTS</button>
            <button id="pan-audio-btn" class="mini-btn" type="button">RX AUD</button>
          </div>
        </div>
        <div id="pan-spots-bar" class="pan-spots-bar" hidden></div>
        <div id="pan-stage" class="pan-stage">
          <div id="pan-spec-pane" class="pan-spec-pane" style="height:48%;">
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
      this.centerHz = Math.max(-18000, this.centerHz - Math.round(this.spanHz / 4));
      this.configureStream();
    });
    this.root.querySelector('#pan-right').addEventListener('click', () => {
      this.centerHz = Math.min(18000, this.centerHz + Math.round(this.spanHz / 4));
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
    let resizing = false;
    divider.addEventListener('pointerdown', (ev) => {
      resizing = true;
      divider.setPointerCapture(ev.pointerId);
    });
    divider.addEventListener('pointermove', (ev) => {
      if (!resizing) return;
      const rect = stage.getBoundingClientRect();
      this.specRatio = Math.max(0.22, Math.min(0.76, (ev.clientY - rect.top) / rect.height));
      specPane.style.height = `${(this.specRatio * 100).toFixed(1)}%`;
      if (this.view) this.view.renderSpectrumAndRuler();
    });
    const endResize = () => { resizing = false; };
    divider.addEventListener('pointerup', endResize);
    divider.addEventListener('pointercancel', endResize);

    this.view = new PanadapterView({
      specCanvas: this.root.querySelector('#pan-spec-canvas'),
      rulerCanvas: this.root.querySelector('#pan-ruler-canvas'),
      wfCanvas: this.root.querySelector('#pan-wf-canvas'),
      onTuneDeltaHz: (deltaHz) => {
        const cur = this.getState().freq_hz;
        const nextF = Math.max(500000, Math.round((cur + deltaHz) / 10) * 10);
        this.client.send('rig.set', { freq_hz: nextF });
      },
    });
  }

  configureStream(defaultWidthPx) {
    this.root.querySelector('#pan-span-lbl').textContent = `${Math.round(this.spanHz / 1000)}k`;
    if (this.view) this.view.setViewport(this.spanHz, this.centerHz);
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

  pushFrame(frame) {
    if (this.view) this.view.pushFrame(frame);
  }

  setPalette(palette) {
    if (this.view) this.view.setPalette(palette);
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
