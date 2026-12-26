/**
 * Native Panadapter & Waterfall Renderer (Canvas)
 * - Renders directly from the daemon's native 0x01 panadapter_fft_frame stream
 *   (preserving native first_hz, bin_step_hz, fft_bins, count without fixed resampling).
 * - Smooth touch & mouse gestures:
 *     * Drag horizontally -> smoothly pan viewport (centerHz) with 1:1 tracking
 *     * Quick tap (< 6px drag) -> tune VFO A to tapped frequency
 *     * Double-tap -> re-center viewport on VFO A (centerHz = 0)
 *     * Mouse wheel / two-finger pinch -> smooth continuous zoom (2 kHz .. 48 kHz)
 * - Uses TypedArray.copyWithin for zero-flicker rolling waterfall + EMA spectrum persistence.
 */

function buildPalette(kind) {
  const lut = new Uint8ClampedArray(256 * 4);
  const lerp = (a, b, t) => Math.round(a + (b - a) * t);
  const stops = kind === 'daylight'
    ? [
        [0.00, 255, 255, 255],
        [0.35, 195, 219, 245],
        [0.62,  35,  98, 184],
        [0.82,  95,  32, 148],
        [1.00, 198,  18,  38],
      ]
    : kind === 'night'
    ? [
        [0.00,   4,   0,   0],
        [0.35,  54,   4,   4],
        [0.65, 165,  14,  14],
        [0.85, 235,  72,  16],
        [1.00, 255, 200,  55],
      ]
    : [
        [0.00,   0,   0,   0],
        [0.30,   6,  38, 118],
        [0.58,   0, 188, 224],
        [0.80, 244, 222,  46],
        [1.00, 242,  40,  28],
      ];

  for (let i = 0; i < 256; i++) {
    const t = i / 255;
    let s0 = stops[0], s1 = stops[stops.length - 1];
    for (let k = 0; k < stops.length - 1; k++) {
      if (t >= stops[k][0] && t <= stops[k + 1][0]) {
        s0 = stops[k];
        s1 = stops[k + 1];
        break;
      }
    }
    const f = s1[0] > s0[0] ? (t - s0[0]) / (s1[0] - s0[0]) : 0;
    lut[i * 4 + 0] = lerp(s0[1], s1[1], f);
    lut[i * 4 + 1] = lerp(s0[2], s1[2], f);
    lut[i * 4 + 2] = lerp(s0[3], s1[3], f);
    lut[i * 4 + 3] = 255;
  }
  return lut;
}

const PALETTES = {
  icom: buildPalette('icom'),
  daylight: buildPalette('daylight'),
  night: buildPalette('night'),
};

export class PanadapterView {
  constructor({ specCanvas, rulerCanvas, wfCanvas, onTuneDeltaHz, onViewportChange }) {
    this.specCanvas = specCanvas;
    this.rulerCanvas = rulerCanvas;
    this.wfCanvas = wfCanvas;
    this.specCtx = specCanvas.getContext('2d');
    this.rulerCtx = rulerCanvas.getContext('2d');
    this.wfCtx = wfCanvas.getContext('2d');
    this.onTuneDeltaHz = onTuneDeltaHz;
    this.onViewportChange = onViewportChange;

    this.lastFrame = null;
    this.smoothBins = null;
    this.state = {
      freq_hz: 14074000,
      mode: 'FT8',
      bw_low_hz: 200,
      bw_high_hz: 3000,
      rit_on: false,
      rit_hz: 0,
      notch_on: false,
      notch_hz: 1000,
      tx: false,
      tx_pitch_hz: 1500,
    };
    this.spanHz = 25000;
    this.centerHz = 0;
    this.paletteMode = 'auto';
    this.dbMin = -120;
    this.dbMax = -40;

    // Offscreen rolling waterfall ImageData shifted via copyWithin (zero GPU self-drawImage race)
    this.wfW = 640;
    this.wfH = 200;
    this.wfOff = document.createElement('canvas');
    this.wfOff.width = this.wfW;
    this.wfOff.height = this.wfH;
    this.wfOffCtx = this.wfOff.getContext('2d');
    this.wfImg = this.wfOffCtx.createImageData(this.wfW, this.wfH);
    for (let i = 3; i < this.wfImg.data.length; i += 4) this.wfImg.data[i] = 255;
    this._dims = { sw: 0, sh: 0, rw: 0, rh: 0, ww: 0, wh: 0 };

    // Track the viewport span/center that the offscreen waterfall currently represents
    this._wfSpanHz = this.spanHz;
    this._wfCenterHz = this.centerHz;
    this._lastTapTime = 0;
    this._cfgTimer = null;

    this._bindInteractions(specCanvas);
    this._bindInteractions(wfCanvas);
  }

