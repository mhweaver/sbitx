/* Top Transceiver Cluster component: VFO A/B readout + wheel/drag tuning,
 * status flags, connection badge, pinned L/R dock controls, horizontally
 * scrollable customizable quick-control strip (with in-place state updates),
 * bottom-overlay quick picker, and touch-first top-bar customizer overlay.
 */

import { DEFAULT_TOP_ITEMS, TOP_SPECIAL_ITEMS, TILE_DEFS, formatFreqHz } from '../state.js';

const STORAGE_KEY = 'sbitx_topbar_items';

export class TopBarComponent {
  constructor({
    client,
    getState,
    getCapabilities,
    getArmedId,
    onArmFocus,
    onToggleDashboard,
    isDashboardOpen,
    onAction,
  }) {
    this.client = client;
    this.getState = getState;
    this.getCapabilities = getCapabilities || (() => new Set());
    this.getArmedId = getArmedId || (() => null);
    this.onArmFocus = onArmFocus || (() => {});
    this.onToggleDashboard = onToggleDashboard || (() => {});
    this.isDashboardOpen = isDashboardOpen || (() => false);
    this.onAction = onAction || (() => {});

    this.items = this._loadItems();
    this.editorOpen = false;
    this.openPickerId = null;
    this.keypadOpen = false;
    this.keypadBuf = '';
    this._stripKey = '';
    this._lastState = null;
    this._lastRigId = 'sbitx';

    this._bind();
    this._startWatchdogTick();
  }

  _allValidIds() {
    const ids = new Set(TOP_SPECIAL_ITEMS.map((i) => i.id));
    for (const t of TILE_DEFS) ids.add(t.id);
    return ids;
  }

  _loadItems() {
    const valid = this._allValidIds();
    try {
      const raw = localStorage.getItem(STORAGE_KEY);
      if (raw !== null) {
        const parsed = JSON.parse(raw);
        if (Array.isArray(parsed)) {
          const seen = new Set();
          return parsed.filter((id) => typeof id === 'string' && valid.has(id) && !seen.has(id) && seen.add(id));
        }
      }
    } catch (_) {}
    return [...DEFAULT_TOP_ITEMS];
  }

  _saveItems() {
    try { localStorage.setItem(STORAGE_KEY, JSON.stringify(this.items)); } catch (_) {}
  }

  _getTile(id) {
    return TILE_DEFS.find((t) => t.id === id) || null;
  }

  _getSpecial(id) {
    return TOP_SPECIAL_ITEMS.find((i) => i.id === id) || null;
  }

  _labelFor(id) {
    const sp = this._getSpecial(id);
    if (sp) return sp.label;
    const t = this._getTile(id);
    return t ? t.label : id;
  }

  _isItemSupported(id, caps) {
    if (this._getSpecial(id)) return true;
    const t = this._getTile(id);
    return Boolean(t && caps.has(t.cap));
  }

