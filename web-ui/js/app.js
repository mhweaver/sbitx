import { RadioClient } from './protocol.js';
import { AnalogMeter } from './meter.js';
import { PanadapterView } from './panadapter.js';

const ALL_MODULES = ['PAN', 'DIGI', 'MAIN', 'DSP/CW', 'ALL', 'LOG', 'CMD', 'SET', 'EXT'];

const BAND_SPOTS = [
  { label: '80M FT8', freq: 3573000, mode: 'FT8' },
  { label: '40M CW',  freq: 7030000, mode: 'CW' },
  { label: '40M FT8', freq: 7074000, mode: 'FT8' },
  { label: '40M SSB', freq: 7185000, mode: 'LSB' },
  { label: '20M CW',  freq: 14025000, mode: 'CW' },
  { label: '20M FT8', freq: 14074000, mode: 'FT8' },
  { label: '20M SSB', freq: 14200000, mode: 'USB' },
  { label: '10M FT8', freq: 28074000, mode: 'FT8' },
];

/* Declarative ui_tile_t softkey definitions modeled on sbitx_gtk.c
 * Types: PICKER (flat inline options), CYCLE (tap to step), FOCUS (arms contextual bottom strip)
 */
const TILE_DEFS = [
  { id: 'BAND',  deck: ['MAIN', 'ALL'], kind: 'PICKER', cap: 'BAND',  label: 'BAND',
    options: ['80M', '60M', '40M', '30M', '20M', '17M', '15M', '12M', '10M'],
    get: (s) => s.band, set: (v, c) => c.send('rig.set', { band: v }) },
  { id: 'MODE',  deck: ['MAIN', 'ALL'], kind: 'PICKER', cap: 'MODE',  label: 'MODE',
    options: ['USB', 'LSB', 'CW', 'CWR', 'FT8', 'FT4', 'AM', 'FM', 'DIGI'],
    get: (s) => s.mode, set: (v, c) => c.send('rig.set', { mode: v }) },
  { id: 'STEP',  deck: ['MAIN', 'ALL'], kind: 'PICKER', cap: 'STEP',  label: 'STEP',
    options: ['10', '100', '500', '1000', '10000'],
    fmt: (v) => (Number(v) >= 1000 ? `${Number(v) / 1000}k` : `${v}Hz`),
    get: (s) => String(s.step_hz), set: (v, c) => c.send('rig.set', { step_hz: Number(v) }) },
  { id: 'BW',    deck: ['MAIN', 'DSP/CW', 'ALL'], kind: 'FOCUS', cap: 'BW', label: 'BW',
    min: 100, max: 5000, step: 50, coarse: 250, unit: 'Hz',
    get: (s) => Math.max(100, (s.bw_high_hz || 3000) - (s.bw_low_hz || 200)),
    set: (v, c, s) => c.send('rig.set', { bw_low_hz: s.bw_low_hz || 200, bw_high_hz: (s.bw_low_hz || 200) + v }) },
  { id: 'AF',    deck: ['MAIN', 'ALL'], kind: 'FOCUS', cap: 'AF', label: 'AF',
    min: 0, max: 100, step: 1, coarse: 10, unit: '%',
    get: (s) => s.af_gain, set: (v, c) => c.send('rig.set', { af_gain: v }) },
  { id: 'IF',    deck: ['MAIN', 'ALL'], kind: 'FOCUS', cap: 'IF', label: 'IF',
    min: 0, max: 100, step: 1, coarse: 10, unit: '%',
    get: (s) => s.if_gain, set: (v, c) => c.send('rig.set', { if_gain: v }) },
  { id: 'AGC',   deck: ['MAIN', 'DSP/CW', 'ALL'], kind: 'CYCLE', cap: 'AGC', label: 'AGC',
    options: ['OFF', 'SLOW', 'MED', 'FAST'],
    get: (s) => s.agc, isActive: (s) => s.agc !== 'OFF',
    set: (v, c) => c.send('rig.set', { agc: v }) },
  { id: 'DRIVE', deck: ['MAIN', 'ALL'], kind: 'FOCUS', cap: 'DRIVE', label: 'DRIVE',
    min: 1, max: 100, step: 1, coarse: 10, unit: '%',
    get: (s) => s.drive, set: (v, c) => c.send('rig.set', { drive: v }) },
  { id: 'MIC',   deck: ['MAIN', 'ALL'], kind: 'FOCUS', cap: 'MIC', label: 'MIC',
    min: 0, max: 100, step: 1, coarse: 10, unit: '%',
    get: (s) => s.mic_gain, set: (v, c) => c.send('rig.set', { mic_gain: v }) },
  { id: 'COMP',  deck: ['MAIN', 'DSP/CW', 'ALL'], kind: 'FOCUS', cap: 'COMP', label: 'COMP',
    min: 0, max: 10, step: 1, coarse: 2, unit: '',
    get: (s) => s.comp, isActive: (s) => s.comp > 0,
    set: (v, c) => c.send('rig.set', { comp: v }) },
  { id: 'RIT',   deck: ['MAIN', 'ALL'], kind: 'FOCUS', cap: 'RIT', label: 'RIT',
    min: -5000, max: 5000, step: 10, coarse: 100, unit: 'Hz',
    get: (s) => s.rit_hz, isActive: (s) => s.rit_on,
    toggle: (c, s) => c.send('rig.set', { rit_on: !s.rit_on, rit_hz: s.rit_hz }),
    set: (v, c) => c.send('rig.set', { rit_on: true, rit_hz: v }) },
  { id: 'SPLIT', deck: ['MAIN', 'ALL'], kind: 'CYCLE', cap: 'SPLIT', label: 'SPLIT',
    options: ['OFF', 'ON'],
    get: (s) => (s.split ? 'ON' : 'OFF'), isActive: (s) => s.split,
    set: (v, c) => c.send('rig.set', { split: v === 'ON' }) },
  { id: 'A/B',   deck: ['MAIN', 'ALL'], kind: 'CYCLE', cap: 'A/B', label: 'VFO A/B',
    options: ['SWAP'],
    get: (s) => `VFO ${s.vfo_active}`,
    set: (_, c) => c.send('rig.set', { vfo_swap: true }) },
  { id: 'NR',    deck: ['DSP/CW', 'ALL'], kind: 'CYCLE', cap: 'NR', label: 'NR',
    options: ['OFF', 'ON'],
    get: (s) => (s.nr ? 'ON' : 'OFF'), isActive: (s) => s.nr,
    set: (v, c) => c.send('rig.set', { nr: v === 'ON' }) },
  { id: 'NB',    deck: ['DSP/CW', 'ALL'], kind: 'CYCLE', cap: 'NB', label: 'NB',
    options: ['OFF', 'ON'],
    get: (s) => (s.nb ? 'ON' : 'OFF'), isActive: (s) => s.nb,
    set: (v, c) => c.send('rig.set', { nb: v === 'ON' }) },
  { id: 'NOTCH', deck: ['DSP/CW', 'ALL'], kind: 'FOCUS', cap: 'NOTCH', label: 'NOTCH',
    min: 200, max: 4000, step: 25, coarse: 200, unit: 'Hz',
    get: (s) => s.notch_hz, isActive: (s) => s.notch_on,
    toggle: (c, s) => c.send('rig.set', { notch_on: !s.notch_on, notch_hz: s.notch_hz }),
    set: (v, c) => c.send('rig.set', { notch_on: true, notch_hz: v }) },
  { id: 'WPM',   deck: ['DSP/CW', 'ALL'], kind: 'FOCUS', cap: 'WPM', label: 'WPM',
    min: 5, max: 50, step: 1, coarse: 5, unit: 'wpm',
    get: (s) => s.wpm, set: (v, c) => c.send('rig.set', { wpm: v }) },
  { id: 'PITCH', deck: ['DSP/CW', 'ALL'], kind: 'FOCUS', cap: 'PITCH', label: 'PITCH',
    min: 300, max: 1200, step: 10, coarse: 50, unit: 'Hz',
    get: (s) => s.pitch_hz, set: (v, c) => c.send('rig.set', { pitch_hz: v }) },
  { id: 'CESSB', deck: ['DSP/CW', 'ALL'], kind: 'CYCLE', cap: 'CESSB', label: 'CESSB',
    options: ['OFF', 'ON'],
    get: (s) => (s.cessb ? 'ON' : 'OFF'), isActive: (s) => s.cessb,
    set: (v, c) => c.send('rig.set', { cessb: v === 'ON' }) },
  { id: 'SQ',    deck: ['DSP/CW', 'ALL'], kind: 'FOCUS', cap: 'SQUELCH', label: 'SQL',
    min: 0, max: 20, step: 1, coarse: 4, unit: '',
    get: (s) => s.squelch, isActive: (s) => s.squelch > 0,
    set: (v, c) => c.send('rig.set', { squelch: v }) },
  /* Capability-masked QMX-specific tiles (automatically shown on QMX backend, hidden on sBitx) */
  { id: 'ATT',   deck: ['MAIN', 'ALL'], kind: 'CYCLE', cap: 'ATT', label: 'ATT',
    options: ['0dB', '-10dB', '-20dB'],
    get: (s) => s.att || '0dB', isActive: (s) => (s.att || '0dB') !== '0dB',
    set: (v, c) => c.send('rig.set', { att: v }) },
  { id: 'QSK',   deck: ['DSP/CW', 'ALL'], kind: 'CYCLE', cap: 'QSK', label: 'QSK',
    options: ['SEMI', 'FULL'],
    get: (s) => s.qsk || 'SEMI', isActive: (s) => s.qsk === 'FULL',
    set: (v, c) => c.send('rig.set', { qsk: v }) },
  { id: 'PWR',   deck: ['MAIN', 'ALL'], kind: 'FOCUS', cap: 'PWR', label: 'PWR',
    min: 1, max: 5, step: 1, coarse: 1, unit: 'W',
    get: (s) => s.pwr_w || 5, set: (v, c) => c.send('rig.set', { pwr_w: v }) },
];