  _clampViewport(spanHz, centerHz) {
    const s = Math.max(2000, Math.min(48000, Math.round(spanHz / 100) * 100));
    const maxC = Math.max(0, 24000 - s / 2);
    const c = Math.max(-maxC, Math.min(maxC, Math.round(centerHz)));
    return [s, c];
  }

  _emitViewport(immediate = false) {
    if (!this.onViewportChange) return;
    if (immediate) {
      clearTimeout(this._cfgTimer);
      this.onViewportChange(this.spanHz, this.centerHz, true);
      return;
    }
    this.onViewportChange(this.spanHz, this.centerHz, false);
    clearTimeout(this._cfgTimer);
    this._cfgTimer = setTimeout(() => {
      this.onViewportChange(this.spanHz, this.centerHz, true);
    }, 80);
  }

  _bindInteractions(canvas) {
    const pointers = new Map();
    let dragStartX = 0;
    let dragStartCenter = 0;
    let dragged = false;
    let pinchStartDist = 0;
    let pinchStartSpan = this.spanHz;
    let pinchStartCenter = this.centerHz;
    let pinchAnchorHz = 0;

    canvas.addEventListener('pointerdown', (ev) => {
      ev.preventDefault();
      canvas.setPointerCapture(ev.pointerId);
      pointers.set(ev.pointerId, { x: ev.clientX, y: ev.clientY });

      if (pointers.size === 1) {
        dragStartX = ev.clientX;
        dragStartCenter = this.centerHz;
        dragged = false;
      } else if (pointers.size === 2) {
        const [p1, p2] = Array.from(pointers.values());
        pinchStartDist = Math.max(10, Math.hypot(p2.x - p1.x, p2.y - p1.y));
        pinchStartSpan = this.spanHz;
        pinchStartCenter = this.centerHz;
        const rect = canvas.getBoundingClientRect();
        const midFrac = rect.width > 0 ? (((p1.x + p2.x) * 0.5 - rect.left) / rect.width) : 0.5;
        pinchAnchorHz = this.centerHz + (midFrac - 0.5) * this.spanHz;
        dragged = true;
      }
    });

    canvas.addEventListener('pointermove', (ev) => {
      if (!pointers.has(ev.pointerId)) return;
      pointers.set(ev.pointerId, { x: ev.clientX, y: ev.clientY });
      const rect = canvas.getBoundingClientRect();
      if (rect.width <= 0) return;

      if (pointers.size === 2 && pinchStartDist > 0) {
        const [p1, p2] = Array.from(pointers.values());
        const dist = Math.max(10, Math.hypot(p2.x - p1.x, p2.y - p1.y));
        const scale = pinchStartDist / dist;
        const nextSpan = pinchStartSpan * scale;
        const midFrac = ((p1.x + p2.x) * 0.5 - rect.left) / rect.width;
        const nextCenter = pinchAnchorHz - (midFrac - 0.5) * nextSpan;
        const [cs, cc] = this._clampViewport(nextSpan, nextCenter);
        this.spanHz = cs;
        this.centerHz = cc;
        this.renderSpectrumAndRuler();
        this._emitViewport(false);
        return;
      }

      if (pointers.size === 1) {
        const dx = ev.clientX - dragStartX;
        if (Math.abs(dx) > 6) dragged = true;
        if (dragged) {
          // Drag right moves spectrum right -> centerHz decreases
          const deltaHz = -(dx / rect.width) * this.spanHz;
          const [cs, cc] = this._clampViewport(this.spanHz, dragStartCenter + deltaHz);
          this.spanHz = cs;
          this.centerHz = cc;
          this.renderSpectrumAndRuler();
          this._emitViewport(false);
        }
      }
    });

    const endPointer = (ev) => {
      if (!pointers.has(ev.pointerId)) return;
      const wasSingle = pointers.size === 1;
      pointers.delete(ev.pointerId);

      if (wasSingle && !dragged) {
        const now = performance.now();
        if (now - this._lastTapTime < 300) {
          // Double-tap re-centers viewport on VFO A
          this._lastTapTime = 0;
          this.centerHz = 0;
          this.renderSpectrumAndRuler();
          this._emitViewport(true);
        } else {
          this._lastTapTime = now;
          if (this.onTuneDeltaHz) {
            const rect = canvas.getBoundingClientRect();
            if (rect.width > 0) {
              const frac = (ev.clientX - rect.left) / rect.width;
              const offsetHz = this.centerHz + (frac - 0.5) * this.spanHz;
              this.onTuneDeltaHz(Math.round(offsetHz));
            }
          }
        }
      } else if (dragged && pointers.size === 0) {
        this._emitViewport(true);
      }
      if (pointers.size < 2) pinchStartDist = 0;
    };

    canvas.addEventListener('pointerup', endPointer);
    canvas.addEventListener('pointercancel', endPointer);

    // Smooth mouse-wheel zoom anchored under cursor
    canvas.addEventListener('wheel', (ev) => {
      ev.preventDefault();
      const rect = canvas.getBoundingClientRect();
      if (rect.width <= 0) return;
      const frac = (ev.clientX - rect.left) / rect.width;
      const cursorHz = this.centerHz + (frac - 0.5) * this.spanHz;
      const factor = ev.deltaY < 0 ? 0.82 : 1.22;
      const nextSpan = this.spanHz * factor;
      const nextCenter = cursorHz - (frac - 0.5) * nextSpan;
      const [cs, cc] = this._clampViewport(nextSpan, nextCenter);
      this.spanHz = cs;
      this.centerHz = cc;
      this.renderSpectrumAndRuler();
      this._emitViewport(false);
    }, { passive: false });
  }

