/* SET panel component (100% Legacy sBitx Parity):
 * Sub-tabs:
 * - STATION: Faceplate style (ONLY in SET), callsign/grid/xOTA/ref/exchange/serial, passkey, watchdog, WS URL, rig profile, fullscreen
 * - DSP & EQ: Interactive 5-band TX/RX Parametric EQ editor + curve, Notch BW, APF Gain/Width, DSP Thresh/Intvl, CW Input/Delay, Zero Sens, BFO Offset
 * - FTX / LOG: FTX Repeat, CQ Type, Auto Freq, Queue Max, Queue Full Policy, Click Behavior, Recent QSO Age
 * - PAN / WF: Waterfall Palette, Min/Max dB, Speed, Direction, Callsigns, Scope Averaging, Auto-Scale, Snapshot PNG
 * - HW & NET: Max VSWR, VSWR Protect + Reset, Tune Power/Duration, Warn/Crit Voltage, USB Audio Out/In, Telnet URL, UDP/ADIF Broadcast, TCI Bridge
 */

const DEFAULT_EQ_BANDS = [
  { freq: 80, gain: 0, bw: 1.0 },
  { freq: 250, gain: 0, bw: 1.0 },
  { freq: 500, gain: 0, bw: 1.0 },
  { freq: 1200, gain: 0, bw: 1.0 },
  { freq: 2500, gain: 0, bw: 1.0 },
];

export class SettingsPanelComponent {
  constructor({
    root,
    client,
    settings,
    onStyleChange,
    onPaletteChange,
    onPanOptsChange,
    onSnapPan,
    onRigProfileChange,
    onReconnect,
  }) {
    this.root = root;
    this.client = client;
    this.settings = settings;
    this.onStyleChange = onStyleChange;
    this.onPaletteChange = onPaletteChange;
    this.onPanOptsChange = onPanOptsChange || (() => {});
    this.onSnapPan = onSnapPan || (() => {});
    this.onRigProfileChange = onRigProfileChange;
    this.onReconnect = onReconnect;

    this.activeTab = 'STATION';
    this.eqMode = 'tx';
    this.eqState = {
      tx_enabled: false,
      rx_enabled: false,
      tx: DEFAULT_EQ_BANDS.map((b) => ({ ...b })),
      rx: DEFAULT_EQ_BANDS.map((b) => ({ ...b })),
    };
    this._build();
  }

  setEqState(payload) {
    if (!payload) return;
    this.eqState = {
      tx_enabled: Boolean(payload.tx_enabled),
      rx_enabled: Boolean(payload.rx_enabled),
      tx: Array.isArray(payload.tx) && payload.tx.length === 5 ? payload.tx : this.eqState.tx,
      rx: Array.isArray(payload.rx) && payload.rx.length === 5 ? payload.rx : this.eqState.rx,
    };
    this._renderEqEditor();
  }

