/* Contextual FOCUS Adjuster Strip component.
 * Hidden until a numeric FOCUS tile is armed; supports coarse/fine stepping,
 * direct pointer scrubbing, and optional ON/OFF toggling (for RIT and NOTCH).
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
      this.armedTile = null;
    } else {
      this.armedTile = tile;
    }
    this.render(this.getState());
  }

  getArmedId() {
    return this.armedTile ? this.armedTile.id : null;
  }

  _bind() {
    const stepFocus = (delta) => {
      if (!this.armedTile) return;
      const s = this.getState();
      const t = this.armedTile;
      const cur = Number(t.get(s)) || 0;
      const next = Math.max(t.min, Math.min(t.max, cur + delta));
      t.set(next, this.client, s);
      this.render(s);
    };

    document.getElementById('focus-toggle').addEventListener('click', () => {
      if (this.armedTile && this.armedTile.toggle) {
        this.armedTile.toggle(this.client, this.getState());
      }
    });
    document.getElementById('focus-dec-coarse').addEventListener('click', () => stepFocus(-(this.armedTile?.coarse || 10)));
    document.getElementById('focus-dec-fine').addEventListener('click', () => stepFocus(-(this.armedTile?.step || 1)));
    document.getElementById('focus-inc-fine').addEventListener('click', () => stepFocus(this.armedTile?.step || 1));
    document.getElementById('focus-inc-coarse').addEventListener('click', () => stepFocus(this.armedTile?.coarse || 10));
    document.getElementById('focus-close').addEventListener('click', () => {
      this.armedTile = null;
      this.render(this.getState());
      this.onDisarm();
    });

    const track = document.getElementById('focus-scrub-track');
    let scrubbing = false;
    const applyPointer = (clientX) => {
      if (!this.armedTile) return;
      const s = this.getState();
      const t = this.armedTile;
      const rect = track.getBoundingClientRect();
      const frac = Math.max(0, Math.min(1, (clientX - rect.left) / rect.width));
      const raw = t.min + frac * (t.max - t.min);
      const snapped = Math.round(raw / t.step) * t.step;
      const clamped = Math.max(t.min, Math.min(t.max, snapped));
      t.set(clamped, this.client, s);
      this.render(s);
    };
    track.addEventListener('pointerdown', (ev) => {
      scrubbing = true;
      track.setPointerCapture(ev.pointerId);
      applyPointer(ev.clientX);
    });
    track.addEventListener('pointermove', (ev) => {
      if (scrubbing) applyPointer(ev.clientX);
    });
    const endScrub = () => { scrubbing = false; };
    track.addEventListener('pointerup', endScrub);
    track.addEventListener('pointercancel', endScrub);
  }

  render(state) {
    const strip = document.getElementById('focus-strip');
    if (!this.armedTile) {
      strip.hidden = true;
      return;
    }
    const t = this.armedTile;
    const val = Number(t.get(state)) || 0;
    const pct = Math.max(0, Math.min(100, ((val - t.min) / (t.max - t.min)) * 100));
    strip.hidden = false;
    document.getElementById('focus-label').textContent = t.label;
    document.getElementById('focus-value').textContent = `${val}${t.unit ? ' ' + t.unit : ''}`;
    document.getElementById('focus-scrub-fill').style.width = `${pct}%`;
    document.getElementById('focus-scrub-thumb').style.left = `${pct}%`;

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
