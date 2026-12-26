/* Unified RF Console coordinator.
 * Composes protocol client, state model, dock manager, and standalone UI components.
 */

import { RadioClient } from './protocol.js';
import { AnalogMeter } from './meter.js';
import { ALL_MODULES, createInitialRadioState, capabilitiesForProfile } from './state.js';
import { DockManager } from './layout/docks.js';
import { TopBarComponent } from './components/top_bar.js';
import { FocusStripComponent } from './components/focus_strip.js';
import { PanPanelComponent } from './components/pan_panel.js';
import { SoftkeyDeckComponent } from './components/softkey_deck.js';
import { DigiPanelComponent } from './components/digi_panel.js';
import { LogPanelComponent } from './components/log_panel.js';
import { CmdPanelComponent } from './components/cmd_panel.js';
import { SettingsPanelComponent } from './components/settings_panel.js';
import { ExtPanelComponent } from './components/ext_panel.js';

class ConsoleApp {
  constructor() {
    this.client = new RadioClient();
    this.state = createInitialRadioState();
    this.rigId = 'sbitx';
    this.capabilities = capabilitiesForProfile('sbitx');
    this.openPickerTileId = null;

    this.settings = {
      style: localStorage.getItem('sbitx_style') || 'icom',
      daemonUrl: localStorage.getItem('sbitx_ws_url') || this.client.defaultWsUrl(),
      passkey: localStorage.getItem('sbitx_passkey') || '123',
      wfPalette: 'auto',
      tciEnabled: false,
    };

    this.moduleRoots = this._createModuleRoots();
    this._mountComponents();

    this.docks = new DockManager({
      moduleIds: ALL_MODULES,
      moduleRoots: this.moduleRoots,
      onLayoutChange: () => this.panPanel.redraw(),
    });
    this.layout = this.docks.layout;

    this.meter = new AnalogMeter(document.getElementById('smeter-canvas'));
    this.meter.start();

    this.applyStyle(this.settings.style);
    this._bindProtocol();
    this.docks.render();
    this._renderAll();

    this.client.connect(this.settings.daemonUrl, this.settings.passkey);
  }

  _createModuleRoots() {
    const roots = {};
    for (const id of ALL_MODULES) {
      const el = document.createElement('div');
      el.className = 'module-root';
      el.style.cssText = 'display:flex;flex-direction:column;flex:1;min-height:0;';
      el.dataset.module = id;
      roots[id] = el;
    }
    return roots;
  }

  _mountComponents() {
    const getState = () => this.state;
    const getCapabilities = () => this.capabilities;

    const handleAction = (action) => {
      if (action === 'OPEN_KEYPAD') {
        this.focusStrip.disarm();
        this.topBar.toggleKeypad(true);
      } else if (action === 'SNAP_PAN') {
        this.panPanel.snapshotPng();
        this._showAlert('PANADAPTER SNAPSHOT SAVED (PNG)');
      } else if (action === 'ABORT_TX') {
        this.client.send('tx.abort', {});
        this.client.releasePtt();
        this._showAlert('TX ABORTED (ESC)');
      }
    };

    this.topBar = new TopBarComponent({
      client: this.client,
      getState,
      getCapabilities,
      getArmedId: () => this.focusStrip.getArmedId(),
      onArmFocus: (tile) => {
        this.openPickerTileId = null;
        this.focusStrip.armOrToggle(tile);
        this._renderDecks();
      },
      onToggleDashboard: () => this.docks && this.docks.toggleDashboard(),
      isDashboardOpen: () => Boolean(this.docks && this.docks.isDashboardOpen()),
      onAction: handleAction,
    });
    this.focusStrip = new FocusStripComponent({
      client: this.client,
      getState,
      onDisarm: () => {
        this._renderDecks();
        this.topBar.render(this.state, this.rigId);
      },
    });
    this.panPanel = new PanPanelComponent({
      root: this.moduleRoots['PAN'],
      client: this.client,
      getState,
    });
    this.panView = this.panPanel.view;

    this.decks = ['MAIN', 'DSP/CW', 'ALL'].map((deckName) => new SoftkeyDeckComponent({
      root: this.moduleRoots[deckName],
      deckName,
      client: this.client,
      getState,
      getCapabilities,
      getArmedId: () => this.focusStrip.getArmedId(),
      getOpenPickerId: () => this.openPickerTileId,
      onArmFocus: (tile) => {
        this.topBar.closeOverlays();
        this.focusStrip.armOrToggle(tile);
        this._renderDecks();
        this.topBar.render(this.state, this.rigId);
      },
      onTogglePicker: (tileId) => {
        this.topBar.closeOverlays();
        this.openPickerTileId = tileId;
        this._renderDecks();
      },
      onAction: handleAction,
    }));

    this.digiPanel = new DigiPanelComponent({
      root: this.moduleRoots['DIGI'],
      client: this.client,
      getState,
    });
    this.logPanel = new LogPanelComponent({
      root: this.moduleRoots['LOG'],
      client: this.client,
      getState,
    });
    this.cmdPanel = new CmdPanelComponent({
      root: this.moduleRoots['CMD'],
      client: this.client,
      getState,
    });
    this.settingsPanel = new SettingsPanelComponent({
      root: this.moduleRoots['SET'],
      client: this.client,
      settings: this.settings,
      onStyleChange: (style) => this.applyStyle(style),
      onPaletteChange: (pal) => this.panPanel.setPalette(pal),
      onPanOptsChange: (opts) => this.panPanel.applyDisplayOpts(opts),
      onSnapPan: () => handleAction('SNAP_PAN'),
      onRigProfileChange: (profile) => {
        this.rigId = profile;
        this.capabilities = capabilitiesForProfile(profile);
        this._renderAll();
      },
      onReconnect: (url) => this.client.connect(url, this.settings.passkey),
    });
    this.extPanel = new ExtPanelComponent({
      root: this.moduleRoots['EXT'],
      client: this.client,
      getState,
    });
  }