class ConsoleApp {
  constructor() {
    this.client = new RadioClient();
    this.state = {
      vfo_active: 'A',
      vfo_a_hz: 14074000,
      vfo_b_hz: 7074000,
      vfo_a_mode: 'FT8',
      vfo_b_mode: 'FT8',
      freq_hz: 14074000,
      mode: 'FT8',
      band: '20M',
      step_hz: 100,
      bw_low_hz: 200,
      bw_high_hz: 3000,
      af_gain: 60,
      if_gain: 60,
      agc: 'SLOW',
      drive: 40,
      mic_gain: 30,
      comp: 0,
      cessb: false,
      rit_on: false,
      rit_hz: 0,
      split: false,
      nr: false,
      nb: false,
      notch_on: false,
      notch_hz: 1000,
      squelch: 0,
      wpm: 18,
      pitch_hz: 700,
      tx_pitch_hz: 1500,
      rx_pitch_hz: 1500,
      tx: false,
      tx_source: 'none',
      tune: false,
      mycall: 'N0CALL',
      mygrid: 'DN70',
      pota_ref: '',
      watchdog_ms: 5000,
    };
    this.rigId = 'sbitx';
    this.capabilities = new Set([
      'BAND', 'MODE', 'STEP', 'BW', 'AF', 'AGC', 'RIT', 'SPLIT',
      'NR', 'NB', 'NOTCH', 'WPM', 'PITCH', 'A/B',
      'IF', 'DRIVE', 'MIC', 'COMP', 'CESSB', 'SQUELCH', 'TUNE',
    ]);

    this.digi = {
      submode: 'FT8', // 'FT8' | 'SSTV' | 'VOIP'
      auto_mode: 'ANS',
      even_odd: 'EVEN',
      tx_text: '',
      selected: { call: '', grid: '', sent: '', rcvd: '', tone_hz: 1500 },
      queue: [],
      decodes: [],
    };
    this.logRows = [];
    this.cmdLines = ['Unified RF Console ready. Type \\help for commands.'];
    this.watchdogTrips = 0;
    this.watchdogLastReason = 'none';

    // Layout state: Modular IDE Docks + Custom Dashboard
    this.layout = {
      leftOpen: true,
      rightOpen: true,
      leftTabs: ['PAN', 'DIGI', 'LOG', 'CMD'],
      rightTabs: ['MAIN', 'DSP/CW', 'ALL', 'SET', 'EXT'],
      leftActive: 'PAN',
      rightActive: 'MAIN',
      dashCards: new Set(['PAN', 'DIGI', 'MAIN']),
    };

    // UI settings
    this.settings = {
      style: localStorage.getItem('sbitx_style') || 'icom',
      daemonUrl: localStorage.getItem('sbitx_ws_url') || this.client.defaultWsUrl(),
      passkey: localStorage.getItem('sbitx_passkey') || '123',
      wfPalette: 'auto',
      tciEnabled: false,
    };

    this.panSpanHz = 25000;
    this.panCenterHz = 0;
    this.panSpotsOpen = false;
    this.panSpecRatio = 0.48;
    this.panView = null;

    this.armedFocusTile = null;
    this.openPickerTileId = null;

    this.moduleRoots = {};
    this._createModuleRoots();

    this.meter = new AnalogMeter(document.getElementById('smeter-canvas'));
    this.meter.start();

    this.applyStyle(this.settings.style);
    this._bindTopBar();
    this._bindDocks();
    this._bindFocusStrip();
    this._bindProtocol();
    this.renderLayout();
    this.renderTopCluster();

    this.client.connect(this.settings.daemonUrl, this.settings.passkey);
    this._startWatchdogUiTick();
  }

  /* --- Persistent DOM roots for each module so moving tabs preserves Canvas & state --- */
  _createModuleRoots() {
    for (const id of ALL_MODULES) {
      const el = document.createElement('div');
      el.className = 'module-root';
      el.style.display = 'flex';
      el.style.flexDirection = 'column';
      el.style.flex = '1';
      el.style.minHeight = '0';
      el.dataset.module = id;
      this.moduleRoots[id] = el;
    }
    this._buildPanModule(this.moduleRoots['PAN']);
    this._buildDigiModule(this.moduleRoots['DIGI']);
    this._buildDeckModule(this.moduleRoots['MAIN'], 'MAIN');
    this._buildDeckModule(this.moduleRoots['DSP/CW'], 'DSP/CW');
    this._buildDeckModule(this.moduleRoots['ALL'], 'ALL');
    this._buildLogModule(this.moduleRoots['LOG']);
    this._buildCmdModule(this.moduleRoots['CMD']);
    this._buildSetModule(this.moduleRoots['SET']);
    this._buildExtModule(this.moduleRoots['EXT']);
  }

  /* --- Faceplate Style (ONLY configured inside SET) --- */
  applyStyle(styleKey) {
    const valid = ['icom', 'daylight', 'night'].includes(styleKey) ? styleKey : 'icom';
    this.settings.style = valid;
    document.documentElement.setAttribute('data-style', valid);
    try { localStorage.setItem('sbitx_style', valid); } catch (_) {}
    if (this.panView) this.panView.renderSpectrumAndRuler();
    this._syncSetControls();
  }

