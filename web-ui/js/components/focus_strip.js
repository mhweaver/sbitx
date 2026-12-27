/* Contextual FOCUS Adjuster Strip component (Touch-First Full-Width Slider).
 * - Wide touch-friendly slider track with beveled 24px thumb handle & bipolar center-fill (e.g. RIT)
 * - Compact -/+ fine nudge buttons with press-and-hold auto-repeat
 * - Full keyboard (Arrows, Shift+Arrow / PgUp / PgDn, Home / End, Space toggle, Esc close) & mouse wheel
 */

export class FocusStripComponent {
  constructor({ client, getState, onDisarm }) {
    this.client = client;
    this.getState = getState;
    this.onDisarm = onDisarm || (() => {});
    this.armedTile = null;
    this._bind();
  }

  armOrToggle(tile) {
    if (this.armedTile && this.armedTile.id === tile.id) {
      this._disarm();
      return;
    }
    this.armedTile = tile;
    this.client.send('mfk.focus', { control: tile.id });
    this.render(this.getState());
  }

  getArmedId() {
    return this.armedTile ? this.armedTile.id : null;
  }

  disarm() {
    this._disarm();
  }

  _step(delta) {
    if (!this.armedTile) return;
    const s = this.getState();
    const t = this.armedTile;
    const cur = Number(t.get(s)) || 0;
    const next = Math.max(t.min, Math.min(t.max, cur + delta));
    t.set(next, this.client, s);
    this.render(s);
  }

  _disarm() {
    const wasArmed = Boolean(this.armedTile);
    this.armedTile = null;
    if (wasArmed) {
      this.client.send('mfk.focus', { control: 'AF' });
    }
    this.render(this.getState());
    this.onDisarm();
  }

  _bindRepeater(btn, getDelta) {
    let holdTimer = null;
    let repTimer = null;
    let repeated = false;
    const stop = () => {
      clearTimeout(holdTimer);
      clearInterval(repTimer);
      holdTimer = null;
      repTimer = null;
    };
    btn.addEventListener('pointerdown', (ev) => {
      ev.preventDefault();
      repeated = false;
      this._step(getDelta());
      holdTimer = setTimeout(() => {
        repeated = true;
        repTimer = setInterval(() => this._step(getDelta()), 65);
      }, 360);
    });
    btn.addEventListener('pointerup', stop);
    btn.addEventListener('pointerleave', stop);
    btn.addEventListener('pointercancel', stop);
    btn.addEventListener('click', (ev) => {
      // Support programmatic / keyboard clicks (detail === 0) without double-stepping pointerdown
      if (ev.detail === 0 && !repeated) this._step(getDelta());
    });
  }