  _bind() {
    const vfoA = document.getElementById('vfo-a');
    vfoA.addEventListener('wheel', (ev) => {
      ev.preventDefault();
      const s = this.getState();
      if (s.vfo_lock) return;
      const dir = ev.deltaY < 0 ? 1 : -1;
      const step = s.step_hz || 100;
      this.client.send('rig.set', { freq_hz: Math.max(500000, s.freq_hz + dir * step) });
    }, { passive: false });

    let dragStartX = null;
    let dragStartFreq = 0;
    let didDrag = false;
    vfoA.addEventListener('pointerdown', (ev) => {
      dragStartX = ev.clientX;
      dragStartFreq = this.getState().freq_hz;
      didDrag = false;
      vfoA.setPointerCapture(ev.pointerId);
    });
    vfoA.addEventListener('pointermove', (ev) => {
      if (dragStartX === null) return;
      if (Math.abs(ev.clientX - dragStartX) > 6) didDrag = true;
      const s = this.getState();
      if (s.vfo_lock) return;
      const steps = Math.trunc((ev.clientX - dragStartX) / 10);
      if (steps !== 0) {
        const nextF = Math.max(500000, dragStartFreq + steps * (s.step_hz || 100));
        if (nextF !== s.freq_hz) {
          this.client.send('rig.set', { freq_hz: nextF });
        }
      }
    });
    const endDrag = () => {
      if (dragStartX !== null && !didDrag) {
        this.toggleKeypad();
      }
      dragStartX = null;
    };
    vfoA.addEventListener('pointerup', endDrag);
    vfoA.addEventListener('pointercancel', () => { dragStartX = null; });

    document.getElementById('vfo-b-btn').addEventListener('click', () => {
      this.client.send('rig.set', { vfo_swap: true });
    });

    const strip = document.getElementById('top-quick-strip');
    if (strip) {
      strip.addEventListener('wheel', (ev) => {
        if (strip.scrollWidth > strip.clientWidth && Math.abs(ev.deltaY) > Math.abs(ev.deltaX)) {
          ev.preventDefault();
          strip.scrollLeft += ev.deltaY;
        }
      }, { passive: false });
    }

    const editBtn = document.getElementById('btn-top-edit');
    if (editBtn) {
      editBtn.addEventListener('click', () => {
        this.editorOpen = !this.editorOpen;
        if (this.editorOpen) {
          this.openPickerId = null;
          this.keypadOpen = false;
          this._renderKeypad();
        }
        this._renderEditor();
        this._renderPickerOverlay();
        editBtn.classList.toggle('active', this.editorOpen);
      });
    }

    window.addEventListener('keydown', (ev) => {
      if (ev.key === 'Escape') {
        if (this.keypadOpen) {
          this.keypadOpen = false;
          this._renderKeypad();
        } else if (this.editorOpen) {
          this.editorOpen = false;
          this._renderEditor();
          if (editBtn) editBtn.classList.remove('active');
        } else if (this.openPickerId) {
          this.openPickerId = null;
          this._renderPickerOverlay();
          this._syncQuickStripStates();
        }
      }
    });
  }

  toggleKeypad(forceState) {
    const next = typeof forceState === 'boolean' ? forceState : !this.keypadOpen;
    if (next) {
      this.closeOverlays();
      this.keypadOpen = true;
      this.keypadBuf = '';
    } else {
      this.keypadOpen = false;
    }
    this._renderKeypad();
  }

  _renderKeypad() {
    const el = document.getElementById('freq-keypad-overlay');
    if (!el) return;
    if (!this.keypadOpen) {
      el.hidden = true;
      el.innerHTML = '';
      return;
    }
    el.hidden = false;
    const disp = this.keypadBuf || ((this.getState().freq_hz || 14074000) / 1000).toFixed(2);
    el.innerHTML = `
      <div class="topbar-editor-hdr">
        <span>DIRECT FREQUENCY ENTRY (kHz or MHz)</span>
        <div class="topbar-editor-actions">
          <button type="button" class="mini-btn" id="kp-close">✕</button>
        </div>
      </div>
      <div class="kp-display">${disp} <span style="font-size:11px;color:var(--text-muted);">${this.keypadBuf ? '' : 'kHz'}</span></div>
      <div class="kp-grid">
        ${['7','8','9','4','5','6','1','2','3','.','0','⌫'].map((k) => `<button type="button" class="mini-btn kp-key" data-kp="${k}">${k}</button>`).join('')}
      </div>
      <div class="digi-controls-row" style="margin-top:6px;">
        <button type="button" class="mini-btn" id="kp-clr">CLR</button>
        <button type="button" class="mini-btn on" id="kp-khz">SET kHz</button>
        <button type="button" class="mini-btn on" id="kp-mhz">SET MHz</button>
      </div>
    `;
    el.querySelector('#kp-close').addEventListener('click', () => this.toggleKeypad(false));
    el.querySelector('#kp-clr').addEventListener('click', () => { this.keypadBuf = ''; this._renderKeypad(); });
    el.querySelectorAll('[data-kp]').forEach((b) => {
      b.addEventListener('click', () => {
        const k = b.dataset.kp;
        if (k === '⌫') this.keypadBuf = this.keypadBuf.slice(0, -1);
        else if (k === '.' && this.keypadBuf.includes('.')) return;
        else if (this.keypadBuf.length < 10) this.keypadBuf += k;
        this._renderKeypad();
      });
    });
    const commit = (mult) => {
      const val = parseFloat(this.keypadBuf);
      if (Number.isFinite(val) && val > 0) {
        const hz = Math.round(val * mult);
        if (hz >= 500000 && hz <= 32000000) {
          this.client.send('rig.set', { freq_hz: hz });
        }
      }
      this.toggleKeypad(false);
    };
    el.querySelector('#kp-khz').addEventListener('click', () => commit(1000));
    el.querySelector('#kp-mhz').addEventListener('click', () => commit(1000000));
  }

