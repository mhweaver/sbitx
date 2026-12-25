/* CMD panel component: daemon command terminal and PTT watchdog telemetry bar. */

export class CmdPanelComponent {
  constructor({ root, client, getState }) {
    this.root = root;
    this.client = client;
    this.getState = getState;
    this.lines = ['Unified RF Console ready. Type \\help for commands.'];
    this.watchdogTrips = 0;
    this.watchdogLastReason = 'none';
    this._build();
  }

  _build() {
    this.root.innerHTML = `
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
    this.root.querySelector('#cmd-form').addEventListener('submit', (ev) => {
      ev.preventDefault();
      const inp = this.root.querySelector('#cmd-input');
      const cmd = inp.value.trim();
      if (!cmd) return;
      this.appendLine(`> ${cmd}`);
      this.client.send('cmd.exec', { command: cmd });
      inp.value = '';
    });
    this.render();
  }

  appendLine(line) {
    this.lines.push(line);
    if (this.lines.length > 120) this.lines.shift();
    this.render();
  }

  recordWatchdogTrip(reason) {
    this.watchdogTrips++;
    this.watchdogLastReason = reason || 'timeout';
    this.render();
  }

  render() {
    const s = this.getState();
    const out = this.root.querySelector('#cmd-output');
    out.textContent = this.lines.join('\n');
    out.scrollTop = out.scrollHeight;
    this.root.querySelector('#wd-status-bar').innerHTML =
      `<span>PTT WATCHDOG: ${s.tx ? 'ACTIVE TX' : 'ARMED'} (${s.watchdog_ms} ms)</span>` +
      `<span>TRIPS: ${this.watchdogTrips} (last: ${this.watchdogLastReason})</span>`;
  }
}