  applyStyle(styleKey) {
    const valid = ['icom', 'daylight', 'night'].includes(styleKey) ? styleKey : 'icom';
    this.settings.style = valid;
    document.documentElement.setAttribute('data-style', valid);
    try { localStorage.setItem('sbitx_style', valid); } catch (_) {}
    this.panPanel.redraw();
    this.settingsPanel.render(this.state);
  }

  _renderDecks() {
    for (const deck of this.decks) deck.render();
  }

  _renderAll() {
    this.meter.setAgc(this.state.agc);
    this.topBar.render(this.state, this.rigId);
    this.panPanel.render(this.state);
    this._renderDecks();
    this.focusStrip.render(this.state);
    this.settingsPanel.render(this.state);
    this.cmdPanel.render();
    this.extPanel.render(this.rigId, this.capabilities);
  }

  _showAlert(msg) {
    const el = document.getElementById('rf-alert-banner');
    el.textContent = msg;
    el.hidden = false;
    clearTimeout(this._alertTimer);
    this._alertTimer = setTimeout(() => { el.hidden = true; }, 4500);
  }

  _bindProtocol() {
    this.client.addEventListener('connection', (ev) => {
      this.topBar.setConnectionState(ev.detail.state);
    });

    this.client.addEventListener('spectrum', (ev) => {
      this.panPanel.pushFrame(ev.detail);
    });

    this.client.addEventListener('message', (ev) => {
      const { type, payload } = ev.detail;
      if (type === 'session.welcome' && payload) {
        this.rigId = payload.rig_id || 'sbitx';
        if (payload.capabilities && Array.isArray(payload.capabilities.controls)) {
          this.capabilities = new Set(payload.capabilities.controls);
        }
        this.panPanel.configureStream(1024);
        this.client.send('log.query', { limit: 50 });
        this.client.send('eq.get', {});
        this.client.send('macro.list', {});
        this.topBar.render(this.state, this.rigId);
        this._renderDecks();
        this.extPanel.render(this.rigId, this.capabilities);
      } else if ((type === 'state.snapshot' || type === 'state.patch') && payload) {
        this.state = { ...this.state, ...payload };
        this._renderAll();
      } else if (type === 'meter.update' && payload) {
        const isVoip = this.digiPanel.getSubmode() === 'VOIP';
        this.meter.setReading({
          tx: this.state.tx,
          voip: isVoip,
          sUnits: payload.s_units,
          sOverDb: payload.s_over_db,
          fwdWatts: payload.fwd_watts,
          vswr: payload.vswr,
          voipDbfs: payload.voip_dbfs,
        });
        this.topBar.renderMeterText({ tx: this.state.tx, voip: isVoip, payload });
      } else if (type === 'digi.decode' && payload) {
        this.digiPanel.pushDecode(payload);
      } else if (type === 'digi.queue' && payload) {
        this.digiPanel.updateQueue(payload);
      } else if (type === 'log.results' && payload) {
        this.logPanel.setRows(payload.rows);
      } else if (type === 'eq.state' && payload) {
        this.settingsPanel.setEqState(payload);
      } else if (type === 'macro.list' && payload) {
        this.digiPanel.setMacroList(payload.files);
      } else if (type === 'macro.data' && payload) {
        this.digiPanel.setMacroData(payload.file, payload.macros);
      } else if (type === 'swr.result' && payload) {
        this.extPanel.setSwrResult(payload.points);
      } else if ((type === 'cmd.output' || type === 'cmd.reply') && payload && payload.text) {
        this.cmdPanel.appendLine(payload.text);
      } else if (type === 'ptt.watchdog_trip' && payload) {
        this.cmdPanel.recordWatchdogTrip(payload.reason);
        this._showAlert(`PTT WATCHDOG TRIPPED: ${payload.reason} (${payload.elapsed_ms} ms) — TX DROPPED`);
      } else if (type === 'error' && payload) {
        this.cmdPanel.appendLine(`[ERROR ${payload.code}] ${payload.message}`);
      }
    });
  }
}

window.addEventListener('DOMContentLoaded', () => {
  window.__unifiedConsole = new ConsoleApp();
});