  closeOverlays() {
    let changed = false;
    if (this.keypadOpen) {
      this.keypadOpen = false;
      this._renderKeypad();
      changed = true;
    }
    if (this.editorOpen) {
      this.editorOpen = false;
      this._renderEditor();
      const editBtn = document.getElementById('btn-top-edit');
      if (editBtn) editBtn.classList.remove('active');
      changed = true;
    }
    if (this.openPickerId) {
      this.openPickerId = null;
      this._renderPickerOverlay();
      changed = true;
    }
    if (changed) this._syncQuickStripStates();
  }

  addItem(id) {
    if (!this._allValidIds().has(id) || this.items.includes(id)) return;
    this.items.push(id);
    this._saveItems();
    this._stripKey = '';
    this._renderQuickStrip();
    this._renderEditor();
    const strip = document.getElementById('top-quick-strip');
    if (strip) strip.scrollLeft = strip.scrollWidth;
  }

  removeItem(id) {
    const idx = this.items.indexOf(id);
    if (idx < 0) return;
    this.items.splice(idx, 1);
    if (this.openPickerId === id) {
      this.openPickerId = null;
      this._renderPickerOverlay();
    }
    this._saveItems();
    this._stripKey = '';
    this._renderQuickStrip();
    this._renderEditor();
  }

  moveItem(id, delta) {
    const idx = this.items.indexOf(id);
    const next = idx + delta;
    if (idx < 0 || next < 0 || next >= this.items.length) return;
    const [it] = this.items.splice(idx, 1);
    this.items.splice(next, 0, it);
    this._saveItems();
    this._stripKey = '';
    this._renderQuickStrip();
    this._renderEditor();
  }

  resetItems() {
    this.items = [...DEFAULT_TOP_ITEMS];
    this._saveItems();
    this._stripKey = '';
    this._renderQuickStrip();
    this._renderEditor();
  }

  _onQuickItemClick(id) {
    if (id === 'DASH') {
      this.closeOverlays();
      this.onToggleDashboard();
      this._syncQuickStripStates();
      return;
    }
    if (id === 'TUNE') {
      const s = this.getState();
      if (s.tx) this.client.releasePtt();
      else this.client.acquirePtt('tune', s.watchdog_ms || 5000);
      return;
    }
    if (id === 'TX') {
      const s = this.getState();
      if (s.tx) this.client.releasePtt();
      else this.client.acquirePtt('tx', s.watchdog_ms || 5000);
      return;
    }
    const tile = this._getTile(id);
    if (!tile) return;
    if (tile.kind === 'FOCUS') {
      this.closeOverlays();
      this.onArmFocus(tile);
      this._syncQuickStripStates();
    } else if (tile.kind === 'CYCLE') {
      const s = this.getState();
      const cur = String(tile.get(s));
      const idx = tile.options.indexOf(cur);
      const next = tile.options[(idx + 1) % tile.options.length];
      tile.set(next, this.client, s);
    } else if (tile.kind === 'PICKER') {
      this.editorOpen = false;
      const editBtn = document.getElementById('btn-top-edit');
      if (editBtn) editBtn.classList.remove('active');
      this._renderEditor();
      this.openPickerId = (this.openPickerId === tile.id) ? null : tile.id;
      this._renderPickerOverlay();
      this._syncQuickStripStates();
    } else if (tile.kind === 'ACTION') {
      this.closeOverlays();
      this.onAction(tile.action, tile);
    }
  }