  _build() {
    this.root.innerHTML = `
      <div class="pane-pad set-pane">
        <div class="digi-subbar set-subbar">
          <button class="mini-btn on" type="button" data-set-tab="STATION">STATION</button>
          <button class="mini-btn" type="button" data-set-tab="DSPEQ">DSP &amp; EQ</button>
          <button class="mini-btn" type="button" data-set-tab="FTX">FTX / LOG</button>
          <button class="mini-btn" type="button" data-set-tab="PANWF">PAN / WF</button>
          <button class="mini-btn" type="button" data-set-tab="HWNET">HW &amp; NET</button>
        </div>

        <!-- TAB 1: STATION -->
        <div class="set-tab-view" data-set-view="STATION">
          <div class="set-row">
            <label>FACEPLATE STYLE (CONFIGURED ONLY IN SET)</label>
            <div class="style-selector-row">
              <button type="button" class="mini-btn" data-style-opt="icom">Icom TFT</button>
              <button type="button" class="mini-btn" data-style-opt="daylight">Daylight Field</button>
              <button type="button" class="mini-btn" data-style-opt="night">Night Ops</button>
              <button id="set-fullscreen-btn" type="button" class="mini-btn">FULLSCREEN</button>
            </div>
          </div>
          <div class="set-grid">
            <div class="set-row"><label for="set-mycall">STATION CALLSIGN</label><input id="set-mycall" type="text" /></div>
            <div class="set-row"><label for="set-mygrid">GRID SQUARE</label><input id="set-mygrid" type="text" /></div>
            <div class="set-row">
              <label for="set-xota">xOTA PROGRAM</label>
              <select id="set-xota"><option value="OFF">OFF</option><option value="POTA">POTA</option><option value="SOTA">SOTA</option><option value="IOTA">IOTA</option></select>
            </div>
            <div class="set-row"><label for="set-pota">xOTA / LOCATION REF</label><input id="set-pota" type="text" placeholder="US-1234" /></div>
            <div class="set-row"><label for="set-exch">SENT EXCHANGE</label><input id="set-exch" type="text" placeholder="599 CA" /></div>
            <div class="set-row"><label for="set-serial">CONTEST SERIAL #</label><input id="set-serial" type="number" min="0" max="99999" /></div>
            <div class="set-row"><label for="set-wd">PTT WATCHDOG (ms)</label><input id="set-wd" type="number" min="1000" max="15000" step="500" /></div>
            <div class="set-row"><label for="set-passkey">REMOTE PASSKEY</label><input id="set-passkey" type="password" placeholder="123" /></div>
            <div class="set-row"><label for="set-ws-url">DAEMON WEBSOCKET URL</label><input id="set-ws-url" type="text" /></div>
            <div class="set-row">
              <label for="set-rig-profile">RIG CAPABILITY PROFILE</label>
              <select id="set-rig-profile">
                <option value="sbitx">sBitx (Full sBitx Controls)</option>
                <option value="qmx">QMX / QMX+ Preview (ATT / QSK / PWR)</option>
              </select>
            </div>
          </div>
          <div class="digi-controls-row">
            <button id="set-save-station" class="mini-btn on" type="button">APPLY STATION</button>
            <button id="set-reconn-btn" class="mini-btn" type="button">RECONNECT WS</button>
          </div>
        </div>

        <!-- TAB 2: DSP & 5-BAND PARAMETRIC EQ -->
        <div class="set-tab-view" data-set-view="DSPEQ" hidden>
          <div class="digi-controls-row">
            <button id="eq-tab-tx" class="mini-btn on" type="button">TX EQ (5-BAND)</button>
            <button id="eq-tab-rx" class="mini-btn" type="button">RX EQ (5-BAND)</button>
            <button id="eq-enable-btn" class="mini-btn" type="button">TX EQ: OFF</button>
            <button id="eq-flat-btn" class="mini-btn" type="button">FLAT 0 dB</button>
          </div>
          <div id="eq-bands-grid" class="eq-bands-grid"></div>
          <div class="set-grid" style="margin-top:8px;">
            <div class="set-row"><label for="set-notch-bw">NOTCH BANDWIDTH (Hz)</label><input id="set-notch-bw" type="number" min="10" max="1000" step="10" /></div>
            <div class="set-row"><label for="set-apf-gain">APF GAIN (dB)</label><input id="set-apf-gain" type="number" min="0" max="15" step="1" /></div>
            <div class="set-row"><label for="set-apf-width">APF WIDTH (Hz)</label><input id="set-apf-width" type="number" min="10" max="500" step="10" /></div>
            <div class="set-row"><label for="set-dsp-th">DSP NOISE THRESHOLD</label><input id="set-dsp-th" type="number" min="0" max="100" step="5" /></div>
            <div class="set-row"><label for="set-dsp-iv">DSP UPDATE INTERVAL</label><input id="set-dsp-iv" type="number" min="10" max="200" step="10" /></div>
            <div class="set-row">
              <label for="set-cw-input">CW KEYER INPUT</label>
              <select id="set-cw-input"><option value="STRAIGHT">STRAIGHT</option><option value="IAMBIC">IAMBIC A</option><option value="IAMBICB">IAMBIC B</option></select>
            </div>
            <div class="set-row"><label for="set-cw-delay">CW BREAK-IN DELAY (ms)</label><input id="set-cw-delay" type="number" min="50" max="1000" step="25" /></div>
            <div class="set-row"><label for="set-zero-sens">ZERO-BEAT SENSITIVITY (1-10)</label><input id="set-zero-sens" type="number" min="1" max="10" step="1" /></div>
            <div class="set-row"><label for="set-bfo-ofs">BFO RUNTIME OFFSET (Hz)</label><input id="set-bfo-ofs" type="number" min="-5000" max="5000" step="10" /></div>
          </div>
          <div class="digi-controls-row">
            <button id="set-save-dsp" class="mini-btn on" type="button">APPLY DSP / CW</button>
          </div>
        </div>

        <!-- TAB 3: FTX / LOG -->
        <div class="set-tab-view" data-set-view="FTX" hidden>
          <div class="set-grid">
            <div class="set-row"><label for="set-ftx-rep">FTX REPEAT COUNT</label><input id="set-ftx-rep" type="number" min="1" max="10" /></div>
            <div class="set-row">
              <label for="set-ftx-cq">FTX CQ PREFIX</label>
              <select id="set-ftx-cq"><option value="CQ">CQ</option><option value="CQ POTA">CQ POTA</option><option value="CQ SOTA">CQ SOTA</option><option value="CQ DX">CQ DX</option></select>
            </div>
            <div class="set-row">
              <label for="set-ftx-af">FTX AUTO FREQ</label>
              <select id="set-ftx-af"><option value="off">OFF</option><option value="on">ON</option></select>
            </div>
            <div class="set-row"><label for="set-ftx-qmax">FTX QUEUE MAX</label><input id="set-ftx-qmax" type="number" min="0" max="20" /></div>
            <div class="set-row">
              <label for="set-ftx-qfull">FTX QUEUE FULL POLICY</label>
              <select id="set-ftx-qfull">
                <option value="REJECT">REJECT</option>
                <option value="DROP_OLDEST">DROP_OLDEST</option>
                <option value="DROP_NEWEST">DROP_NEWEST</option>
                <option value="DROP_LOWEST_PRI">DROP_LOWEST_PRI</option>
              </select>
            </div>
            <div class="set-row">
              <label for="set-ftx-clk">FTX CLICK BEHAVIOR</label>
              <select id="set-ftx-clk">
                <option value="ENQUEUE">ENQUEUE</option>
                <option value="REPLACE">REPLACE</option>
                <option value="SWITCH">SWITCH</option>
              </select>
            </div>
            <div class="set-row"><label for="set-recent-age">RECENT QSO DUPE AGE (hrs)</label><input id="set-recent-age" type="number" min="0" max="99999" /></div>
          </div>
          <div class="digi-controls-row">
            <button id="set-save-ftx" class="mini-btn on" type="button">APPLY FTX RULES</button>
          </div>
        </div>

        <!-- TAB 4: PAN / WATERFALL -->
        <div class="set-tab-view" data-set-view="PANWF" hidden>
          <div class="set-grid">
            <div class="set-row">
              <label for="set-wf-pal">WATERFALL PALETTE</label>
              <select id="set-wf-pal">
                <option value="auto">Match Faceplate Style</option>
                <option value="icom">Icom Blue-Cyan-Red</option>
                <option value="daylight">Daylight Cobalt-Crimson</option>
                <option value="night">Night Ops Ruby-Gold</option>
              </select>
            </div>
            <div class="set-row"><label for="set-wf-min">WF FLOOR (dB, WFMIN)</label><input id="set-wf-min" type="number" min="-140" max="-40" step="2" value="-118" /></div>
            <div class="set-row"><label for="set-wf-max">WF CEILING (dB, WFMAX)</label><input id="set-wf-max" type="number" min="-90" max="0" step="2" value="-38" /></div>
            <div class="set-row"><label for="set-wf-spd">WF SPEED (1-4, WFSPD)</label><input id="set-wf-spd" type="number" min="1" max="4" step="1" value="1" /></div>
            <div class="set-row">
              <label for="set-pan-dir">WF DIRECTION (PANDIR)</label>
              <select id="set-pan-dir"><option value="down">DOWN (Newest Top)</option><option value="up">UP (Newest Bottom)</option></select>
            </div>
            <div class="set-row">
              <label for="set-scope-avg">SPECTRUM AVG (SCOPEAVG)</label>
              <select id="set-scope-avg"><option value="0.25">FAST</option><option value="0.50" selected>MEDIUM</option><option value="0.78">SMOOTH</option></select>
            </div>
            <div class="set-row">
              <label for="set-auto-scope">AUTO-SCALE FLOOR</label>
              <select id="set-auto-scope"><option value="on" selected>ON</option><option value="off">MANUAL (WFMIN/MAX)</option></select>
            </div>
            <div class="set-row">
              <label for="set-wf-call">WATERFALL CALLSIGNS</label>
              <select id="set-wf-call"><option value="on" selected>ON</option><option value="off">OFF</option></select>
            </div>
          </div>
          <div class="digi-controls-row">
            <button id="set-apply-pan" class="mini-btn on" type="button">APPLY PAN / WF</button>
            <button id="set-snap-pan" class="mini-btn" type="button">SNAPSHOT PNG</button>
          </div>
        </div>

        <!-- TAB 5: HARDWARE & NETWORK -->
        <div class="set-tab-view" data-set-view="HWNET" hidden>
          <div class="set-grid">
            <div class="set-row"><label for="set-max-vswr">MAX VSWR LIMIT</label><input id="set-max-vswr" type="number" min="1.2" max="10" step="0.1" /></div>
            <div class="set-row">
              <label for="set-vswr-on">VSWR PROTECTION</label>
              <select id="set-vswr-on"><option value="on">ENABLED</option><option value="off">DISABLED</option></select>
            </div>
            <div class="set-row"><label for="set-tn-pwr">TUNE POWER (%)</label><input id="set-tn-pwr" type="number" min="1" max="100" step="5" /></div>
            <div class="set-row"><label for="set-tn-dur">TUNE DURATION (s)</label><input id="set-tn-dur" type="number" min="1" max="30" step="1" /></div>
            <div class="set-row"><label for="set-warn-v">WARN VOLTAGE (V)</label><input id="set-warn-v" type="number" min="8" max="18" step="0.1" /></div>
            <div class="set-row"><label for="set-crit-v">CRITICAL VOLTAGE (V)</label><input id="set-crit-v" type="number" min="8" max="18" step="0.1" /></div>
            <div class="set-row"><label for="set-usb-out">USB AUDIO OUT (ALSA)</label><input id="set-usb-out" type="text" placeholder="plughw:1,0" /></div>
            <div class="set-row"><label for="set-usb-in">USB AUDIO IN (ALSA)</label><input id="set-usb-in" type="text" placeholder="plughw:1,0" /></div>
            <div class="set-row"><label for="set-telnet">TELNET DX CLUSTER</label><input id="set-telnet" type="text" placeholder="dxc.nc7j.com:7373" /></div>
            <div class="set-row">
              <label for="set-udp-en">UDP BROADCAST (WSJT-X)</label>
              <select id="set-udp-en"><option value="off">OFF</option><option value="on">ON</option></select>
            </div>
            <div class="set-row"><label for="set-udp-dest">UDP DESTINATIONS</label><input id="set-udp-dest" type="text" placeholder="127.0.0.1:2237" /></div>
            <div class="set-row">
              <label for="set-adif-en">ADIF BROADCAST</label>
              <select id="set-adif-en"><option value="off">OFF</option><option value="on">ON</option></select>
            </div>
            <div class="set-row"><label for="set-adif-dest">ADIF DESTINATIONS</label><input id="set-adif-dest" type="text" placeholder="127.0.0.1:2333" /></div>
            <div class="set-row">
              <label for="set-tci">TCI BRIDGE (OPTIONAL)</label>
              <select id="set-tci"><option value="off">OFF</option><option value="on">ON (:50001)</option></select>
            </div>
          </div>
          <div class="digi-controls-row">
            <button id="set-save-hw" class="mini-btn on" type="button">APPLY HW / NET</button>
            <button id="set-vswr-reset" class="mini-btn" type="button">RESET VSWR TRIP</button>
          </div>
        </div>
      </div>
    `;

    this.root.querySelectorAll('[data-set-tab]').forEach((btn) => {
      btn.addEventListener('click', () => {
        this.activeTab = btn.dataset.setTab;
        this.root.querySelectorAll('[data-set-tab]').forEach((b) => b.classList.toggle('on', b === btn));
        this.root.querySelectorAll('[data-set-view]').forEach((v) => {
          v.hidden = v.dataset.setView !== this.activeTab;
        });
        if (this.activeTab === 'DSPEQ') {
          this.client.send('eq.get', {});
          this._renderEqEditor();
        }
      });
    });

    this.root.querySelectorAll('[data-style-opt]').forEach((btn) => {
      btn.addEventListener('click', () => this.onStyleChange(btn.dataset.styleOpt));
    });

    this.root.querySelector('#set-fullscreen-btn').addEventListener('click', () => {
      if (!document.fullscreenElement) {
        document.documentElement.requestFullscreen?.().catch(() => {});
      } else {
        document.exitFullscreen?.().catch(() => {});
      }
    });

    this.root.querySelector('#set-wf-pal').addEventListener('change', (ev) => {
      this.settings.wfPalette = ev.target.value;
      this.onPaletteChange(this.settings.wfPalette);
    });

    this.root.querySelector('#set-rig-profile').addEventListener('change', (ev) => {
      this.onRigProfileChange(ev.target.value);
    });

    /* STATION save */
    this.root.querySelector('#set-save-station').addEventListener('click', () => {
      const payload = {
        mycall: this.root.querySelector('#set-mycall').value.trim().toUpperCase(),
        mygrid: this.root.querySelector('#set-mygrid').value.trim().toUpperCase(),
        xota: this.root.querySelector('#set-xota').value,
        pota_ref: this.root.querySelector('#set-pota').value.trim().toUpperCase(),
        sent_exchange: this.root.querySelector('#set-exch').value.trim().toUpperCase(),
        contest_serial: Number(this.root.querySelector('#set-serial').value) || 0,
        watchdog_ms: Number(this.root.querySelector('#set-wd').value) || 5000,
      };
      const pk = this.root.querySelector('#set-passkey').value.trim();
      if (pk) {
        payload.passkey = pk;
        this.settings.passkey = pk;
        try { localStorage.setItem('sbitx_passkey', pk); } catch (_) {}
      }
      this.settings.daemonUrl = this.root.querySelector('#set-ws-url').value.trim() || this.client.defaultWsUrl();
      try { localStorage.setItem('sbitx_ws_url', this.settings.daemonUrl); } catch (_) {}
      this.client.send('rig.set', payload);
    });

    this.root.querySelector('#set-reconn-btn').addEventListener('click', () => {
      this.settings.daemonUrl = this.root.querySelector('#set-ws-url').value.trim() || this.client.defaultWsUrl();
      this.onReconnect(this.settings.daemonUrl);
    });

    /* EQ tab controls */
    this.root.querySelector('#eq-tab-tx').addEventListener('click', () => {
      this.eqMode = 'tx';
      this._renderEqEditor();
    });
    this.root.querySelector('#eq-tab-rx').addEventListener('click', () => {
      this.eqMode = 'rx';
      this._renderEqEditor();
    });
    this.root.querySelector('#eq-enable-btn').addEventListener('click', () => {
      if (this.eqMode === 'tx') {
        const next = !this.eqState.tx_enabled;
        this.eqState.tx_enabled = next;
        this.client.send('rig.set', { tx_eq: next });
      } else {
        const next = !this.eqState.rx_enabled;
        this.eqState.rx_enabled = next;
        this.client.send('rig.set', { rx_eq: next });
      }
      this._renderEqEditor();
    });
    this.root.querySelector('#eq-flat-btn').addEventListener('click', () => {
      const bands = this.eqMode === 'rx' ? this.eqState.rx : this.eqState.tx;
      bands.forEach((b, i) => {
        b.gain = 0;
        this.client.send('eq.set', { which: this.eqMode, band: i, freq: b.freq, gain: 0, bw: b.bw });
      });
      this._renderEqEditor();
    });

    /* DSP / CW save */
    this.root.querySelector('#set-save-dsp').addEventListener('click', () => {
      this.client.send('rig.set', {
        notch_bw_hz: Number(this.root.querySelector('#set-notch-bw').value) || 100,
        apf_gain_db: Number(this.root.querySelector('#set-apf-gain').value) || 6,
        apf_width_hz: Number(this.root.querySelector('#set-apf-width').value) || 60,
        dsp_threshold: Number(this.root.querySelector('#set-dsp-th').value) || 50,
        dsp_interval: Number(this.root.querySelector('#set-dsp-iv').value) || 50,
        cw_input: this.root.querySelector('#set-cw-input').value,
        cw_delay_ms: Number(this.root.querySelector('#set-cw-delay').value) || 300,
        zero_sens: Number(this.root.querySelector('#set-zero-sens').value) || 5,
        bfo_offset_hz: Number(this.root.querySelector('#set-bfo-ofs').value) || 0,
      });
    });

    /* FTX save */
    this.root.querySelector('#set-save-ftx').addEventListener('click', () => {
      this.client.send('rig.set', {
        ftx_repeat: Number(this.root.querySelector('#set-ftx-rep').value) || 3,
        ftx_cq: this.root.querySelector('#set-ftx-cq').value,
        ftx_auto_freq: this.root.querySelector('#set-ftx-af').value === 'on',
        ftx_queue_max: Number(this.root.querySelector('#set-ftx-qmax').value) || 8,
        ftx_queue_full: this.root.querySelector('#set-ftx-qfull').value,
        ftx_click_behavior: this.root.querySelector('#set-ftx-clk').value,
        recent_qso_age: Number(this.root.querySelector('#set-recent-age').value) || 24,
      });
    });

    /* PAN / WF apply & snap */
    this.root.querySelector('#set-apply-pan').addEventListener('click', () => {
      this.onPanOptsChange({
        wfMin: Number(this.root.querySelector('#set-wf-min').value) || -118,
        wfMax: Number(this.root.querySelector('#set-wf-max').value) || -38,
        wfSpeed: Number(this.root.querySelector('#set-wf-spd').value) || 1,
        panDir: this.root.querySelector('#set-pan-dir').value,
        scopeAvg: Number(this.root.querySelector('#set-scope-avg').value) || 0.5,
        autoScope: this.root.querySelector('#set-auto-scope').value === 'on',
        wfCall: this.root.querySelector('#set-wf-call').value === 'on',
      });
    });
    this.root.querySelector('#set-snap-pan').addEventListener('click', () => this.onSnapPan());

    /* HW / NET save */
    this.root.querySelector('#set-save-hw').addEventListener('click', () => {
      this.client.send('rig.set', {
        max_vswr: Number(this.root.querySelector('#set-max-vswr').value) || 3.0,
        vswr_on: this.root.querySelector('#set-vswr-on').value === 'on',
        tune_power: Number(this.root.querySelector('#set-tn-pwr').value) || 30,
        tune_duration_s: Number(this.root.querySelector('#set-tn-dur').value) || 5,
        warn_voltage: Number(this.root.querySelector('#set-warn-v').value) || 11.5,
        crit_voltage: Number(this.root.querySelector('#set-crit-v').value) || 10.8,
        usb_audio_out: this.root.querySelector('#set-usb-out').value.trim(),
        usb_audio_in: this.root.querySelector('#set-usb-in').value.trim(),
        telnet_url: this.root.querySelector('#set-telnet').value.trim(),
        udp_enable: this.root.querySelector('#set-udp-en').value === 'on',
        udp_destinations: this.root.querySelector('#set-udp-dest').value.trim(),
        adif_enable: this.root.querySelector('#set-adif-en').value === 'on',
        adif_destinations: this.root.querySelector('#set-adif-dest').value.trim(),
      });
    });
    this.root.querySelector('#set-vswr-reset').addEventListener('click', () => {
      this.client.send('rig.set', { vswr_reset: true });
    });

    this._renderEqEditor();
  }

