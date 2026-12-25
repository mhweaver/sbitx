/* DIGI panel component: FT8/FT4 ftx-queue + semantic decode stream + SSTV + Net VoIP. */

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
      selected: { call: '', grid: '', sent: '', rcvd: '', tone_hz: 1500 },
      queue: [],
      decodes: [],
    };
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

  _build() {
    this.root.innerHTML = `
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

    this.root.querySelectorAll('[data-digi-sub]').forEach((btn) => {
      btn.addEventListener('click', () => {
        this.digi.submode = btn.dataset.digiSub;
        this.root.querySelectorAll('[data-digi-sub]').forEach((b) => b.classList.toggle('on', b === btn));
        this.render();
      });
    });

    const syncSelected = () => {
      const payload = {
        call: this.root.querySelector('#digi-call').value.trim().toUpperCase(),
        grid: this.root.querySelector('#digi-grid').value.trim().toUpperCase(),
        sent: this.root.querySelector('#digi-sent').value.trim(),
        rcvd: this.root.querySelector('#digi-rcvd').value.trim(),
        tone_hz: Number(this.root.querySelector('#digi-tone').value) || 1500,
      };
      this.digi.selected = payload;
      this.client.send('digi.select_update', payload);
    };
    ['#digi-call', '#digi-grid', '#digi-sent', '#digi-rcvd', '#digi-tone'].forEach((sel) => {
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

    this.root.querySelector('#digi-log-btn').addEventListener('click', () => {
      this.client.send('digi.log_qso', {});
      this.client.send('log.query', { limit: 50 });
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
      this.client.send('digi.send_free_text', {
        text: txt,
        tone_hz: Number(this.root.querySelector('#digi-tone').value) || 1500,
      });
      inp.value = '';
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
    setIfIdle('#digi-tone', this.digi.selected.tone_hz || s.tx_pitch_hz || 1500);

    this.root.querySelector('#digi-eo-btn').textContent = this.digi.even_odd;
    this.root.querySelector('#digi-auto-btn').textContent = `AUTO: ${this.digi.auto_mode}`;

    const qBar = this.root.querySelector('#digi-queue-bar');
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