  _bind() {
    document.getElementById('focus-toggle').addEventListener('click', () => {
      if (this.armedTile && this.armedTile.toggle) {
        this.armedTile.toggle(this.client, this.getState());
      }
    });

    this._bindRepeater(document.getElementById('focus-dec-fine'), () => -(this.armedTile?.step || 1));
    this._bindRepeater(document.getElementById('focus-inc-fine'), () => (this.armedTile?.step || 1));
    document.getElementById('focus-close').addEventListener('click', () => this._disarm());

    const track = document.getElementById('focus-scrub-track');
    let scrubbing = false;
    const applyPointer = (clientX) => {
      if (!this.armedTile) return;
      const s = this.getState();
      const t = this.armedTile;
      const rect = track.getBoundingClientRect();
      // Inset by half thumb width (12px) so thumb stops flush at track edges
      const pad = 12;
      const usable = Math.max(1, rect.width - pad * 2);
      const frac = Math.max(0, Math.min(1, (clientX - (rect.left + pad)) / usable));
      const raw = t.min + frac * (t.max - t.min);
      const snapped = Math.round(raw / t.step) * t.step;
      const clamped = Math.max(t.min, Math.min(t.max, snapped));
      t.set(clamped, this.client, s);
      this.render(s);
    };

    track.addEventListener('pointerdown', (ev) => {
      scrubbing = true;
      track.focus({ preventScroll: true });
      track.setPointerCapture(ev.pointerId);
      applyPointer(ev.clientX);
    });
    track.addEventListener('pointermove', (ev) => {
      if (scrubbing) applyPointer(ev.clientX);
    });
    const endScrub = () => { scrubbing = false; };
    track.addEventListener('pointerup', endScrub);
    track.addEventListener('pointercancel', endScrub);

    track.addEventListener('wheel', (ev) => {
      if (!this.armedTile) return;
      ev.preventDefault();
      const step = ev.shiftKey ? (this.armedTile.coarse || this.armedTile.step * 5) : this.armedTile.step;
      this._step(ev.deltaY < 0 ? step : -step);
    }, { passive: false });

    track.addEventListener('keydown', (ev) => {
      if (!this.armedTile) return;
      const t = this.armedTile;
      const step = ev.shiftKey ? (t.coarse || t.step * 5) : t.step;
      if (ev.key === 'ArrowRight' || ev.key === 'ArrowUp') { ev.preventDefault(); this._step(step); }
      else if (ev.key === 'ArrowLeft' || ev.key === 'ArrowDown') { ev.preventDefault(); this._step(-step); }
      else if (ev.key === 'PageUp') { ev.preventDefault(); this._step(t.coarse || t.step * 5); }
      else if (ev.key === 'PageDown') { ev.preventDefault(); this._step(-(t.coarse || t.step * 5)); }
      else if (ev.key === 'Home') { ev.preventDefault(); t.set(t.min, this.client, this.getState()); }
      else if (ev.key === 'End') { ev.preventDefault(); t.set(t.max, this.client, this.getState()); }
      else if ((ev.key === ' ' || ev.key === 'Enter') && t.toggle) { ev.preventDefault(); t.toggle(this.client, this.getState()); }
      else if (ev.key === 'Escape') { ev.preventDefault(); this._disarm(); }
    });
  }

  render(state) {
    const strip = document.getElementById('focus-strip');
    if (!this.armedTile) {
      strip.hidden = true;
      return;
    }
    const t = this.armedTile;
    const val = Number(t.get(state)) || 0;
    const span = Math.max(1e-6, t.max - t.min);
    const frac = Math.max(0, Math.min(1, (val - t.min) / span));
    const pct = frac * 100;

    strip.hidden = false;
    document.getElementById('focus-label').textContent = t.label;
    document.getElementById('focus-value').textContent = `${val}${t.unit ? ' ' + t.unit : ''}`;
    const minEl = document.getElementById('focus-min-lbl');
    const maxEl = document.getElementById('focus-max-lbl');
    if (minEl) minEl.textContent = String(t.min);
    if (maxEl) maxEl.textContent = String(t.max);

    const track = document.getElementById('focus-scrub-track');
    track.setAttribute('aria-valuemin', String(t.min));
    track.setAttribute('aria-valuemax', String(t.max));
    track.setAttribute('aria-valuenow', String(val));

    // Bipolar fill (e.g., RIT -5000..+5000) grows from 0 center; unipolar grows from left edge
    const fill = document.getElementById('focus-scrub-fill');
    if (t.min < 0 && t.max > 0) {
      const zeroPct = (-t.min / span) * 100;
      fill.style.left = `${Math.min(zeroPct, pct)}%`;
      fill.style.width = `${Math.abs(pct - zeroPct)}%`;
    } else {
      fill.style.left = '0%';
      fill.style.width = `${pct}%`;
    }
    // Keep 24px thumb flush inside track boundaries (calc inset)
    const thumb = document.getElementById('focus-scrub-thumb');
    thumb.style.left = `calc(12px + (100% - 24px) * ${frac.toFixed(4)})`;

    const tog = document.getElementById('focus-toggle');
    if (t.toggle) {
      const on = Boolean(t.isActive && t.isActive(state));
      tog.hidden = false;
      tog.textContent = on ? 'ON' : 'OFF';
      tog.classList.toggle('active', on);
    } else {
      tog.hidden = true;
    }
  }
}
