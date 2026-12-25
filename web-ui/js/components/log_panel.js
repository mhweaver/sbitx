/* LOG panel component: SQLite QSO log table, search filter, and ADIF export. */

export class LogPanelComponent {
  constructor({ root, client }) {
    this.root = root;
    this.client = client;
    this.rows = [];
    this._build();
  }

  _build() {
    this.root.innerHTML = `
      <div class="pane-pad">
        <div class="digi-controls-row">
          <input id="log-search" type="text" placeholder="Filter callsign..." class="log-search-input" />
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
      const s = this.root.querySelector('#log-search').value.trim().toUpperCase();
      this.client.send('log.query', { search: s, limit: 50 });
    };
    this.root.querySelector('#log-refresh-btn').addEventListener('click', query);
    this.root.querySelector('#log-search').addEventListener('input', query);
  }

  setRows(rows) {
    this.rows = Array.isArray(rows) ? rows : [];
    this.render();
  }

  render() {
    const tbody = this.root.querySelector('#log-tbody');
    tbody.innerHTML = '';
    if (this.rows.length === 0) {
      tbody.innerHTML = '<tr><td colspan="8" style="color:var(--text-muted)">No logged QSOs yet. Log a contact from DIGI to populate.</td></tr>';
      return;
    }
    for (const r of this.rows) {
      const tr = document.createElement('tr');
      tr.innerHTML = `<td>${r.date}</td><td>${r.time}</td><td>${r.freq_khz}</td><td>${r.mode}</td><td><strong>${r.call}</strong></td><td>${r.rst_sent}</td><td>${r.rst_rcvd}</td><td>${r.grid}</td>`;
      tbody.appendChild(tr);
    }
  }
}