  setState(st) {
    this.state = { ...this.state, ...st };
    this.renderSpectrumAndRuler();
  }

  setViewport(spanHz, centerHz) {
    const [cs, cc] = this._clampViewport(spanHz, centerHz);
    this.spanHz = cs;
    this.centerHz = cc;
    this.renderSpectrumAndRuler();
  }

  setPalette(paletteMode) {
    this.paletteMode = paletteMode || 'auto';
    this.renderSpectrumAndRuler();
  }

  _activePaletteKey() {
    if (this.paletteMode !== 'auto') return this.paletteMode;
    return document.documentElement.getAttribute('data-style') || 'icom';
  }

  pushFrame(frame) {
    const a = typeof this.smoothAlpha === 'number' ? this.smoothAlpha : 0.38;
    if (!this.smoothBins || this.smoothBins.length !== frame.count || (this.lastFrame && this.lastFrame.vfoHz !== frame.vfoHz)) {
      this.smoothBins = new Float32Array(frame.bins);
    } else {
      for (let i = 0; i < frame.count; i++) {
        this.smoothBins[i] = this.smoothBins[i] * (1 - a) + frame.bins[i] * a;
      }
    }
    if (this.autoScale === false) {
      if (typeof this.manualMinDb === 'number') this.dbMin = this.manualMinDb;
      if (typeof this.manualMaxDb === 'number') this.dbMax = Math.max(this.dbMin + 10, this.manualMaxDb);
    } else {
      this.dbMin = -118;
      this.dbMax = -38;
    }
    this.lastFrame = frame;
    const spd = Math.max(1, Math.min(4, this.wfSpeed || 1));
    for (let s = 0; s < spd; s++) this._appendWaterfallRow(frame);
    this.renderSpectrumAndRuler();
  }

