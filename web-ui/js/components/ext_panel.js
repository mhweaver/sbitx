/* EXT panel component: active rig backend and capability mask inspector. */

export class ExtPanelComponent {
  constructor({ root }) {
    this.root = root;
    this.root.innerHTML = `<div class="pane-pad"><div id="ext-body"></div></div>`;
  }

  render(rigId, capabilities) {
    const el = this.root.querySelector('#ext-body');
    const caps = Array.from(capabilities).sort().join(' · ');
    el.innerHTML = `
      <div class="set-row">
        <label>ACTIVE RIG BACKEND & CAPABILITY MASK</label>
        <div style="font-family:var(--font-mono);font-size:11px;line-height:1.6;">
          <div><strong>RIG:</strong> ${rigId.toUpperCase()}</div>
          <div><strong>MASKED CONTROLS (${capabilities.size}):</strong> ${caps}</div>
          <div><strong>FUTURE BACKENDS:</strong> sbitx_ws (Phase 1B/2), qmx_usb (Phase 3), rtl_sdr / cat_analog</div>
        </div>
      </div>
    `;
  }
}