  _renderEqEditor() {
    const isRx = this.eqMode === 'rx';
    this.root.querySelector('#eq-tab-tx')?.classList.toggle('on', !isRx);
    this.root.querySelector('#eq-tab-rx')?.classList.toggle('on', isRx);
    const enBtn = this.root.querySelector('#eq-enable-btn');
    const en = isRx ? this.eqState.rx_enabled : this.eqState.tx_enabled;
    if (enBtn) {
      enBtn.textContent = `${isRx ? 'RX' : 'TX'} EQ: ${en ? 'ON' : 'OFF'}`;
      enBtn.classList.toggle('on', en);
    }

    const grid = this.root.querySelector('#eq-bands-grid');
    if (!grid) return;
    const bands = isRx ? this.eqState.rx : this.eqState.tx;
    grid.innerHTML = bands.map((b, i) => `
      <div class="eq-band-col" data-eq-band="${i}">
        <div class="eq-band-hdr">B${i + 1} · <span class="eq-g-val">${b.gain > 0 ? '+' : ''}${Number(b.gain).toFixed(0)} dB</span></div>
        <input type="range" class="eq-gain-slider" min="-16" max="16" step="1" value="${b.gain}" aria-label="Band ${i + 1} Gain" />
        <div class="eq-band-sub">
          <input type="number" class="eq-freq-in" min="40" max="4000" step="10" value="${Math.round(b.freq)}" title="Frequency Hz" />
          <input type="number" class="eq-bw-in" min="0.5" max="10" step="0.5" value="${Number(b.bw).toFixed(1)}" title="Bandwidth Q" />
        </div>
      </div>
    `).join('');

    grid.querySelectorAll('.eq-band-col').forEach((col) => {
      const idx = Number(col.dataset.eqBand);
      const sendBand = () => {
        const freq = Number(col.querySelector('.eq-freq-in').value) || bands[idx].freq;
        const gain = Number(col.querySelector('.eq-gain-slider').value);
        const bw = Number(col.querySelector('.eq-bw-in').value) || 1.0;
        bands[idx] = { freq, gain, bw };
        col.querySelector('.eq-g-val').textContent = `${gain > 0 ? '+' : ''}${gain} dB`;
        this.client.send('eq.set', { which: this.eqMode, band: idx, freq, gain, bw });
      };
      col.querySelector('.eq-gain-slider').addEventListener('input', sendBand);
      col.querySelector('.eq-freq-in').addEventListener('change', sendBand);
      col.querySelector('.eq-bw-in').addEventListener('change', sendBand);
    });
  }