  _binDbAtHz(frame, targetHz) {
    if (!frame || frame.count < 2 || frame.binStepHz === 0) return this.dbMin;
    const fIdx = (targetHz - frame.firstHz) / frame.binStepHz;
    if (fIdx < 0 || fIdx > frame.count - 1) return this.dbMin;
    const i0 = Math.floor(fIdx);
    const i1 = Math.min(frame.count - 1, i0 + 1);
    const frac = fIdx - i0;
    const src = (this.smoothBins && this.smoothBins.length === frame.count) ? this.smoothBins : frame.bins;
    const val = src[i0] + (src[i1] - src[i0]) * frac;
    return val - 92.0;
  }

  _binDbAtScreenX(frame, fracX) {
    return this._binDbAtHz(frame, this.centerHz + (fracX - 0.5) * this.spanHz);
  }

  _syncCanvasSize(canvas, keyW, keyH, fallbackW, fallbackH) {
    const parent = canvas.parentElement;
    const w = Math.floor((parent ? parent.clientWidth : canvas.clientWidth) || fallbackW);
    const h = Math.floor((parent ? parent.clientHeight : canvas.clientHeight) || fallbackH);
    if (w < 10 || h < 10) return [0, 0];
    if (w !== this._dims[keyW] || h !== this._dims[keyH]) {
      this._dims[keyW] = w;
      this._dims[keyH] = h;
      canvas.width = w;
      canvas.height = h;
    }
    return [this._dims[keyW], this._dims[keyH]];
  }

  _appendWaterfallRow(frame) {
    const w = this.wfW;
    const h = this.wfH;
    const lut = PALETTES[this._activePaletteKey()] || PALETTES.icom;

    const rowBytes = w * 4;
    const data = this.wfImg.data;
    const up = this.panDir === 'up';
    let targetOffset = 0;
    if (up) {
      data.copyWithin(0, rowBytes, rowBytes * h);
      targetOffset = rowBytes * (h - 1);
    } else {
      data.copyWithin(rowBytes, 0, rowBytes * (h - 1));
      targetOffset = 0;
    }

    for (let x = 0; x < w; x++) {
      const hz = -24000 + (x / (w - 1)) * 48000;
      const dbm = this._binDbAtHz(frame, hz);
      const norm = Math.max(0, Math.min(1, (dbm - this.dbMin) / (this.dbMax - this.dbMin)));
      const ci = Math.min(255, Math.max(0, Math.round(norm * 255))) * 4;
      data[targetOffset + x * 4 + 0] = lut[ci + 0];
      data[targetOffset + x * 4 + 1] = lut[ci + 1];
      data[targetOffset + x * 4 + 2] = lut[ci + 2];
      data[targetOffset + x * 4 + 3] = 255;
    }
    this.wfOffCtx.putImageData(this.wfImg, 0, 0);
  }

  _blitWaterfall() {
    const [w, h] = this._syncCanvasSize(this.wfCanvas, 'ww', 'wh', 400, 120);
    if (w < 10 || h < 10) return;

    // Crop the visible [centerHz - spanHz/2 .. centerHz + spanHz/2] slice out of the 48 kHz history!
    const leftHz = this.centerHz - this.spanHz / 2;
    const sx = Math.max(0, ((leftHz + 24000) / 48000) * this.wfW);
    const sw = Math.max(2, Math.min(this.wfW - sx, (this.spanHz / 48000) * this.wfW));

    this.wfCtx.fillStyle = '#000000';
    this.wfCtx.fillRect(0, 0, w, h);
    this.wfCtx.drawImage(this.wfOff, sx, 0, sw, this.wfH, 0, 0, w, h);
    this._drawPassbandOverlay(this.wfCtx, w, h, 0.14);
  }

