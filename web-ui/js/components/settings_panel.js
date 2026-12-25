/* SET panel component: faceplate style selector (ONLY in SET), station callsign/grid/POTA,
 * PTT watchdog timeout, WebSocket URL, waterfall palette, TCI toggle, and rig profile switch.
 */

export class SettingsPanelComponent {
  constructor({ root, client, settings, onStyleChange, onPaletteChange, onRigProfileChange, onReconnect }) {
    this.root = root;
    this.client = client;
    this.settings = settings;
    this.onStyleChange = onStyleChange;
    this.onPaletteChange = onPaletteChange;
    this.onRigProfileChange = onRigProfileChange;
    this.onReconnect = onReconnect;
    this._build();
  }

  _build() {
    this.root.innerHTML = `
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

    this.root.querySelectorAll('[data-style-opt]').forEach((btn) => {
      btn.addEventListener('click', () => this.onStyleChange(btn.dataset.styleOpt));
    });

    this.root.querySelector('#set-wf-pal').addEventListener('change', (ev) => {
      this.settings.wfPalette = ev.target.value;
      this.onPaletteChange(this.settings.wfPalette);
    });

    this.root.querySelector('#set-rig-profile').addEventListener('change', (ev) => {
      this.onRigProfileChange(ev.target.value);
    });

    this.root.querySelector('#set-save-btn').addEventListener('click', () => {
      const mycall = this.root.querySelector('#set-mycall').value.trim().toUpperCase();
      const mygrid = this.root.querySelector('#set-mygrid').value.trim().toUpperCase();
      const pota_ref = this.root.querySelector('#set-pota').value.trim().toUpperCase();
      const watchdog_ms = Number(this.root.querySelector('#set-wd').value) || 5000;
      this.settings.daemonUrl = this.root.querySelector('#set-ws-url').value.trim() || this.client.defaultWsUrl();
      try { localStorage.setItem('sbitx_ws_url', this.settings.daemonUrl); } catch (_) {}
      this.client.send('rig.set', { mycall, mygrid, pota_ref, watchdog_ms });
    });

    this.root.querySelector('#set-reconn-btn').addEventListener('click', () => {
      this.settings.daemonUrl = this.root.querySelector('#set-ws-url').value.trim() || this.client.defaultWsUrl();
      this.onReconnect(this.settings.daemonUrl);
    });
  }

  render(state) {
    this.root.querySelectorAll('[data-style-opt]').forEach((btn) => {
      btn.classList.toggle('on', btn.dataset.styleOpt === this.settings.style);
    });
    const setVal = (sel, v) => {
      const el = this.root.querySelector(sel);
      if (el && document.activeElement !== el) el.value = v ?? '';
    };
    setVal('#set-mycall', state.mycall);
    setVal('#set-mygrid', state.mygrid);
    setVal('#set-pota', state.pota_ref);
    setVal('#set-wd', state.watchdog_ms);
    setVal('#set-ws-url', this.settings.daemonUrl);
  }
}