  _renderQuickStrip() {
    const strip = document.getElementById('top-quick-strip');
    if (!strip) return;
    const caps = this.getCapabilities();
    const visible = this.items.filter((id) => this._isItemSupported(id, caps));
    const key = visible.join(',');

    if (key !== this._stripKey) {
      const prevScroll = strip.scrollLeft;
      this._stripKey = key;
      strip.innerHTML = '';

      for (const id of visible) {
        const btn = document.createElement('button');
        btn.type = 'button';
        btn.dataset.topItem = id;

        if (id === 'DASH') {
          btn.id = 'btn-dock-dash';
          btn.className = 'bevel-key mini top-quick-key';
          btn.dataset.dockToggle = 'dash';
          btn.innerHTML = '<span class="key-top">VIEW</span><span class="key-val">DASH</span><span class="key-led"></span>';
        } else if (id === 'TUNE') {
          btn.id = 'btn-tune';
          btn.className = 'bevel-key tx-key tune-key top-quick-key';
          btn.innerHTML = '<span class="key-top">CARRIER</span><span class="key-val">TUNE</span><span class="key-led"></span>';
        } else if (id === 'TX') {
          btn.id = 'btn-tx';
          btn.className = 'bevel-key tx-key ptt-key top-quick-key';
          btn.innerHTML = '<span class="key-top" id="tx-wd-label">PTT · 5.0s</span><span class="key-val">TX</span><span class="key-led"></span>';
        } else {
          const tile = this._getTile(id);
          btn.className = 'bevel-key top-quick-key';
          btn.innerHTML = `<span class="key-top">${tile.label}</span><span class="key-val">--</span><span class="key-led"></span>`;
        }

        btn.addEventListener('click', () => this._onQuickItemClick(id));
        strip.appendChild(btn);
      }
      strip.scrollLeft = prevScroll;
    }

    this._syncQuickStripStates();
  }

  _syncQuickStripStates() {
    const strip = document.getElementById('top-quick-strip');
    if (!strip) return;
    const state = this.getState();
    const armedId = this.getArmedId();
    const inDash = this.isDashboardOpen();

    for (const btn of strip.querySelectorAll('[data-top-item]')) {
      const id = btn.dataset.topItem;
      if (id === 'DASH') {
        btn.classList.toggle('active', inDash);
      } else if (id === 'TUNE') {
        btn.classList.toggle('active', Boolean(state.tx && state.tune));
      } else if (id === 'TX') {
        btn.classList.toggle('active', Boolean(state.tx && !state.tune));
      } else {
        const tile = this._getTile(id);
        if (!tile) continue;
        const rawVal = tile.get(state);
        const disp = tile.fmt ? tile.fmt(rawVal) : `${rawVal}${tile.unit ? tile.unit : ''}`;
        const valEl = btn.querySelector('.key-val');
        if (valEl) valEl.textContent = disp;
        const isActive = (tile.isActive ? tile.isActive(state) : false) || (this.openPickerId === tile.id);
        const isArmed = armedId === tile.id;
        btn.classList.toggle('active', isActive);
        btn.classList.toggle('armed', isArmed);
      }
    }
  }