  render(state) {
    this.root.querySelectorAll('[data-style-opt]').forEach((btn) => {
      btn.classList.toggle('on', btn.dataset.styleOpt === this.settings.style);
    });
    const setVal = (sel, v) => {
      const el = this.root.querySelector(sel);
      if (el && document.activeElement !== el && v !== undefined && v !== null) el.value = v;
    };
    setVal('#set-mycall', state.mycall);
    setVal('#set-mygrid', state.mygrid);
    setVal('#set-xota', state.xota || 'OFF');
    setVal('#set-pota', state.pota_ref);
    setVal('#set-exch', state.sent_exchange);
    setVal('#set-serial', state.contest_serial ?? 1);
    setVal('#set-wd', state.watchdog_ms);
    setVal('#set-ws-url', this.settings.daemonUrl);

    setVal('#set-notch-bw', state.notch_bw_hz ?? 100);
    setVal('#set-apf-gain', state.apf_gain_db ?? 6);
    setVal('#set-apf-width', state.apf_width_hz ?? 60);
    setVal('#set-dsp-th', state.dsp_threshold ?? 50);
    setVal('#set-dsp-iv', state.dsp_interval ?? 50);
    setVal('#set-cw-input', state.cw_input || 'STRAIGHT');
    setVal('#set-cw-delay', state.cw_delay_ms ?? 300);
    setVal('#set-zero-sens', state.zero_sens ?? 5);
    setVal('#set-bfo-ofs', state.bfo_offset_hz ?? 0);

    setVal('#set-ftx-rep', state.ftx_repeat ?? 3);
    setVal('#set-ftx-cq', state.ftx_cq || 'CQ');
    setVal('#set-ftx-af', state.ftx_auto_freq ? 'on' : 'off');
    setVal('#set-ftx-qmax', state.ftx_queue_max ?? 8);
    setVal('#set-ftx-qfull', state.ftx_queue_full || 'REJECT');
    setVal('#set-ftx-clk', state.ftx_click_behavior || 'ENQUEUE');
    setVal('#set-recent-age', state.recent_qso_age ?? 24);

    setVal('#set-max-vswr', state.max_vswr ?? 3.0);
    setVal('#set-vswr-on', state.vswr_on === false ? 'off' : 'on');
    setVal('#set-tn-pwr', state.tune_power ?? 30);
    setVal('#set-tn-dur', state.tune_duration_s ?? 5);
    setVal('#set-warn-v', state.warn_voltage ?? 11.5);
    setVal('#set-crit-v', state.crit_voltage ?? 10.8);
    setVal('#set-usb-out', state.usb_audio_out || '');
    setVal('#set-usb-in', state.usb_audio_in || '');
    setVal('#set-telnet', state.telnet_url || '');
    setVal('#set-udp-en', state.udp_enable ? 'on' : 'off');
    setVal('#set-udp-dest', state.udp_destinations || '');
    setVal('#set-adif-en', state.adif_enable ? 'on' : 'off');
    setVal('#set-adif-dest', state.adif_destinations || '');

    this.eqState.tx_enabled = Boolean(state.tx_eq);
    this.eqState.rx_enabled = Boolean(state.rx_eq);
    const enBtn = this.root.querySelector('#eq-enable-btn');
    if (enBtn) {
      const isRx = this.eqMode === 'rx';
      const en = isRx ? this.eqState.rx_enabled : this.eqState.tx_enabled;
      enBtn.textContent = `${isRx ? 'RX' : 'TX'} EQ: ${en ? 'ON' : 'OFF'}`;
      enBtn.classList.toggle('on', en);
    }
  }
}
