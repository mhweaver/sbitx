/* Top Transceiver Cluster component: VFO A/B readout + wheel/drag tuning,
 * status flags, connection badge, TUNE/TX buttons, and PTT watchdog countdown.
 */

import { formatFreqHz } from '../state.js';

export class TopBarComponent {
  constructor({ client, getState }) {
    this.client = client;
    this.getState = getState;
    this._bind();
    this._startWatchdogTick();
  }

  _bind() {
    const vfoA = document.getElementById('vfo-a');
    vfoA.addEventListener('wheel', (ev) => {
      ev.preventDefault();
      const s = this.getState();
      const dir = ev.deltaY < 0 ? 1 : -1;
      const step = s.step_hz || 100;
      this.client.send('rig.set', { freq_hz: Math.max(500000, s.freq_hz + dir * step) });
    }, { passive: false });

    let dragStartX = null;
    let dragStartFreq = 0;
    vfoA.addEventListener('pointerdown', (ev) => {
      dragStartX = ev.clientX;
      dragStartFreq = this.getState().freq_hz;
      vfoA.setPointerCapture(ev.pointerId);
    });
    vfoA.addEventListener('pointermove', (ev) => {
      if (dragStartX === null) return;
      const s = this.getState();
      const steps = Math.trunc((ev.clientX - dragStartX) / 10);
      if (steps !== 0) {
        const nextF = Math.max(500000, dragStartFreq + steps * (s.step_hz || 100));
        if (nextF !== s.freq_hz) {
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
      const s = this.getState();
      if (s.tx) this.client.releasePtt();
      else this.client.acquirePtt('tune', s.watchdog_ms || 5000);
    });

    document.getElementById('btn-tx').addEventListener('click', () => {
      const s = this.getState();
      if (s.tx) this.client.releasePtt();
      else this.client.acquirePtt('tx', s.watchdog_ms || 5000);
    });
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
    const isB = state.vfo_active === 'B';
    const primaryF = isB ? state.vfo_b_hz : state.vfo_a_hz;
    const secondaryF = isB ? state.vfo_a_hz : state.vfo_b_hz;
    const secondaryM = isB ? state.vfo_a_mode : state.vfo_b_mode;

    document.getElementById('vfo-a-digits').textContent = formatFreqHz(primaryF);
    document.getElementById('vfo-b-digits').textContent = formatFreqHz(secondaryF);
    document.getElementById('vfo-b-mode').textContent = secondaryM;
    document.getElementById('station-badge').textContent =
      `${state.mycall}${state.pota_ref ? ' · ' + state.pota_ref : ''} · ${rigId.toUpperCase()}`;

    document.getElementById('flag-band').textContent = state.band;
    document.getElementById('flag-mode').textContent = state.mode;
    const ritFlag = document.getElementById('flag-rit');
    ritFlag.classList.toggle('on', Boolean(state.rit_on));
    ritFlag.textContent = state.rit_on ? `RIT ${state.rit_hz >= 0 ? '+' : ''}${state.rit_hz}` : 'RIT';
    document.getElementById('flag-split').classList.toggle('on', Boolean(state.split));

    document.getElementById('btn-tx').classList.toggle('active', Boolean(state.tx && !state.tune));
    document.getElementById('btn-tune').classList.toggle('active', Boolean(state.tx && state.tune));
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
