/* DIGI & CW/MACRO panel component:
 * - FT8/FT4 ftx-queue + semantic decode stream + QSO fields (CALL/GRID/SENT/RCVD/EXCH/NR/QRZ)
 * - CW / MACROS submode with full F1-F12 programmable macro bar, .mc profile loader & inline editor
 * - SSTV & NET VoIP submodes + emergency ESC/ABORT TX button
 */

const DEFAULT_MACROS = [
  { key: 'F1',  label: 'CQ',    text: 'CQ CQ DE {MYCALL} {MYCALL} K' },
  { key: 'F2',  label: 'RST',   text: '! DE {MYCALL} UR RST {SENTRST} {SENTRST} KN' },
  { key: 'F3',  label: 'END',   text: '! DE {MYCALL} TNX FER QSO 73 SK' },
  { key: 'F4',  label: 'CALL',  text: '{MYCALL}' },
  { key: 'F5',  label: 'QRZ',   text: 'QRZ?' },
  { key: 'F6',  label: 'POTA',  text: 'CQ POTA DE {MYCALL} {MYCALL} K' },
  { key: 'F7',  label: 'EXCH',  text: '! DE {MYCALL} {SENTRST} {EXCH} K' },
  { key: 'F8',  label: 'AGN?',  text: 'AGN?' },
  { key: 'F9',  label: 'RR73',  text: '! {MYCALL} RR73' },
  { key: 'F10', label: '73',    text: '! {MYCALL} 73' },
  { key: 'F11', label: 'RIG',   text: 'RIG SBITX 25W ANT DIPOLE' },
  { key: 'F12', label: 'TEST',  text: 'VVV DE {MYCALL}' },
];

export class DigiPanelComponent {
  constructor({ root, client, getState }) {
    this.root = root;
    this.client = client;
    this.getState = getState;
    this.digi = {
      submode: 'FT8',
      auto_mode: 'ANS',
      even_odd: 'EVEN',
      tx_text: '',
      selected: { call: '', grid: '', sent: '', rcvd: '', exch: '', tone_hz: 1500 },
      queue: [],
      decodes: [],
    };
    this.macroFiles = ['CW1.mc', 'FT8.mc', 'POTA.mc', 'SOTA.mc', 'RUN.mc', 'SP.mc', 'IOTA.mc', 'CQWWRUN.mc'];
    this.activeMacroFile = 'CW1.mc';
    this.macros = DEFAULT_MACROS.map((m) => ({ ...m }));
    this.macroEditorOpen = false;
    this._build();
  }

  getSubmode() {
    return this.digi.submode;
  }

  pushDecode(payload) {
    this.digi.decodes.push(payload);
    if (this.digi.decodes.length > 100) this.digi.decodes.shift();
    this.render();
  }

  updateQueue(payload) {
    this.digi.auto_mode = payload.auto_mode || this.digi.auto_mode;
    this.digi.even_odd = payload.even_odd || this.digi.even_odd;
    this.digi.tx_text = payload.tx_text || '';
    if (payload.selected) this.digi.selected = { ...this.digi.selected, ...payload.selected };
    this.digi.queue = Array.isArray(payload.queue) ? payload.queue : [];
    this.render();
  }

  setMacroList(files) {
    if (Array.isArray(files) && files.length > 0) {
      this.macroFiles = files.sort();
      this._renderMacroSelect();
    }
  }

  setMacroData(file, macros) {
    if (file) this.activeMacroFile = file;
    if (Array.isArray(macros) && macros.length > 0) {
      this.macros = macros.map((m, i) => ({
        key: m.key || `F${i + 1}`,
        label: m.label || '',
        text: m.text || '',
      }));
    }
    this._renderMacroSelect();
    this._renderMacroBar();
    this._renderMacroEditor();
  }

