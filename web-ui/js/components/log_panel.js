/* LOG panel component: manual QSO entry bar (CALL/SENT/RCVD/GRID/EXCH/SAVE/WIPE/QRZ),
 * SQLite QSO log table with delete, search filter, and ADIF export.
 */

export class LogPanelComponent {
  constructor({ root, client, getState }) {
    this.root = root;
    this.client = client;
    this.getState = getState || (() => ({ freq_hz: 14074000, mode: 'FT8' }));
    this.rows = [];
    this._build();
  }

  _build() {
    this.root.innerHTML = `
      <div class="pane-pad log-pane">
        <div class="log-entry-bar">
          <input id="log-in-call" type="text" placeholder="CALL" maxlength="16" class="log-in-sm" />
          <input id="log-in-sent" type="text" placeholder="SENT" value="59" maxlength="6" class="log-in-xs" />
          <input id="log-in-rcvd" type="text" placeholder="RCVD" value="59" maxlength="6" class="log-in-xs" />
          <input id="log-in-grid" type="text" placeholder="GRID/EXCH" maxlength="16" class="log-in-sm" />
          <input id="log-in-comm" type="text" placeholder="Comments" maxlength="64" class="log-in-grow" />
          <button id="log-save-btn" class="mini-btn on" type="button">SAVE</button>
          <button id="log-wipe-btn" class="mini-btn" type="button">WIPE</button>
          <button id="log-qrz-btn" class="mini-btn" type="button" title="Lookup callsign on QRZ.com">QRZ</button>
        </div>
        <div class="digi-controls-row">
          <input id="log-search" type="text" placeholder="Filter callsign..." class="log-search-input" />
          <button id="log-refresh-btn" class="mini-btn" type="button">REFRESH</button>
          <a id="log-adif-link" class="mini-btn" href="/api/v1/adif" download="sbitx_log.adi" style="text-decoration:none;">ADIF EXPORT</a>
        </div>
        <div class="log-table-wrap">
          <table class="hw-table">
            <thead><tr><th>DATE</th><th>UTC</th><th>FREQ</th><th>MODE</th><th>CALL</th><th>SENT</th><th>RCVD</th><th>GRID</th><th></th></tr></thead>
            <tbody id="log-tbody"></tbody>
          </table>
        </div>
      </div>
    `;
    const query = () => {
      const s = this.root.querySelector('#log-search').value.trim().toUpperCase();
      this.client.send('log.query', { search: s, limit: 50 });
    };
    this.root.querySelector('#log-refresh-btn').addEventListener('click', query);
    this.root.querySelector('#log-search').addEventListener('input', query);

    this.root.querySelector('#log-save-btn').addEventListener('click', () => {
      const call = this.root.querySelector('#log-in-call').value.trim().toUpperCase();
      if (!call) return;
      const st = this.getState();
      this.client.send('log.add', {
        call,
        rst_sent: this.root.querySelector('#log-in-sent').value.trim() || '59',
        rst_rcvd: this.root.querySelector('#log-in-rcvd').value.trim() || '59',
        grid: this.root.querySelector('#log-in-grid').value.trim().toUpperCase(),
        comments: this.root.querySelector('#log-in-comm').value.trim(),
        freq_hz: st.freq_hz,
        mode: st.mode,
      });
      this.root.querySelector('#log-in-call').value = '';
      this.root.querySelector('#log-in-grid').value = '';
      this.root.querySelector('#log-in-comm').value = '';
    });

    this.root.querySelector('#log-wipe-btn').addEventListener('click', () => {
      this.root.querySelector('#log-in-call').value = '';
      this.root.querySelector('#log-in-grid').value = '';
      this.root.querySelector('#log-in-comm').value = '';
    });

    this.root.querySelector('#log-qrz-btn').addEventListener('click', () => {
      const call = this.root.querySelector('#log-in-call').value.trim().toUpperCase();
      if (call) window.open(`https://www.qrz.com/db/${encodeURIComponent(call)}`, '_blank', 'noopener');
    });
  }

  setRows(rows) {
    this.rows = Array.isArray(rows) ? rows : [];
    this.render();
  }

  render() {
    const tbody = this.root.querySelector('#log-tbody');
    tbody.innerHTML = '';
    if (this.rows.length === 0) {
      tbody.innerHTML = '<tr><td colspan="9" style="color:var(--text-muted)">No logged QSOs yet. Enter a callsign above or log from DIGI.</td></tr>';
      return;
    }
    for (const r of this.rows) {
      const tr = document.createElement('tr');
      tr.innerHTML = `<td>${r.date}</td><td>${r.time}</td><td>${r.freq_khz}</td><td>${r.mode}</td><td><strong>${r.call}</strong></td><td>${r.rst_sent}</td><td>${r.rst_rcvd}</td><td>${r.grid}</td><td><button type="button" class="tab-act close log-del-btn" title="Delete QSO">×</button></td>`;
      tr.querySelector('.log-del-btn').addEventListener('click', () => {
        if (r.id) this.client.send('log.delete', { id: r.id });
      });
      tbody.appendChild(tr);
    }
  }
}