  _renderPickerOverlay() {
    const el = document.getElementById('top-picker-overlay');
    if (!el) return;
    const tile = this.openPickerId ? this._getTile(this.openPickerId) : null;
    if (!tile || tile.kind !== 'PICKER') {
      el.hidden = true;
      el.innerHTML = '';
      return;
    }
    const state = this.getState();
    const cur = String(tile.get(state));
    el.hidden = false;
    el.innerHTML = `
      <div class="top-picker-hdr">
        <span class="focus-label">SELECT ${tile.label}</span>
        <button type="button" class="mini-btn focus-close-btn" id="top-picker-close" title="Close (Esc)">✕</button>
      </div>
      <div class="top-picker-opts"></div>
    `;
    el.querySelector('#top-picker-close').addEventListener('click', () => {
      this.openPickerId = null;
      this._renderPickerOverlay();
      this._syncQuickStripStates();
    });
    const optsEl = el.querySelector('.top-picker-opts');
    for (const opt of tile.options) {
      const b = document.createElement('button');
      b.type = 'button';
      b.className = `mini-btn${opt === cur ? ' on' : ''}`;
      b.textContent = tile.fmt ? tile.fmt(opt) : opt;
      b.addEventListener('click', () => {
        tile.set(opt, this.client, this.getState());
        this.openPickerId = null;
        this._renderPickerOverlay();
        this._syncQuickStripStates();
      });
      optsEl.appendChild(b);
    }
  }

  _renderEditor() {
    const el = document.getElementById('topbar-editor');
    if (!el) return;
    if (!this.editorOpen) {
      el.hidden = true;
      el.innerHTML = '';
      return;
    }
    const caps = this.getCapabilities();
    const activeIds = this.items.filter((id) => this._isItemSupported(id, caps));
    const availableIds = [
      ...TOP_SPECIAL_ITEMS.map((i) => i.id),
      ...TILE_DEFS.filter((t) => caps.has(t.cap)).map((t) => t.id),
    ].filter((id) => !this.items.includes(id));

    el.hidden = false;
    el.innerHTML = `
      <div class="topbar-editor-hdr">
        <div>
          <span class="focus-label">TOP BAR CONTROLS</span>
          <span class="topbar-editor-sub">L &amp; R stay pinned · scroll strip horizontally when full</span>
        </div>
        <div class="focus-actions">
          <button type="button" class="mini-btn" id="topbar-reset-btn">RESET</button>
          <button type="button" class="mini-btn focus-close-btn" id="topbar-done-btn" title="Done (Esc)">✕</button>
        </div>
      </div>
      <div class="topbar-editor-body">
        <div class="topbar-editor-sec">
          <div class="topbar-sec-title">ON TOP BAR (${activeIds.length})</div>
          <div class="topbar-active-list" id="topbar-active-list"></div>
        </div>
        <div class="topbar-editor-sec">
          <div class="topbar-sec-title">ADD CONTROL</div>
          <div class="topbar-add-grid" id="topbar-add-grid"></div>
        </div>
      </div>
    `;

    el.querySelector('#topbar-reset-btn').addEventListener('click', () => this.resetItems());
    el.querySelector('#topbar-done-btn').addEventListener('click', () => {
      this.editorOpen = false;
      this._renderEditor();
      const editBtn = document.getElementById('btn-top-edit');
      if (editBtn) editBtn.classList.remove('active');
    });

    const activeList = el.querySelector('#topbar-active-list');
    if (activeIds.length === 0) {
      activeList.innerHTML = '<span class="topbar-empty-hint">No quick buttons pinned. Tap any control below to add it.</span>';
    } else {
      activeIds.forEach((id, idx) => {
        const chip = document.createElement('div');
        chip.className = 'topbar-chip';
        chip.dataset.editActive = id;
        chip.innerHTML = `
          <span class="topbar-chip-name">${this._labelFor(id)}</span>
          <button type="button" class="topbar-chip-btn" data-act="left" ${idx === 0 ? 'disabled' : ''} title="Move left">‹</button>
          <button type="button" class="topbar-chip-btn" data-act="right" ${idx === activeIds.length - 1 ? 'disabled' : ''} title="Move right">›</button>
          <button type="button" class="topbar-chip-btn rm" data-act="rm" title="Remove">✕</button>
        `;
        chip.querySelector('[data-act="left"]').addEventListener('click', () => this.moveItem(id, -1));
        chip.querySelector('[data-act="right"]').addEventListener('click', () => this.moveItem(id, 1));
        chip.querySelector('[data-act="rm"]').addEventListener('click', () => this.removeItem(id));
        activeList.appendChild(chip);
      });
    }

    const addGrid = el.querySelector('#topbar-add-grid');
    if (availableIds.length === 0) {
      addGrid.innerHTML = '<span class="topbar-empty-hint">All controls are already on the top bar.</span>';
    } else {
      for (const id of availableIds) {
        const b = document.createElement('button');
        b.type = 'button';
        b.className = 'mini-btn topbar-add-btn';
        b.dataset.editAdd = id;
        b.textContent = `+ ${this._labelFor(id)}`;
        b.addEventListener('click', () => this.addItem(id));
        addGrid.appendChild(b);
      }
    }
  }