  _expandMacroText(raw) {
    const s = this.getState();
    const mycall = (s.mycall || 'N0CALL').toUpperCase();
    const grid4 = (s.mygrid || 'DN70').slice(0, 4).toUpperCase();
    const other = (this.digi.selected.call || '').toUpperCase();
    const sent = this.digi.selected.sent || '599';
    const sentCut = sent.replace(/9/g, 'N');
    const exch = s.sent_exchange || grid4;
    const ser = String(s.contest_serial || 1).padStart(3, '0');
    return String(raw || '')
      .replace(/\{MYCALL\}/gi, mycall)
      .replace(/\{GRIDSQUARE\}/gi, grid4)
      .replace(/\{SENTRSTCUT\}/gi, sentCut)
      .replace(/\{SENTRST\}/gi, sent)
      .replace(/\{EXCH\}/gi, exch)
      .replace(/\*/g, mycall)
      .replace(/!/g, other || 'CQ')
      .replace(/#/g, ser)
      .trim();
  }

  _fireMacro(macro) {
    const expanded = this._expandMacroText(macro.text);
    if (!expanded) return;
    const s = this.getState();
    const mode = String(s.mode || '').toUpperCase();
    if (this.digi.submode === 'CW' || mode === 'CW' || mode === 'CWR') {
      this.client.send('cw.send', { text: expanded + ' ' });
    } else if (/^CQ\b/i.test(expanded)) {
      this.client.send('digi.request_cq', { text: expanded });
    } else {
      this.client.send('digi.send_free_text', {
        text: expanded,
        tone_hz: this.digi.selected.tone_hz || s.tx_pitch_hz || 1500,
      });
    }
  }

  _build() {
    this.root.innerHTML = `
      <div class="digi-wrap">
        <div class="digi-subbar">
          <button class="mini-btn on" type="button" data-digi-sub="FT8">FT8/FT4</button>
          <button class="mini-btn" type="button" data-digi-sub="CW">CW/MACRO</button>
          <button class="mini-btn" type="button" data-digi-sub="SSTV">SSTV</button>
          <button class="mini-btn" type="button" data-digi-sub="VOIP">VoIP</button>
          <span style="flex:1"></span>
          <button id="digi-eo-btn" class="mini-btn on" type="button">EVEN</button>
          <button id="digi-auto-btn" class="mini-btn on" type="button">AUTO: ANS</button>
          <button id="digi-qrz-btn" class="mini-btn" type="button" title="QRZ.com Callsign Lookup">QRZ</button>
          <button id="digi-log-btn" class="mini-btn" type="button">SAVE</button>
          <button id="digi-esc-btn" class="mini-btn danger-btn" type="button" title="Abort TX immediately (ESC)">ESC</button>
        </div>
        <div class="digi-fields-row">
          <div class="digi-field"><label for="digi-call">CALL</label><input id="digi-call" type="text" maxlength="14" /></div>
          <div class="digi-field"><label for="digi-grid">GRID</label><input id="digi-grid" type="text" maxlength="8" /></div>
          <div class="digi-field"><label for="digi-sent">SENT</label><input id="digi-sent" type="text" maxlength="6" /></div>
          <div class="digi-field"><label for="digi-rcvd">RCVD</label><input id="digi-rcvd" type="text" maxlength="6" /></div>
          <div class="digi-field"><label for="digi-exch">EXCH</label><input id="digi-exch" type="text" maxlength="12" /></div>
          <div class="digi-field"><label for="digi-tone">TONE</label><input id="digi-tone" type="number" min="200" max="3000" step="10" value="1500" /></div>
        </div>
        <div id="digi-queue-bar" class="digi-queue-bar">QUEUE (0): idle</div>
        <div id="digi-macro-toolbar" class="digi-controls-row" hidden>
          <select id="digi-macro-file" class="mini-select" aria-label="Macro Profile"></select>
          <button id="digi-macro-edit-btn" class="mini-btn" type="button">EDIT MACROS</button>
          <span id="digi-cw-hint" style="font-size:10px;color:var(--text-muted);margin-left:auto;">F1–F12 click to transmit</span>
        </div>
        <div id="digi-macro-editor" class="macro-editor" hidden></div>
        <div id="digi-macro-bar" class="macro-bar" hidden></div>
        <div id="digi-stream" class="digi-stream" aria-label="Digital Decode Stream"></div>
        <div class="digi-controls-row">
          <button class="mini-btn" type="button" data-macro="CQ">CQ</button>
          <button class="mini-btn" type="button" data-macro="CQPOTA">CQ POTA</button>
          <button class="mini-btn" type="button" data-macro="RR73">RR73</button>
          <button class="mini-btn" type="button" data-macro="73">73</button>
          <button class="mini-btn" type="button" data-macro="WIPE">WIPE</button>
          <button id="digi-qclear-btn" class="mini-btn" type="button">CLR Q</button>
          <button id="digi-macro-toggle-btn" class="mini-btn" type="button" title="Toggle F1-F12 Macro Bar">F1–F12</button>
        </div>
        <form id="digi-tx-form" class="digi-tx-row">
          <input id="digi-free-text" type="text" placeholder="TX text (FT8 free-text or CW message)..." />
          <button class="mini-btn on" type="submit">SEND TX</button>
        </form>
      </div>
    `;

    this.macrosVisible = false;

    this.root.querySelectorAll('[data-digi-sub]').forEach((btn) => {
      btn.addEventListener('click', () => {
        this.digi.submode = btn.dataset.digiSub;
        this.root.querySelectorAll('[data-digi-sub]').forEach((b) => b.classList.toggle('on', b === btn));
        if (this.digi.submode === 'CW') {
          this.macrosVisible = true;
          this.client.send('macro.list', {});
          this.client.send('macro.load', { file: this.activeMacroFile });
        }
        this.render();
      });
    });

    this.root.querySelector('#digi-macro-toggle-btn').addEventListener('click', () => {
      this.macrosVisible = !this.macrosVisible;
      if (this.macrosVisible) {
        this.client.send('macro.list', {});
        this.client.send('macro.load', { file: this.activeMacroFile });
      }
      this.render();
    });

    this.root.querySelector('#digi-macro-file').addEventListener('change', (ev) => {
      this.activeMacroFile = ev.target.value;
      this.client.send('macro.load', { file: this.activeMacroFile });
    });

    this.root.querySelector('#digi-macro-edit-btn').addEventListener('click', () => {
      this.macroEditorOpen = !this.macroEditorOpen;
      this._renderMacroEditor();
    });

    const syncSelected = () => {
      const payload = {
        call: this.root.querySelector('#digi-call').value.trim().toUpperCase(),
        grid: this.root.querySelector('#digi-grid').value.trim().toUpperCase(),
        sent: this.root.querySelector('#digi-sent').value.trim(),
        rcvd: this.root.querySelector('#digi-rcvd').value.trim(),
        exch: this.root.querySelector('#digi-exch').value.trim().toUpperCase(),
        tone_hz: Number(this.root.querySelector('#digi-tone').value) || 1500,
      };
      this.digi.selected = payload;
      this.client.send('digi.select_update', payload);
    };
    ['#digi-call', '#digi-grid', '#digi-sent', '#digi-rcvd', '#digi-exch', '#digi-tone'].forEach((sel) => {
      this.root.querySelector(sel).addEventListener('change', syncSelected);
    });

    this.root.querySelector('#digi-eo-btn').addEventListener('click', () => {
      this.digi.even_odd = this.digi.even_odd === 'EVEN' ? 'ODD' : 'EVEN';
      this.client.send('digi.select_update', { even_odd: this.digi.even_odd });
      this.render();
    });

    this.root.querySelector('#digi-auto-btn').addEventListener('click', () => {
      const modes = ['OFF', 'ANS', 'CQRESP'];
      const next = modes[(modes.indexOf(this.digi.auto_mode) + 1) % modes.length];
      this.digi.auto_mode = next;
      this.client.send('digi.select_update', { auto_mode: next });
      this.render();
    });

    this.root.querySelector('#digi-qrz-btn').addEventListener('click', () => {
      const call = this.root.querySelector('#digi-call').value.trim().toUpperCase();
      if (call) window.open(`https://www.qrz.com/db/${encodeURIComponent(call)}`, '_blank', 'noopener');
    });

    this.root.querySelector('#digi-log-btn').addEventListener('click', () => {
      this.client.send('digi.log_qso', {});
      this.client.send('log.query', { limit: 50 });
    });

    this.root.querySelector('#digi-esc-btn').addEventListener('click', () => {
      this.client.send('tx.abort', {});
    });

    this.root.querySelector('#digi-qclear-btn').addEventListener('click', () => {
      this.client.send('digi.queue_clear', {});
    });

    this.root.querySelectorAll('[data-macro]').forEach((btn) => {
      btn.addEventListener('click', () => {
        const s = this.getState();
        const m = btn.dataset.macro;
        const g4 = (s.mygrid || 'DN70').slice(0, 4);
        if (m === 'CQ') {
          this.client.send('digi.request_cq', { text: `CQ ${s.mycall} ${g4}` });
        } else if (m === 'CQPOTA') {
          this.client.send('digi.request_cq', { text: `CQ POTA ${s.mycall} ${g4}` });
        } else if (m === 'WIPE') {
          this.digi.selected = { call: '', grid: '', sent: '', rcvd: '', exch: '', tone_hz: this.digi.selected.tone_hz };
          this.client.send('digi.end_qso', {});
        } else if (this.digi.selected.call) {
          this.client.send('digi.send_free_text', {
            text: `${this.digi.selected.call} ${s.mycall} ${m}`,
            tone_hz: this.digi.selected.tone_hz || 1500,
          });
        }
      });
    });

    this.root.querySelector('#digi-tx-form').addEventListener('submit', (ev) => {
      ev.preventDefault();
      const inp = this.root.querySelector('#digi-free-text');
      const txt = inp.value.trim();
      if (!txt) return;
      const s = this.getState();
      const mode = String(s.mode || '').toUpperCase();
      if (this.digi.submode === 'CW' || mode === 'CW' || mode === 'CWR') {
        this.client.send('cw.send', { text: txt + ' ' });
      } else {
        this.client.send('digi.send_free_text', {
          text: txt,
          tone_hz: Number(this.root.querySelector('#digi-tone').value) || 1500,
        });
      }
      inp.value = '';
    });

    this._renderMacroSelect();
    this._renderMacroBar();
  }

  _renderMacroSelect() {
    const sel = this.root.querySelector('#digi-macro-file');
    if (!sel) return;
    sel.innerHTML = this.macroFiles.map((fn) =>
      `<option value="${fn}"${fn === this.activeMacroFile ? ' selected' : ''}>${fn}</option>`
    ).join('');
  }

  _renderMacroBar() {
    const bar = this.root.querySelector('#digi-macro-bar');
    if (!bar) return;
    bar.innerHTML = '';
    for (const m of this.macros) {
      const b = document.createElement('button');
      b.type = 'button';
      b.className = 'mini-btn macro-key-btn';
      b.title = m.text || '(empty)';
      b.textContent = m.label ? `${m.key} ${m.label}` : m.key;
      b.disabled = !m.text;
      b.addEventListener('click', () => this._fireMacro(m));
      bar.appendChild(b);
    }
  }

  _renderMacroEditor() {
    const ed = this.root.querySelector('#digi-macro-editor');
    if (!ed) return;
    ed.hidden = !this.macroEditorOpen;
    if (!this.macroEditorOpen) { ed.innerHTML = ''; return; }
    const rows = this.macros.map((m, i) => `
      <div class="macro-ed-row">
        <span class="macro-ed-key">${m.key}</span>
        <input type="text" class="macro-ed-lbl" data-mi="${i}" value="${m.label.replace(/"/g, '&quot;')}" placeholder="Label" />
        <input type="text" class="macro-ed-txt" data-mi="${i}" value="${m.text.replace(/"/g, '&quot;')}" placeholder="Macro text (* = MYCALL, ! = CALL)" />
      </div>
    `).join('');
    ed.innerHTML = `
      <div class="macro-ed-list">${rows}</div>
      <div class="digi-controls-row">
        <button id="macro-ed-save" class="mini-btn on" type="button">SAVE ${this.activeMacroFile}</button>
        <button id="macro-ed-close" class="mini-btn" type="button">CLOSE</button>
      </div>
    `;
    ed.querySelector('#macro-ed-close').addEventListener('click', () => {
      this.macroEditorOpen = false;
      this._renderMacroEditor();
    });
    ed.querySelector('#macro-ed-save').addEventListener('click', () => {
      const lbls = ed.querySelectorAll('.macro-ed-lbl');
      const txts = ed.querySelectorAll('.macro-ed-txt');
      const lines = ['# Saved by Unified RF Console'];
      this.macros.forEach((m, i) => {
        m.label = lbls[i].value.trim();
        m.text = txts[i].value.trim();
        lines.push(`${m.key} ${m.label},${m.text}`);
      });
      this.client.send('macro.save', { file: this.activeMacroFile, content: lines.join('\n') + '\n' });
      this.macroEditorOpen = false;
      this._renderMacroBar();
      this._renderMacroEditor();
    });
  }

  render() {
    const s = this.getState();
    const setIfIdle = (sel, val) => {
      const el = this.root.querySelector(sel);
      if (el && document.activeElement !== el) el.value = val ?? '';
    };
    setIfIdle('#digi-call', this.digi.selected.call);
    setIfIdle('#digi-grid', this.digi.selected.grid);
    setIfIdle('#digi-sent', this.digi.selected.sent);
    setIfIdle('#digi-rcvd', this.digi.selected.rcvd);
    setIfIdle('#digi-exch', this.digi.selected.exch || s.sent_exchange || '');
    setIfIdle('#digi-tone', this.digi.selected.tone_hz || s.tx_pitch_hz || 1500);

    this.root.querySelector('#digi-eo-btn').textContent = this.digi.even_odd;
    this.root.querySelector('#digi-auto-btn').textContent = `AUTO: ${this.digi.auto_mode}`;

    const showMacros = this.macrosVisible || this.digi.submode === 'CW';
    this.root.querySelector('#digi-macro-toolbar').hidden = !showMacros;
    this.root.querySelector('#digi-macro-bar').hidden = !showMacros;
    this.root.querySelector('#digi-macro-toggle-btn').classList.toggle('on', showMacros);
    if (!showMacros) this.root.querySelector('#digi-macro-editor').hidden = true;

    const qBar = this.root.querySelector('#digi-queue-bar');
    qBar.innerHTML = '';
    const hdr = document.createElement('span');
    hdr.textContent = `FTX QUEUE (${this.digi.queue.length}/${s.ftx_queue_max ?? 8}):`;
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

    const stream = this.root.querySelector('#digi-stream');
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
}
