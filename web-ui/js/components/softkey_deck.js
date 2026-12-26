/* Declarative Softkey Deck component (MAIN, DSP/CW, ALL).
 * Renders capability-masked flush beveled hardware softkeys and flat inline pickers.
 */

import { TILE_DEFS } from '../state.js';

export class SoftkeyDeckComponent {
  constructor({ root, deckName, client, getState, getCapabilities, getArmedId, getOpenPickerId, onArmFocus, onTogglePicker, onAction }) {
    this.root = root;
    this.deckName = deckName;
    this.client = client;
    this.getState = getState;
    this.getCapabilities = getCapabilities;
    this.getArmedId = getArmedId;
    this.getOpenPickerId = getOpenPickerId;
    this.onArmFocus = onArmFocus;
    this.onTogglePicker = onTogglePicker;
    this.onAction = onAction || (() => {});

    this.root.dataset.deckName = deckName;
    this.root.innerHTML = `
      <div class="deck-wrap">
        <div class="flat-picker" hidden></div>
        <div class="softkey-grid"></div>
      </div>
    `;
  }

  render() {
    const state = this.getState();
    const caps = this.getCapabilities();
    const armedId = this.getArmedId();
    const openPickerId = this.getOpenPickerId();

    const grid = this.root.querySelector('.softkey-grid');
    const picker = this.root.querySelector('.flat-picker');
    grid.innerHTML = '';

    const visibleTiles = TILE_DEFS.filter(
      (t) => t.deck.includes(this.deckName) && caps.has(t.cap)
    );

    for (const tile of visibleTiles) {
      const btn = document.createElement('button');
      btn.type = 'button';
      btn.className = 'bevel-key';
      if (tile.id === 'ESC') btn.classList.add('tx-key');
      btn.dataset.tileId = tile.id;
      const rawVal = tile.get(state);
      const disp = tile.fmt ? tile.fmt(rawVal) : `${rawVal}${tile.unit ? tile.unit : ''}`;
      const isArmed = armedId === tile.id;
      const isActive = (tile.isActive ? tile.isActive(state) : false) || (openPickerId === tile.id);
      if (isActive) btn.classList.add('active');
      if (isArmed) btn.classList.add('armed');

      btn.innerHTML = `
        <span class="key-top">${tile.label}</span>
        <span class="key-val">${disp}</span>
        <span class="key-led"></span>
      `;

      btn.addEventListener('click', () => {
        if (tile.kind === 'FOCUS') {
          this.onTogglePicker(null);
          this.onArmFocus(tile);
        } else if (tile.kind === 'CYCLE') {
          const cur = String(tile.get(this.getState()));
          const idx = tile.options.indexOf(cur);
          const next = tile.options[(idx + 1) % tile.options.length];
          tile.set(next, this.client, this.getState());
        } else if (tile.kind === 'PICKER') {
          this.onTogglePicker(openPickerId === tile.id ? null : tile.id);
        } else if (tile.kind === 'ACTION') {
          this.onAction(tile.action, tile);
        }
      });
      grid.appendChild(btn);
    }

    const pickerTile = visibleTiles.find((t) => t.id === openPickerId && t.kind === 'PICKER');
    if (!pickerTile) {
      picker.hidden = true;
      picker.innerHTML = '';
      return;
    }

    picker.hidden = false;
    const cur = String(pickerTile.get(state));
    picker.innerHTML = `
      <div class="flat-picker-hdr">
        <span>SELECT ${pickerTile.label}</span>
        <button type="button" class="tab-act close">X</button>
      </div>
      <div class="flat-picker-opts"></div>
    `;
    picker.querySelector('.close').addEventListener('click', () => this.onTogglePicker(null));
    const optsEl = picker.querySelector('.flat-picker-opts');
    for (const opt of pickerTile.options) {
      const b = document.createElement('button');
      b.type = 'button';
      b.className = `mini-btn${opt === cur ? ' on' : ''}`;
      b.textContent = pickerTile.fmt ? pickerTile.fmt(opt) : opt;
      b.addEventListener('click', () => {
        pickerTile.set(opt, this.client, this.getState());
        this.onTogglePicker(null);
      });
      optsEl.appendChild(b);
    }
  }
}