  /* --- Top Transceiver Cluster bindings --- */
  _bindTopBar() {
    const vfoA = document.getElementById('vfo-a');
    vfoA.addEventListener('wheel', (ev) => {
      ev.preventDefault();
      const dir = ev.deltaY < 0 ? 1 : -1;
      const step = this.state.step_hz || 100;
      this.client.send('rig.set', { freq_hz: Math.max(500000, this.state.freq_hz + dir * step) });
    }, { passive: false });

    let dragStartX = null;
    let dragStartFreq = 0;
    vfoA.addEventListener('pointerdown', (ev) => {
      dragStartX = ev.clientX;
      dragStartFreq = this.state.freq_hz;
      vfoA.setPointerCapture(ev.pointerId);
    });
    vfoA.addEventListener('pointermove', (ev) => {
      if (dragStartX === null) return;
      const dx = ev.clientX - dragStartX;
      const steps = Math.trunc(dx / 10);
      if (steps !== 0) {
        const nextF = Math.max(500000, dragStartFreq + steps * (this.state.step_hz || 100));
        if (nextF !== this.state.freq_hz) {
          this.client.send('rig.set', { freq_hz: nextF });
        }
      }
    });
    const endDrag = () => { dragStartX = null; };
    vfoA.addEventListener('pointerup', endDrag);
    vfoA.addEventListener('pointercancel', endDrag);

    document.getElementById('vfo-b-btn').addEventListener('click', () => {
      this.client.send('rig.set', { vfo_swap: true });
    });

    document.getElementById('btn-tune').addEventListener('click', () => {
      if (this.state.tx) {
        this.client.releasePtt();
      } else {
        this.client.acquirePtt('tune', this.state.watchdog_ms || 5000);
      }
    });

    document.getElementById('btn-tx').addEventListener('click', () => {
      if (this.state.tx) {
        this.client.releasePtt();
      } else {
        this.client.acquirePtt('tx', this.state.watchdog_ms || 5000);
      }
    });
  }

  /* --- Modular IDE Docks + Custom Widget Dashboard --- */
  _bindDocks() {
    document.getElementById('btn-dock-left').addEventListener('click', () => {
      this.layout.leftOpen = !this.layout.leftOpen;
      this.renderLayout();
    });
    document.getElementById('btn-dock-right').addEventListener('click', () => {
      this.layout.rightOpen = !this.layout.rightOpen;
      this.renderLayout();
    });
    document.getElementById('btn-dock-dash').addEventListener('click', () => {
      const inDash = !this.layout.leftOpen && !this.layout.rightOpen;
      if (inDash) {
        this.layout.leftOpen = true;
        this.layout.rightOpen = true;
      } else {
        this.layout.leftOpen = false;
        this.layout.rightOpen = false;
      }
      this.renderLayout();
    });

    document.getElementById('btn-close-left').addEventListener('click', () => {
      this.layout.leftOpen = false;
      this.renderLayout();
    });
    document.getElementById('btn-close-right').addEventListener('click', () => {
      this.layout.rightOpen = false;
      this.renderLayout();
    });

    document.getElementById('btn-move-right').addEventListener('click', () => {
      this._moveActiveTab('left', 'right');
    });
    document.getElementById('btn-move-left').addEventListener('click', () => {
      this._moveActiveTab('right', 'left');
    });

    // Resizable vertical splitter between Left & Right docks
    const splitter = document.getElementById('dock-splitter');
    const ws = document.getElementById('workspace');
    const leftDock = document.getElementById('dock-left');
    const rightDock = document.getElementById('dock-right');
    let dragging = false;
    splitter.addEventListener('pointerdown', (ev) => {
      dragging = true;
      splitter.setPointerCapture(ev.pointerId);
    });
    splitter.addEventListener('pointermove', (ev) => {
      if (!dragging) return;
      const rect = ws.getBoundingClientRect();
      const frac = Math.max(0.25, Math.min(0.75, (ev.clientX - rect.left) / rect.width));
      leftDock.style.flex = `0 0 ${(frac * 100).toFixed(1)}%`;
      rightDock.style.flex = `1 1 ${((1 - frac) * 100).toFixed(1)}%`;
      if (this.panView) this.panView.renderSpectrumAndRuler();
    });
    splitter.addEventListener('pointerup', () => { dragging = false; });
    splitter.addEventListener('pointercancel', () => { dragging = false; });
  }

  _moveActiveTab(fromSide, toSide) {
    const fromTabs = fromSide === 'left' ? this.layout.leftTabs : this.layout.rightTabs;
    const toTabs = toSide === 'left' ? this.layout.leftTabs : this.layout.rightTabs;
    const activeId = fromSide === 'left' ? this.layout.leftActive : this.layout.rightActive;
    if (!activeId || fromTabs.length <= 1) return;

    const idx = fromTabs.indexOf(activeId);
    if (idx >= 0) fromTabs.splice(idx, 1);
    if (!toTabs.includes(activeId)) toTabs.push(activeId);

    if (fromSide === 'left') {
      this.layout.leftActive = fromTabs[0] || '';
      this.layout.rightActive = activeId;
      this.layout.rightOpen = true;
    } else {
      this.layout.rightActive = fromTabs[0] || '';
      this.layout.leftActive = activeId;
      this.layout.leftOpen = true;
    }
    this.renderLayout();
  }

  renderLayout() {
    const leftDock = document.getElementById('dock-left');
    const rightDock = document.getElementById('dock-right');
    const splitter = document.getElementById('dock-splitter');
    const dashView = document.getElementById('dashboard-view');

    const inDash = !this.layout.leftOpen && !this.layout.rightOpen;
    leftDock.hidden = !this.layout.leftOpen;
    rightDock.hidden = !this.layout.rightOpen;
    splitter.hidden = !(this.layout.leftOpen && this.layout.rightOpen);
    dashView.hidden = !inDash;

    document.getElementById('btn-dock-left').classList.toggle('active', this.layout.leftOpen);
    document.getElementById('btn-dock-right').classList.toggle('active', this.layout.rightOpen);
    document.getElementById('btn-dock-dash').classList.toggle('active', inDash);

    // Detach all module roots cleanly before remounting
    for (const id of ALL_MODULES) {
      const root = this.moduleRoots[id];
      if (root.parentNode) root.parentNode.removeChild(root);
    }

    if (inDash) {
      this._renderDashboard();
    } else {
      this._renderDockSide('left', this.layout.leftTabs, this.layout.leftActive);
      this._renderDockSide('right', this.layout.rightTabs, this.layout.rightActive);
    }

    requestAnimationFrame(() => {
      if (this.panView) this.panView.renderSpectrumAndRuler();
    });
  }

  _renderDockSide(side, tabs, activeId) {
    const tabBar = document.getElementById(`tabs-${side}`);
    const body = document.getElementById(`body-${side}`);
    tabBar.innerHTML = '';
    for (const id of tabs) {
      const btn = document.createElement('button');
      btn.type = 'button';
      btn.className = `dock-tab${id === activeId ? ' active' : ''}`;
      btn.role = 'tab';
      btn.dataset.tabModule = id;
      btn.textContent = id;
      btn.addEventListener('click', () => {
        if (side === 'left') this.layout.leftActive = id;
        else this.layout.rightActive = id;
        this.renderLayout();
      });
      tabBar.appendChild(btn);
    }
    body.innerHTML = '';
    if (activeId && this.moduleRoots[activeId]) {
      body.appendChild(this.moduleRoots[activeId]);
    }
  }

  _renderDashboard() {
    const togglesEl = document.getElementById('dash-toggles');
    const gridEl = document.getElementById('dash-grid');
    togglesEl.innerHTML = '';
    gridEl.innerHTML = '';

    for (const id of ALL_MODULES) {
      const on = this.layout.dashCards.has(id);
      const btn = document.createElement('button');
      btn.type = 'button';
      btn.className = `dash-toggle-btn${on ? ' on' : ''}`;
      btn.dataset.dashCard = id;
      btn.textContent = `${on ? '✓ ' : '+ '}${id}`;
      btn.addEventListener('click', () => {
        if (this.layout.dashCards.has(id)) this.layout.dashCards.delete(id);
        else this.layout.dashCards.add(id);
        this.renderLayout();
      });
      togglesEl.appendChild(btn);

      if (on) {
        const card = document.createElement('section');
        card.className = 'dash-card';
        card.dataset.cardModule = id;
        const hdr = document.createElement('div');
        hdr.className = 'dash-card-hdr';
        hdr.innerHTML = `<span>${id}</span>`;
        const closeBtn = document.createElement('button');
        closeBtn.type = 'button';
        closeBtn.className = 'tab-act close';
        closeBtn.textContent = 'X';
        closeBtn.addEventListener('click', () => {
          this.layout.dashCards.delete(id);
          this.renderLayout();
        });
        hdr.appendChild(closeBtn);
        const body = document.createElement('div');
        body.className = 'dash-card-body';
        body.appendChild(this.moduleRoots[id]);
        card.appendChild(hdr);
        card.appendChild(body);
        gridEl.appendChild(card);
      }
    }
  }