  setConnectionState(connState) {
    const badge = document.getElementById('conn-badge');
    if (!badge) return;
    badge.dataset.state = connState;
    badge.textContent = connState === 'connected' ? 'WS LIVE' : (connState === 'sim' ? 'SIM RADIO' : connState.toUpperCase());
  }

  renderMeterText({ tx, voip, payload }) {
    const mr = document.getElementById('meter-readout');
    if (tx) {
      mr.textContent = `TX ${payload.fwd_watts.toFixed(1)}W · SWR ${payload.vswr.toFixed(2)}`;
    } else if (voip) {
      mr.textContent = `VoIP ${payload.voip_dbfs.toFixed(1)} dBFS`;
    } else {
      const sTxt = payload.s_over_db > 0 ? `S9+${payload.s_over_db}` : `S${payload.s_units}`;
      mr.textContent = `${sTxt}  ${payload.s_dbm.toFixed(0)} dBm`;
    }
    document.getElementById('supply-readout').textContent =
      `${payload.volts.toFixed(1)}V ${payload.amps.toFixed(1)}A`;
  }

  render(state, rigId) {
    this._lastState = state;
    if (rigId) this._lastRigId = rigId;
    const isB = state.vfo_active === 'B';
    const primaryF = isB ? state.vfo_b_hz : state.vfo_a_hz;
    const secondaryF = isB ? state.vfo_a_hz : state.vfo_b_hz;
    const secondaryM = isB ? state.vfo_a_mode : state.vfo_b_mode;

    document.getElementById('vfo-a-digits').textContent = formatFreqHz(primaryF);
    document.getElementById('vfo-b-digits').textContent = formatFreqHz(secondaryF);
    document.getElementById('vfo-b-mode').textContent = secondaryM;
    document.getElementById('station-badge').textContent =
      `${state.mycall}${state.pota_ref ? ' · ' + state.pota_ref : ''} · ${this._lastRigId.toUpperCase()}`;

    document.getElementById('flag-band').textContent = state.band;
    document.getElementById('flag-mode').textContent = state.mode;
    const ritFlag = document.getElementById('flag-rit');
    ritFlag.classList.toggle('on', Boolean(state.rit_on));
    ritFlag.textContent = state.rit_on ? `RIT ${state.rit_hz >= 0 ? '+' : ''}${state.rit_hz}` : 'RIT';
    document.getElementById('flag-split').classList.toggle('on', Boolean(state.split));
    const lockFlag = document.getElementById('flag-lock');
    if (lockFlag) lockFlag.classList.toggle('on', Boolean(state.vfo_lock));

    this._renderQuickStrip();
    if (this.openPickerId) this._renderPickerOverlay();
    if (this.editorOpen) this._renderEditor();
  }

  _startWatchdogTick() {
    setInterval(() => {
      const lbl = document.getElementById('tx-wd-label');
      if (!lbl) return;
      const s = this.getState();
      if (s.tx && this.client.pttLeaseId) {
        const remMs = Math.max(0, this.client.pttTtlMs - (performance.now() - this.client.pttLastHbAt));
        lbl.textContent = `WD ${(remMs / 1000).toFixed(1)}s`;
      } else {
        lbl.textContent = `PTT · ${((s.watchdog_ms || 5000) / 1000).toFixed(1)}s`;
      }
    }, 200);
  }
}