  _hzToX(offsetHz, w) {
    return ((offsetHz - this.centerHz) / this.spanHz + 0.5) * w;
  }

  _drawPassbandOverlay(ctx, w, h, alpha) {
    const style = document.documentElement.getAttribute('data-style') || 'icom';
    const lo = this.state.bw_low_hz || 200;
    const hi = this.state.bw_high_hz || 3000;
    const ritOff = this.state.rit_on ? (this.state.rit_hz || 0) : 0;
    const isLsb = this.state.mode === 'LSB' || this.state.mode === 'CWR';
    const isSym = this.state.mode === 'AM' || this.state.mode === 'FM';
    const pbStart = ritOff + (isSym ? -hi : (isLsb ? -hi : lo));
    const pbEnd = ritOff + (isSym ? hi : (isLsb ? -lo : hi));

    const x0 = this._hzToX(pbStart, w);
    const x1 = this._hzToX(pbEnd, w);
    const xCarrier = this._hzToX(0, w);

    ctx.fillStyle = style === 'night'
      ? `rgba(255, 68, 56, ${alpha})`
      : style === 'daylight'
      ? `rgba(15, 79, 168, ${alpha})`
      : `rgba(56, 182, 255, ${alpha})`;
    ctx.fillRect(Math.min(x0, x1), 0, Math.max(2, Math.abs(x1 - x0)), h);

    ctx.strokeStyle = style === 'night' ? '#ff9f1c' : (style === 'daylight' ? '#d41c1c' : '#ff4d4d');
    ctx.lineWidth = 1;
    ctx.beginPath();
    ctx.moveTo(xCarrier, 0);
    ctx.lineTo(xCarrier, h);
    ctx.stroke();

    if (this.state.notch_on) {
      const notchOff = ritOff + (isLsb ? -(this.state.notch_hz || 1000) : (this.state.notch_hz || 1000));
      const xn = this._hzToX(notchOff, w);
      ctx.save();
      ctx.setLineDash([3, 3]);
      ctx.strokeStyle = style === 'daylight' ? '#c46d00' : '#f0a500';
      ctx.lineWidth = 1.5;
      ctx.beginPath();
      ctx.moveTo(xn, 0);
      ctx.lineTo(xn, h);
      ctx.stroke();
      ctx.restore();
    }
  }

  renderSpectrumAndRuler() {
    const style = document.documentElement.getAttribute('data-style') || 'icom';
    this._renderSpectrum(style);
    this._renderRuler(style);
    this._blitWaterfall();
  }