  /* --- Contextual FOCUS Adjuster Strip --- */
  _bindFocusStrip() {
    const stepFocus = (delta) => {
      if (!this.armedFocusTile) return;
      const t = this.armedFocusTile;
      const cur = Number(t.get(this.state)) || 0;
      const next = Math.max(t.min, Math.min(t.max, cur + delta));
      t.set(next, this.client, this.state);
      this._renderFocusStrip();
    };
    document.getElementById('focus-toggle').addEventListener('click', () => {
      if (this.armedFocusTile && this.armedFocusTile.toggle) {
        this.armedFocusTile.toggle(this.client, this.state);
      }
    });
    document.getElementById('focus-dec-coarse').addEventListener('click', () => stepFocus(-(this.armedFocusTile?.coarse || 10)));
    document.getElementById('focus-dec-fine').addEventListener('click', () => stepFocus(-(this.armedFocusTile?.step || 1)));
    document.getElementById('focus-inc-fine').addEventListener('click', () => stepFocus(this.armedFocusTile?.step || 1));
    document.getElementById('focus-inc-coarse').addEventListener('click', () => stepFocus(this.armedFocusTile?.coarse || 10));
    document.getElementById('focus-close').addEventListener('click', () => {
      this.armedFocusTile = null;
      this._renderFocusStrip();
      this._renderAllDecks();
    });

    const track = document.getElementById('focus-scrub-track');
    let scrubbing = false;
    const applyPointer = (clientX) => {
      if (!this.armedFocusTile) return;
      const t = this.armedFocusTile;
      const rect = track.getBoundingClientRect();
      const frac = Math.max(0, Math.min(1, (clientX - rect.left) / rect.width));
      const raw = t.min + frac * (t.max - t.min);
      const snapped = Math.round(raw / t.step) * t.step;
      const clamped = Math.max(t.min, Math.min(t.max, snapped));
      t.set(clamped, this.client, this.state);
      this._renderFocusStrip();
    };
    track.addEventListener('pointerdown', (ev) => {
      scrubbing = true;
      track.setPointerCapture(ev.pointerId);
      applyPointer(ev.clientX);
    });
    track.addEventListener('pointermove', (ev) => {
      if (scrubbing) applyPointer(ev.clientX);
    });
    track.addEventListener('pointerup', () => { scrubbing = false; });
    track.addEventListener('pointercancel', () => { scrubbing = false; });
  }

  _armFocus(tile) {
    if (this.armedFocusTile && this.armedFocusTile.id === tile.id) {
      this.armedFocusTile = null;
    } else {
      this.armedFocusTile = tile;
    }
    this._renderFocusStrip();
    this._renderAllDecks();
  }

  _renderFocusStrip() {
    const strip = document.getElementById('focus-strip');
    if (!this.armedFocusTile) {
      strip.hidden = true;
      return;
    }
    const t = this.armedFocusTile;
    const val = Number(t.get(this.state)) || 0;
    const pct = Math.max(0, Math.min(100, ((val - t.min) / (t.max - t.min)) * 100));
    strip.hidden = false;
    document.getElementById('focus-label').textContent = t.label;
    document.getElementById('focus-value').textContent = `${val}${t.unit ? ' ' + t.unit : ''}`;
    document.getElementById('focus-scrub-fill').style.width = `${pct}%`;
    document.getElementById('focus-scrub-thumb').style.left = `${pct}%`;
    const tog = document.getElementById('focus-toggle');
    if (t.toggle) {
      const on = Boolean(t.isActive && t.isActive(this.state));
      tog.hidden = false;
      tog.textContent = on ? 'ON' : 'OFF';
      tog.classList.toggle('active', on);
    } else {
      tog.hidden = true;
    }
  }