  _renderSpectrum(style) {
    const ctx = this.specCtx;
    const [w, h] = this._syncCanvasSize(this.specCanvas, 'sw', 'sh', 400, 120);
    if (w < 10 || h < 10) return;

    const bg = style === 'daylight' ? '#ffffff' : (style === 'night' ? '#040000' : '#000000');
    const gridCol = style === 'daylight' ? '#d4dfec' : (style === 'night' ? '#360a0a' : '#182a3d');
    const lblCol = style === 'daylight' ? '#334e68' : (style === 'night' ? '#b83228' : '#6c8aa6');
    const traceCol = style === 'daylight' ? '#0f4fa8' : (style === 'night' ? '#ff4f42' : '#40d0ff');
    const fillCol = style === 'daylight'
      ? 'rgba(15, 79, 168, 0.16)'
      : style === 'night'
      ? 'rgba(210, 28, 28, 0.24)'
      : 'rgba(30, 144, 255, 0.22)';

    ctx.fillStyle = bg;
    ctx.fillRect(0, 0, w, h);

    ctx.font = '10px "Liberation Mono", monospace';
    ctx.textAlign = 'left';
    ctx.textBaseline = 'middle';
    for (let db = -40; db >= -120; db -= 20) {
      const y = ((this.dbMax - db) / (this.dbMax - this.dbMin)) * (h - 14) + 7;
      ctx.strokeStyle = gridCol;
      ctx.lineWidth = 1;
      ctx.beginPath();
      ctx.moveTo(0, Math.round(y) + 0.5);
      ctx.lineTo(w, Math.round(y) + 0.5);
      ctx.stroke();
      ctx.fillStyle = lblCol;
      ctx.fillText(`${db}`, 4, y - 5);
    }

    const stepHz = this.spanHz <= 4000 ? 500 : (this.spanHz <= 10000 ? 1000 : (this.spanHz <= 20000 ? 2000 : 5000));
    const startRf = this.state.freq_hz + this.centerHz - this.spanHz / 2;
    const endRf = startRf + this.spanHz;
    const firstTick = Math.ceil(startRf / stepHz) * stepHz;
    ctx.strokeStyle = gridCol;
    for (let rf = firstTick; rf <= endRf; rf += stepHz) {
      const x = Math.round(((rf - startRf) / this.spanHz) * w) + 0.5;
      ctx.beginPath();
      ctx.moveTo(x, 0);
      ctx.lineTo(x, h);
      ctx.stroke();
    }

    this._drawPassbandOverlay(ctx, w, h, 0.16);

    if (this.lastFrame && this.lastFrame.count > 1) {
      ctx.beginPath();
      for (let x = 0; x < w; x++) {
        const dbm = this._binDbAtScreenX(this.lastFrame, x / (w - 1));
        const clamped = Math.max(this.dbMin, Math.min(this.dbMax, dbm));
        const y = ((this.dbMax - clamped) / (this.dbMax - this.dbMin)) * (h - 14) + 7;
        if (x === 0) ctx.moveTo(x, y);
        else ctx.lineTo(x, y);
      }
      ctx.strokeStyle = traceCol;
      ctx.lineWidth = 1.4;
      ctx.stroke();

      ctx.lineTo(w - 1, h);
      ctx.lineTo(0, h);
      ctx.closePath();
      ctx.fillStyle = fillCol;
      ctx.fill();

      ctx.fillStyle = lblCol;
      ctx.textAlign = 'right';
      ctx.fillText(
        `FFT ${this.lastFrame.fftBins} · ${this.lastFrame.count} bins · ${Math.abs(this.lastFrame.binStepHz).toFixed(1)} Hz/bin`,
        w - 6, 12
      );
    }
  }

  _renderRuler(style) {
    const ctx = this.rulerCtx;
    const [w, h] = this._syncCanvasSize(this.rulerCanvas, 'rw', 'rh', 400, 22);
    if (w < 10 || h < 10) return;

    const bg = style === 'daylight' ? '#dce6f2' : (style === 'night' ? '#1c0404' : '#111c28');
    const txt = style === 'daylight' ? '#0b1b30' : (style === 'night' ? '#ff5447' : '#a8c6e0');
    const tick = style === 'daylight' ? '#637d9c' : (style === 'night' ? '#7a1c1c' : '#3a5675');

    ctx.fillStyle = bg;
    ctx.fillRect(0, 0, w, h);

    const stepHz = this.spanHz <= 4000 ? 500 : (this.spanHz <= 10000 ? 1000 : (this.spanHz <= 20000 ? 2000 : 5000));
    const startRf = this.state.freq_hz + this.centerHz - this.spanHz / 2;
    const endRf = startRf + this.spanHz;
    const firstTick = Math.ceil(startRf / stepHz) * stepHz;

    ctx.font = 'bold 10px "Liberation Mono", monospace';
    ctx.textAlign = 'center';
    ctx.textBaseline = 'middle';

    for (let rf = firstTick; rf <= endRf; rf += stepHz) {
      const x = ((rf - startRf) / this.spanHz) * w;
      ctx.strokeStyle = tick;
      ctx.beginPath();
      ctx.moveTo(x, 0);
      ctx.lineTo(x, 5);
      ctx.moveTo(x, h - 5);
      ctx.lineTo(x, h);
      ctx.stroke();

      ctx.fillStyle = txt;
      ctx.fillText((rf / 1000).toFixed(stepHz < 2000 ? 1 : 0), x, h / 2);
    }
  }
}