  /* --- Module 1: PAN --- */
  _buildPanModule(root) {
    root.innerHTML = `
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

    const spotsBar = root.querySelector('#pan-spots-bar');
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

    const sendPanCfg = () => {
      root.querySelector('#pan-span-lbl').textContent = `${Math.round(this.panSpanHz / 1000)}k`;
      if (this.panView) this.panView.setViewport(this.panSpanHz, this.panCenterHz);
      this.client.send('pan.configure', {
        enabled: true,
        display_span_hz: this.panSpanHz,
        center_hz: this.panCenterHz,
        display_width_px: Math.min(2048, Math.max(480, root.clientWidth || 800)),
        max_bins: 0,
        refresh_ms: 50,
      });
    };

    const spans = [5000, 10000, 15000, 25000, 36000, 48000];
    root.querySelector('#pan-zoom-in').addEventListener('click', () => {
      const idx = spans.findIndex((s) => s >= this.panSpanHz);
      this.panSpanHz = spans[Math.max(0, (idx < 0 ? spans.length - 1 : idx) - 1)];
      sendPanCfg();
    });
    root.querySelector('#pan-zoom-out').addEventListener('click', () => {
      const idx = spans.findIndex((s) => s >= this.panSpanHz);
      this.panSpanHz = spans[Math.min(spans.length - 1, (idx < 0 ? spans.length - 1 : idx) + 1)];
      sendPanCfg();
    });
    root.querySelector('#pan-left').addEventListener('click', () => {
      this.panCenterHz = Math.max(-18000, this.panCenterHz - Math.round(this.panSpanHz / 4));
      sendPanCfg();
    });
    root.querySelector('#pan-right').addEventListener('click', () => {
      this.panCenterHz = Math.min(18000, this.panCenterHz + Math.round(this.panSpanHz / 4));
      sendPanCfg();
    });
    root.querySelector('#pan-ctr').addEventListener('click', () => {
      this.panCenterHz = 0;
      sendPanCfg();
    });
    root.querySelector('#pan-spots-btn').addEventListener('click', (ev) => {
      this.panSpotsOpen = !this.panSpotsOpen;
      spotsBar.hidden = !this.panSpotsOpen;
      ev.currentTarget.classList.toggle('on', this.panSpotsOpen);
    });
    root.querySelector('#pan-audio-btn').addEventListener('click', (ev) => {
      const next = !this.client.audioEnabled;
      this.client.setAudioRxEnabled(next);
      ev.currentTarget.classList.toggle('on', next);
    });

    // Draggable frequency-ruler divider
    const stage = root.querySelector('#pan-stage');
    const specPane = root.querySelector('#pan-spec-pane');
    const divider = root.querySelector('#pan-ruler-divider');
    let resizing = false;
    divider.addEventListener('pointerdown', (ev) => {
      resizing = true;
      divider.setPointerCapture(ev.pointerId);
    });
    divider.addEventListener('pointermove', (ev) => {
      if (!resizing) return;
      const rect = stage.getBoundingClientRect();
      const ratio = Math.max(0.22, Math.min(0.76, (ev.clientY - rect.top) / rect.height));
      this.panSpecRatio = ratio;
      specPane.style.height = `${(ratio * 100).toFixed(1)}%`;
      if (this.panView) this.panView.renderSpectrumAndRuler();
    });
    divider.addEventListener('pointerup', () => { resizing = false; });
    divider.addEventListener('pointercancel', () => { resizing = false; });

    this.panView = new PanadapterView({
      specCanvas: root.querySelector('#pan-spec-canvas'),
      rulerCanvas: root.querySelector('#pan-ruler-canvas'),
      wfCanvas: root.querySelector('#pan-wf-canvas'),
      onTuneDeltaHz: (deltaHz) => {
        const nextF = Math.max(500000, Math.round((this.state.freq_hz + deltaHz) / 10) * 10);
        this.client.send('rig.set', { freq_hz: nextF });
      },
    });
  }

  /* --- Module 2: DIGI (ftx-queue + SSTV + Net VoIP) --- */
  _buildDigiModule(root) {
    root.innerHTML = `
      <div class="digi-wrap">
        <div class="digi-subbar">
          <button class="mini-btn on" type="button" data-digi-sub="FT8">FT8 / FT4</button>
          <button class="mini-btn" type="button" data-digi-sub="SSTV">SSTV</button>
          <button class="mini-btn" type="button" data-digi-sub="VOIP">NET VoIP</button>
          <span style="flex:1"></span>
          <button id="digi-eo-btn" class="mini-btn on" type="button">EVEN</button>
          <button id="digi-auto-btn" class="mini-btn on" type="button">AUTO: ANS</button>
          <button id="digi-log-btn" class="mini-btn" type="button">LOG</button>
        </div>
        <div class="digi-fields-row">
          <div class="digi-field"><label for="digi-call">CALL</label><input id="digi-call" type="text" maxlength="14" /></div>
          <div class="digi-field"><label for="digi-grid">GRID</label><input id="digi-grid" type="text" maxlength="8" /></div>
          <div class="digi-field"><label for="digi-sent">SENT</label><input id="digi-sent" type="text" maxlength="6" /></div>
          <div class="digi-field"><label for="digi-rcvd">RCVD</label><input id="digi-rcvd" type="text" maxlength="6" /></div>
          <div class="digi-field"><label for="digi-tone">TONE</label><input id="digi-tone" type="number" min="200" max="3000" step="10" value="1500" /></div>
        </div>
        <div id="digi-queue-bar" class="digi-queue-bar">QUEUE (0): empty</div>
        <div id="digi-stream" class="digi-stream" aria-label="Digital Decode Stream"></div>
        <div class="digi-controls-row">
          <button class="mini-btn" type="button" data-macro="CQ">CQ</button>
          <button class="mini-btn" type="button" data-macro="CQPOTA">CQ POTA</button>
          <button class="mini-btn" type="button" data-macro="RR73">RR73</button>
          <button class="mini-btn" type="button" data-macro="73">73</button>
          <button class="mini-btn" type="button" data-macro="WIPE">WIPE</button>
          <button id="digi-qclear-btn" class="mini-btn" type="button">CLR Q</button>
        </div>
        <form id="digi-tx-form" class="digi-tx-row">
          <input id="digi-free-text" type="text" placeholder="Free-text TX message (e.g. TNX FER QSO 73)" />
          <button class="mini-btn on" type="submit">SEND TX</button>
        </form>
      </div>
    `;

    root.querySelectorAll('[data-digi-sub]').forEach((btn) => {
      btn.addEventListener('click', () => {
        this.digi.submode = btn.dataset.digiSub;
        root.querySelectorAll('[data-digi-sub]').forEach((b) => b.classList.toggle('on', b === btn));
        this._renderDigi();
      });
    });

    const syncSelected = () => {
      const payload = {
        call: root.querySelector('#digi-call').value.trim().toUpperCase(),
        grid: root.querySelector('#digi-grid').value.trim().toUpperCase(),
        sent: root.querySelector('#digi-sent').value.trim(),
        rcvd: root.querySelector('#digi-rcvd').value.trim(),
        tone_hz: Number(root.querySelector('#digi-tone').value) || 1500,
      };
      this.digi.selected = payload;
      this.client.send('digi.select_update', payload);
    };
    ['#digi-call', '#digi-grid', '#digi-sent', '#digi-rcvd', '#digi-tone'].forEach((sel) => {
      root.querySelector(sel).addEventListener('change', syncSelected);
    });

    root.querySelector('#digi-eo-btn').addEventListener('click', () => {
      this.digi.even_odd = this.digi.even_odd === 'EVEN' ? 'ODD' : 'EVEN';
      this.client.send('digi.select_update', { even_odd: this.digi.even_odd });
      this._renderDigi();
    });

    root.querySelector('#digi-auto-btn').addEventListener('click', () => {
      const modes = ['OFF', 'ANS', 'CQRESP'];
      const next = modes[(modes.indexOf(this.digi.auto_mode) + 1) % modes.length];
      this.digi.auto_mode = next;
      this.client.send('digi.select_update', { auto_mode: next });
      this._renderDigi();
    });

    root.querySelector('#digi-log-btn').addEventListener('click', () => {
      this.client.send('digi.log_qso', {});
      this.client.send('log.query', { limit: 50 });
    });

    root.querySelector('#digi-qclear-btn').addEventListener('click', () => {
      this.client.send('digi.queue_clear', {});
    });

    root.querySelectorAll('[data-macro]').forEach((btn) => {
      btn.addEventListener('click', () => {
        const m = btn.dataset.macro;
        const g4 = (this.state.mygrid || 'DN70').slice(0, 4);
        if (m === 'CQ') {
          this.client.send('digi.request_cq', { text: `CQ ${this.state.mycall} ${g4}` });
        } else if (m === 'CQPOTA') {
          this.client.send('digi.request_cq', { text: `CQ POTA ${this.state.mycall} ${g4}` });
        } else if (m === 'WIPE') {
          this.client.send('digi.end_qso', {});
        } else if (this.digi.selected.call) {
          this.client.send('digi.send_free_text', {
            text: `${this.digi.selected.call} ${this.state.mycall} ${m}`,
            tone_hz: this.digi.selected.tone_hz || 1500,
          });
        }
      });
    });

    root.querySelector('#digi-tx-form').addEventListener('submit', (ev) => {
      ev.preventDefault();
      const inp = root.querySelector('#digi-free-text');
      const txt = inp.value.trim();
      if (!txt) return;
      this.client.send('digi.send_free_text', {
        text: txt,
        tone_hz: Number(root.querySelector('#digi-tone').value) || 1500,
      });
      inp.value = '';
    });
  }

  _renderDigi() {
    const root = this.moduleRoots['DIGI'];
    const setIfIdle = (sel, val) => {
      const el = root.querySelector(sel);
      if (el && document.activeElement !== el) el.value = val ?? '';
    };
    setIfIdle('#digi-call', this.digi.selected.call);
    setIfIdle('#digi-grid', this.digi.selected.grid);
    setIfIdle('#digi-sent', this.digi.selected.sent);
    setIfIdle('#digi-rcvd', this.digi.selected.rcvd);
    setIfIdle('#digi-tone', this.digi.selected.tone_hz || this.state.tx_pitch_hz || 1500);

    root.querySelector('#digi-eo-btn').textContent = this.digi.even_odd;
    root.querySelector('#digi-auto-btn').textContent = `AUTO: ${this.digi.auto_mode}`;

    const qBar = root.querySelector('#digi-queue-bar');
    qBar.innerHTML = '';
    const hdr = document.createElement('span');
    hdr.textContent = `FTX QUEUE (${this.digi.queue.length}):`;
    qBar.appendChild(hdr);
    if (this.digi.queue.length === 0) {
      const empty = document.createElement('span');
      empty.style.color = 'var(--text-muted)';
      empty.textContent = this.digi.tx_text ? `TX: ${this.digi.tx_text}` : 'idle';
      qBar.appendChild(empty);
    } else {
      for (const item of this.digi.queue) {
        const pill = document.createElement('span');
        pill.className = 'queue-pill';
        pill.textContent = `${item.rank + 1}.${item.call}`;
        const rm = document.createElement('button');
        rm.type = 'button';
        rm.textContent = '×';
        rm.title = `Remove ${item.call} from queue`;
        rm.addEventListener('click', () => this.client.send('digi.queue_remove', { rank: item.rank }));
        pill.appendChild(rm);
        qBar.appendChild(pill);
      }
    }

    const stream = root.querySelector('#digi-stream');
    stream.innerHTML = '';
    if (this.digi.submode === 'SSTV') {
      stream.innerHTML = '<div class="decode-row">SSTV RX/TX MONITOR · Martin M1 / Scottie S1 · Sync ready on 14.230 MHz USB</div>';
      return;
    }
    if (this.digi.submode === 'VOIP') {
      stream.innerHTML = '<div class="decode-row">NET VoIP AUDIO BRIDGE · Full-duplex 16 kHz PCM16 · Meter switched to dBFS</div>';
      return;
    }
    for (const dec of this.digi.decodes.slice(-60)) {
      const rowEl = document.createElement('div');
      rowEl.className = 'decode-row';
      rowEl.dataset.decodeRow = String(dec.row);
      rowEl.appendChild(this._renderSemanticSpans(dec.text, dec.spans || []));
      rowEl.addEventListener('click', () => {
        this.client.send('digi.click_row', { row: dec.row });
      });
      stream.appendChild(rowEl);
    }
    stream.scrollTop = stream.scrollHeight;
  }

  _renderSemanticSpans(text, spans) {
    const frag = document.createDocumentFragment();
    const sorted = [...spans].filter((s) => s.len > 0).sort((a, b) => a.col - b.col);
    let cursor = 0;
    for (const sp of sorted) {
      if (sp.col < cursor) continue;
      if (sp.col > cursor) frag.appendChild(document.createTextNode(text.slice(cursor, sp.col)));
      const spanEl = document.createElement('span');
      spanEl.className = `sem-${sp.sem}`;
      spanEl.textContent = text.slice(sp.col, sp.col + sp.len);
      frag.appendChild(spanEl);
      cursor = sp.col + sp.len;
    }
    if (cursor < text.length) frag.appendChild(document.createTextNode(text.slice(cursor)));
    return frag;
  }

  /* --- Modules 3, 4, 5: Declarative Softkey Decks (MAIN, DSP/CW, ALL) --- */
  _buildDeckModule(root, deckName) {
    root.innerHTML = `
      <div class="deck-wrap">
        <div class="flat-picker" hidden></div>
        <div class="softkey-grid"></div>
      </div>
    `;
    root.dataset.deckName = deckName;
    this._renderDeck(root, deckName);
  }

  _renderAllDecks() {
    this._renderDeck(this.moduleRoots['MAIN'], 'MAIN');
    this._renderDeck(this.moduleRoots['DSP/CW'], 'DSP/CW');
    this._renderDeck(this.moduleRoots['ALL'], 'ALL');
  }

  _renderDeck(root, deckName) {
    const grid = root.querySelector('.softkey-grid');
    const picker = root.querySelector('.flat-picker');
    grid.innerHTML = '';

    const visibleTiles = TILE_DEFS.filter(
      (t) => t.deck.includes(deckName) && this.capabilities.has(t.cap)
    );

    for (const tile of visibleTiles) {
      const btn = document.createElement('button');
      btn.type = 'button';
      btn.className = 'bevel-key';
      btn.dataset.tileId = tile.id;
      const rawVal = tile.get(this.state);
      const disp = tile.fmt ? tile.fmt(rawVal) : `${rawVal}${tile.unit ? tile.unit : ''}`;
      const isArmed = this.armedFocusTile && this.armedFocusTile.id === tile.id;
      const isActive = (tile.isActive ? tile.isActive(this.state) : false) ||
                       (this.openPickerTileId === tile.id);
      if (isActive) btn.classList.add('active');
      if (isArmed) btn.classList.add('armed');

      btn.innerHTML = `
        <span class="key-top">${tile.label}</span>
        <span class="key-val">${disp}</span>
        <span class="key-led"></span>
      `;

      btn.addEventListener('click', () => {
        if (tile.kind === 'FOCUS') {
          this.openPickerTileId = null;
          this._armFocus(tile);
        } else if (tile.kind === 'CYCLE') {
          const cur = String(tile.get(this.state));
          const idx = tile.options.indexOf(cur);
          const next = tile.options[(idx + 1) % tile.options.length];
          tile.set(next, this.client, this.state);
        } else if (tile.kind === 'PICKER') {
          this.openPickerTileId = this.openPickerTileId === tile.id ? null : tile.id;
          this._renderAllDecks();
        }
      });
      grid.appendChild(btn);
    }

    // Flat inline picker (no nested drawers!)
    const pickerTile = visibleTiles.find((t) => t.id === this.openPickerTileId && t.kind === 'PICKER');
    if (!pickerTile) {
      picker.hidden = true;
      picker.innerHTML = '';
    } else {
      picker.hidden = false;
      const cur = String(pickerTile.get(this.state));
      picker.innerHTML = `<div class="flat-picker-hdr"><span>SELECT ${pickerTile.label}</span><button type="button" class="tab-act close">X</button></div><div class="flat-picker-opts"></div>`;
      picker.querySelector('.close').addEventListener('click', () => {
        this.openPickerTileId = null;
        this._renderAllDecks();
      });
      const optsEl = picker.querySelector('.flat-picker-opts');
      for (const opt of pickerTile.options) {
        const b = document.createElement('button');
        b.type = 'button';
        b.className = `mini-btn${opt === cur ? ' on' : ''}`;
        b.textContent = pickerTile.fmt ? pickerTile.fmt(opt) : opt;
        b.addEventListener('click', () => {
          pickerTile.set(opt, this.client, this.state);
          this.openPickerTileId = null;
          this._renderAllDecks();
        });
        optsEl.appendChild(b);
      }
    }
  }

  /* --- Module 6: LOG --- */
  _buildLogModule(root) {
    root.innerHTML = `
      <div class="pane-pad">
        <div class="digi-controls-row">
          <input id="log-search" type="text" placeholder="Filter callsign..." style="flex:1;background:var(--input-bg);border:1px solid var(--border-mid);padding:4px 6px;font-family:var(--font-mono);" />
          <button id="log-refresh-btn" class="mini-btn" type="button">REFRESH</button>
          <a id="log-adif-link" class="mini-btn" href="/api/v1/adif" download="sbitx_log.adi" style="text-decoration:none;">ADIF EXPORT</a>
        </div>
        <div class="log-table-wrap">
          <table class="hw-table">
            <thead><tr><th>DATE</th><th>UTC</th><th>FREQ</th><th>MODE</th><th>CALL</th><th>SENT</th><th>RCVD</th><th>GRID</th></tr></thead>
            <tbody id="log-tbody"></tbody>
          </table>
        </div>
      </div>
    `;
    const query = () => {
      const s = root.querySelector('#log-search').value.trim().toUpperCase();
      this.client.send('log.query', { search: s, limit: 50 });
    };
    root.querySelector('#log-refresh-btn').addEventListener('click', query);
    root.querySelector('#log-search').addEventListener('input', query);
  }

  _renderLog() {
    const tbody = this.moduleRoots['LOG'].querySelector('#log-tbody');
    tbody.innerHTML = '';
    if (this.logRows.length === 0) {
      tbody.innerHTML = '<tr><td colspan="8" style="color:var(--text-muted)">No logged QSOs yet. Log a contact from DIGI to populate.</td></tr>';
      return;
    }
    for (const r of this.logRows) {
      const tr = document.createElement('tr');
      tr.innerHTML = `<td>${r.date}</td><td>${r.time}</td><td>${r.freq_khz}</td><td>${r.mode}</td><td><strong>${r.call}</strong></td><td>${r.rst_sent}</td><td>${r.rst_rcvd}</td><td>${r.grid}</td>`;
      tbody.appendChild(tr);
    }
  }

  /* --- Module 7: CMD --- */
  _buildCmdModule(root) {
    root.innerHTML = `
      <div class="pane-pad">
        <div id="wd-status-bar" class="wd-status-bar">
          <span>PTT WATCHDOG: ARMED (5000 ms)</span>
          <span>TRIPS: 0 (last: none)</span>
        </div>
        <div id="cmd-output" class="cmd-output"></div>
        <form id="cmd-form" class="digi-tx-row">
          <input id="cmd-input" type="text" placeholder="\\freq 14074  |  \\mode USB  |  \\status  |  \\watchdog" />
          <button class="mini-btn on" type="submit">EXEC</button>
        </form>
      </div>
    `;
    root.querySelector('#cmd-form').addEventListener('submit', (ev) => {
      ev.preventDefault();
      const inp = root.querySelector('#cmd-input');
      const cmd = inp.value.trim();
      if (!cmd) return;
      this._appendCmdLine(`> ${cmd}`);
      this.client.send('cmd.exec', { command: cmd });
      inp.value = '';
    });
    this._renderCmd();
  }

  _appendCmdLine(line) {
    this.cmdLines.push(line);
    if (this.cmdLines.length > 120) this.cmdLines.shift();
    this._renderCmd();
  }

  _renderCmd() {
    const root = this.moduleRoots['CMD'];
    const out = root.querySelector('#cmd-output');
    out.textContent = this.cmdLines.join('\n');
    out.scrollTop = out.scrollHeight;
    root.querySelector('#wd-status-bar').innerHTML =
      `<span>PTT WATCHDOG: ${this.state.tx ? 'ACTIVE TX' : 'ARMED'} (${this.state.watchdog_ms} ms)</span>` +
      `<span>TRIPS: ${this.watchdogTrips} (last: ${this.watchdogLastReason})</span>`;
  }

  /* --- Module 8: SET (Faceplate STYLE lives EXCLUSIVELY here) --- */
  _buildSetModule(root) {
    root.innerHTML = `
      <div class="pane-pad">
        <div class="set-row">
          <label>FACEPLATE STYLE (CONFIGURED ONLY IN SET)</label>
          <div class="style-selector-row">
            <button type="button" class="mini-btn" data-style-opt="icom">Icom TFT</button>
            <button type="button" class="mini-btn" data-style-opt="daylight">Daylight Field</button>
            <button type="button" class="mini-btn" data-style-opt="night">Night Ops</button>
          </div>
        </div>
        <div class="set-grid">
          <div class="set-row"><label for="set-mycall">STATION CALLSIGN</label><input id="set-mycall" type="text" /></div>
          <div class="set-row"><label for="set-mygrid">GRID SQUARE</label><input id="set-mygrid" type="text" /></div>
          <div class="set-row"><label for="set-pota">POTA / xOTA REF</label><input id="set-pota" type="text" placeholder="US-1234" /></div>
          <div class="set-row"><label for="set-wd">PTT WATCHDOG TIMEOUT (ms)</label><input id="set-wd" type="number" min="1000" max="15000" step="500" /></div>
          <div class="set-row"><label for="set-ws-url">DAEMON WEBSOCKET URL</label><input id="set-ws-url" type="text" /></div>
          <div class="set-row">
            <label for="set-wf-pal">WATERFALL PALETTE</label>
            <select id="set-wf-pal">
              <option value="auto">Match Faceplate Style</option>
              <option value="icom">Icom Blue-Cyan-Red</option>
              <option value="daylight">Daylight Cobalt-Crimson</option>
              <option value="night">Night Ops Ruby-Gold</option>
            </select>
          </div>
          <div class="set-row">
            <label for="set-tci">TCI BRIDGE (OPTIONAL)</label>
            <select id="set-tci"><option value="off">OFF</option><option value="on">ON (:50001)</option></select>
          </div>
          <div class="set-row">
            <label for="set-rig-profile">RIG CAPABILITY PROFILE</label>
            <select id="set-rig-profile">
              <option value="sbitx">sBitx (IF / DRIVE / MIC / COMP)</option>
              <option value="qmx">QMX / QMX+ Preview (ATT / QSK / PWR)</option>
            </select>
          </div>
        </div>
        <div class="digi-controls-row">
          <button id="set-save-btn" class="mini-btn on" type="button">APPLY SETTINGS</button>
          <button id="set-reconn-btn" class="mini-btn" type="button">RECONNECT WS</button>
        </div>
      </div>
    `;

    root.querySelectorAll('[data-style-opt]').forEach((btn) => {
      btn.addEventListener('click', () => this.applyStyle(btn.dataset.styleOpt));
    });

    root.querySelector('#set-wf-pal').addEventListener('change', (ev) => {
      this.settings.wfPalette = ev.target.value;
      if (this.panView) this.panView.setPalette(this.settings.wfPalette);
    });

    root.querySelector('#set-rig-profile').addEventListener('change', (ev) => {
      const prof = ev.target.value;
      this.rigId = prof;
      const base = ['BAND', 'MODE', 'STEP', 'BW', 'AF', 'AGC', 'RIT', 'SPLIT', 'NR', 'NB', 'NOTCH', 'WPM', 'PITCH', 'A/B'];
      const extra = prof === 'qmx' ? ['ATT', 'QSK', 'PWR'] : ['IF', 'DRIVE', 'MIC', 'COMP', 'CESSB', 'SQUELCH', 'TUNE'];
      this.capabilities = new Set([...base, ...extra]);
      this.renderTopCluster();
      this._renderAllDecks();
      this._renderExt();
    });

    root.querySelector('#set-save-btn').addEventListener('click', () => {
      const mycall = root.querySelector('#set-mycall').value.trim().toUpperCase();
      const mygrid = root.querySelector('#set-mygrid').value.trim().toUpperCase();
      const pota_ref = root.querySelector('#set-pota').value.trim().toUpperCase();
      const watchdog_ms = Number(root.querySelector('#set-wd').value) || 5000;
      this.settings.daemonUrl = root.querySelector('#set-ws-url').value.trim() || this.client.defaultWsUrl();
      try { localStorage.setItem('sbitx_ws_url', this.settings.daemonUrl); } catch (_) {}
      this.client.send('rig.set', { mycall, mygrid, pota_ref, watchdog_ms });
    });

    root.querySelector('#set-reconn-btn').addEventListener('click', () => {
      this.settings.daemonUrl = root.querySelector('#set-ws-url').value.trim() || this.client.defaultWsUrl();
      this.client.connect(this.settings.daemonUrl, this.settings.passkey);
    });
    this._syncSetControls();
  }

  _syncSetControls() {
    const root = this.moduleRoots['SET'];
    if (!root) return;
    root.querySelectorAll('[data-style-opt]').forEach((btn) => {
      btn.classList.toggle('on', btn.dataset.styleOpt === this.settings.style);
    });
    const setVal = (sel, v) => {
      const el = root.querySelector(sel);
      if (el && document.activeElement !== el) el.value = v ?? '';
    };
    setVal('#set-mycall', this.state.mycall);
    setVal('#set-mygrid', this.state.mygrid);
    setVal('#set-pota', this.state.pota_ref);
    setVal('#set-wd', this.state.watchdog_ms);
    setVal('#set-ws-url', this.settings.daemonUrl);
  }

  /* --- Module 9: EXT (Tile / Plugin Registry) --- */
  _buildExtModule(root) {
    root.innerHTML = `<div class="pane-pad"><div id="ext-body"></div></div>`;
    this._renderExt();
  }

  _renderExt() {
    const el = this.moduleRoots['EXT'].querySelector('#ext-body');
    const caps = Array.from(this.capabilities).sort().join(' · ');
    el.innerHTML = `
      <div class="set-row">
        <label>ACTIVE RIG BACKEND & CAPABILITY MASK</label>
        <div style="font-family:var(--font-mono);font-size:11px;line-height:1.6;">
          <div><strong>RIG:</strong> ${this.rigId.toUpperCase()}</div>
          <div><strong>MASKED CONTROLS (${this.capabilities.size}):</strong> ${caps}</div>
          <div><strong>FUTURE BACKENDS:</strong> sbitx_ws (Phase 1B/2), qmx_usb (Phase 3), rtl_sdr / cat_analog</div>
        </div>
      </div>
    `;
  }

  /* --- Protocol event wiring --- */
  _bindProtocol() {
    this.client.addEventListener('connection', (ev) => {
      const st = ev.detail.state;
      const badge = document.getElementById('conn-badge');
      badge.dataset.state = st;
      badge.textContent = st === 'connected' ? 'WS LIVE' : (st === 'sim' ? 'SIM RADIO' : st.toUpperCase());
    });

    this.client.addEventListener('spectrum', (ev) => {
      if (this.panView) this.panView.pushFrame(ev.detail);
    });

    this.client.addEventListener('message', (ev) => {
      const { type, payload } = ev.detail;
      if (type === 'session.welcome' && payload) {
        this.rigId = payload.rig_id || 'sbitx';
        if (payload.capabilities && Array.isArray(payload.capabilities.controls)) {
          this.capabilities = new Set(payload.capabilities.controls);
        }
        this.client.send('pan.configure', {
          enabled: true,
          display_span_hz: this.panSpanHz,
          center_hz: this.panCenterHz,
          display_width_px: 1024,
          max_bins: 0,
          refresh_ms: 50,
        });
        this.client.send('log.query', { limit: 50 });
        this._renderAllDecks();
        this._renderExt();
      } else if ((type === 'state.snapshot' || type === 'state.patch') && payload) {
        this.state = { ...this.state, ...payload };
        this.renderTopCluster();
        this._renderAllDecks();
        this._renderFocusStrip();
        this._syncSetControls();
        this._renderCmd();
        if (this.panView) this.panView.setState(this.state);
      } else if (type === 'meter.update' && payload) {
        const isVoip = this.digi.submode === 'VOIP';
        this.meter.setReading({
          tx: this.state.tx,
          voip: isVoip,
          sUnits: payload.s_units,
          sOverDb: payload.s_over_db,
          fwdWatts: payload.fwd_watts,
          vswr: payload.vswr,
          voipDbfs: payload.voip_dbfs,
        });
        const mr = document.getElementById('meter-readout');
        if (this.state.tx) {
          mr.textContent = `TX ${payload.fwd_watts.toFixed(1)}W · SWR ${payload.vswr.toFixed(2)}`;
        } else if (isVoip) {
          mr.textContent = `VoIP ${payload.voip_dbfs.toFixed(1)} dBFS`;
        } else {
          const sTxt = payload.s_over_db > 0 ? `S9+${payload.s_over_db}` : `S${payload.s_units}`;
          mr.textContent = `${sTxt}  ${payload.s_dbm.toFixed(0)} dBm`;
        }
        document.getElementById('supply-readout').textContent =
          `${payload.volts.toFixed(1)}V ${payload.amps.toFixed(1)}A`;
      } else if (type === 'digi.decode' && payload) {
        this.digi.decodes.push(payload);
        if (this.digi.decodes.length > 100) this.digi.decodes.shift();
        this._renderDigi();
      } else if (type === 'digi.queue' && payload) {
        this.digi.auto_mode = payload.auto_mode || this.digi.auto_mode;
        this.digi.even_odd = payload.even_odd || this.digi.even_odd;
        this.digi.tx_text = payload.tx_text || '';
        if (payload.selected) this.digi.selected = { ...this.digi.selected, ...payload.selected };
        this.digi.queue = Array.isArray(payload.queue) ? payload.queue : [];
        this._renderDigi();
      } else if (type === 'log.results' && payload) {
        this.logRows = Array.isArray(payload.rows) ? payload.rows : [];
        this._renderLog();
      } else if ((type === 'cmd.output' || type === 'cmd.reply') && payload && payload.text) {
        this._appendCmdLine(payload.text);
      } else if (type === 'ptt.watchdog_trip' && payload) {
        this.watchdogTrips++;
        this.watchdogLastReason = payload.reason || 'timeout';
        this._renderCmd();
        this._showAlert(`PTT WATCHDOG TRIPPED: ${payload.reason} (${payload.elapsed_ms} ms) — TX DROPPED`);
      } else if (type === 'error' && payload) {
        this._appendCmdLine(`[ERROR ${payload.code}] ${payload.message}`);
      }
    });
  }

  _showAlert(msg) {
    const el = document.getElementById('rf-alert-banner');
    el.textContent = msg;
    el.hidden = false;
    clearTimeout(this._alertTimer);
    this._alertTimer = setTimeout(() => { el.hidden = true; }, 4500);
  }

  _formatFreq(hz) {
    const n = Math.max(0, Math.round(Number(hz) || 0));
    const mhz = Math.floor(n / 1_000_000);
    const khz = Math.floor((n % 1_000_000) / 1000);
    const rem = n % 1000;
    return `${String(mhz).padStart(2, '0')}.${String(khz).padStart(3, '0')}.${String(rem).padStart(3, '0')}`;
  }

  renderTopCluster() {
    const s = this.state;
    const isB = s.vfo_active === 'B';
    const primaryF = isB ? s.vfo_b_hz : s.vfo_a_hz;
    const secondaryF = isB ? s.vfo_a_hz : s.vfo_b_hz;
    const secondaryM = isB ? s.vfo_a_mode : s.vfo_b_mode;

    document.getElementById('vfo-a-digits').textContent = this._formatFreq(primaryF);
    document.getElementById('vfo-b-digits').textContent = this._formatFreq(secondaryF);
    document.getElementById('vfo-b-mode').textContent = secondaryM;
    document.getElementById('station-badge').textContent =
      `${s.mycall}${s.pota_ref ? ' · ' + s.pota_ref : ''} · ${this.rigId.toUpperCase()}`;

    document.getElementById('flag-band').textContent = s.band;
    document.getElementById('flag-mode').textContent = s.mode;
    document.getElementById('flag-rit').classList.toggle('on', Boolean(s.rit_on));
    document.getElementById('flag-split').classList.toggle('on', Boolean(s.split));

    document.getElementById('btn-tx').classList.toggle('active', Boolean(s.tx && !s.tune));
    document.getElementById('btn-tune').classList.toggle('active', Boolean(s.tx && s.tune));

    const panRoot = this.moduleRoots['PAN'];
    if (panRoot) {
      const bwK = (((s.bw_high_hz || 3000) - (s.bw_low_hz || 200)) / 1000).toFixed(1);
      panRoot.querySelector('#pan-mode-bw').textContent = `${s.mode} · ${bwK}k`;
      panRoot.querySelector('#pan-nr-flag').classList.toggle('on', Boolean(s.nr));
      const txFlag = panRoot.querySelector('#pan-tx-flag');
      txFlag.textContent = s.tx ? (s.tune ? 'TUNE' : 'TX') : 'RX';
      txFlag.classList.toggle('on', Boolean(s.tx));
    }
  }

  _startWatchdogUiTick() {
    setInterval(() => {
      const lbl = document.getElementById('tx-wd-label');
      if (!lbl) return;
      if (this.state.tx && this.client.pttLeaseId) {
        const remMs = Math.max(0, this.client.pttTtlMs - (performance.now() - this.client.pttLastHbAt));
        lbl.textContent = `WD ${(remMs / 1000).toFixed(1)}s`;
      } else {
        lbl.textContent = `PTT · ${((this.state.watchdog_ms || 5000) / 1000).toFixed(1)}s`;
      }
    }, 200);
  }
}

window.addEventListener('DOMContentLoaded', () => {
  window.__unifiedConsole = new ConsoleApp();
});
