/* Modular IDE Docks (Left/Right + Splitter + <MOVE/MOVE> + X) and Custom Widget Dashboard.
 * Preserves persistent module DOM roots when moving tabs or switching between Docks and Dashboard.
 */

export class DockManager {
  constructor({ moduleIds, moduleRoots, onLayoutChange }) {
    this.moduleIds = moduleIds;
    this.moduleRoots = moduleRoots;
    this.onLayoutChange = onLayoutChange || (() => {});

    this.layout = {
      leftOpen: true,
      rightOpen: true,
      leftTabs: ['PAN', 'DIGI', 'LOG', 'CMD'],
      rightTabs: ['MAIN', 'DSP/CW', 'ALL', 'SET', 'EXT'],
      leftActive: 'PAN',
      rightActive: 'MAIN',
      dashCards: new Set(['PAN', 'DIGI', 'MAIN']),
    };

    this._bindControls();
  }

  isDashboardOpen() {
    return !this.layout.leftOpen && !this.layout.rightOpen;
  }

  toggleDashboard() {
    const inDash = this.isDashboardOpen();
    this.layout.leftOpen = inDash;
    this.layout.rightOpen = inDash;
    this.render();
  }

  _bindControls() {
    document.getElementById('btn-dock-left').addEventListener('click', () => {
      this.layout.leftOpen = !this.layout.leftOpen;
      this.render();
    });
    document.getElementById('btn-dock-right').addEventListener('click', () => {
      this.layout.rightOpen = !this.layout.rightOpen;
      this.render();
    });

    document.getElementById('btn-close-left').addEventListener('click', () => {
      this.layout.leftOpen = false;
      this.render();
    });
    document.getElementById('btn-close-right').addEventListener('click', () => {
      this.layout.rightOpen = false;
      this.render();
    });

    document.getElementById('btn-move-right').addEventListener('click', () => {
      this.moveActiveTab('left', 'right');
    });
    document.getElementById('btn-move-left').addEventListener('click', () => {
      this.moveActiveTab('right', 'left');
    });

    const splitter = document.getElementById('dock-splitter');
    const ws = document.getElementById('workspace');
    const leftDock = document.getElementById('dock-left');
    const rightDock = document.getElementById('dock-right');
    let dragging = false;

    splitter.addEventListener('pointerdown', (ev) => {
      dragging = true;
      splitter.setPointerCapture(ev.pointerId);
    });
    splitter.addEventListener('pointermove', (ev) => {
      if (!dragging) return;
      const rect = ws.getBoundingClientRect();
      const frac = Math.max(0.25, Math.min(0.75, (ev.clientX - rect.left) / rect.width));
      leftDock.style.flex = `0 0 ${(frac * 100).toFixed(1)}%`;
      rightDock.style.flex = `1 1 ${((1 - frac) * 100).toFixed(1)}%`;
      this.onLayoutChange();
    });
    const endDrag = () => { dragging = false; };
    splitter.addEventListener('pointerup', endDrag);
    splitter.addEventListener('pointercancel', endDrag);
  }

  moveActiveTab(fromSide, toSide) {
    const fromTabs = fromSide === 'left' ? this.layout.leftTabs : this.layout.rightTabs;
    const toTabs = toSide === 'left' ? this.layout.leftTabs : this.layout.rightTabs;
    const activeId = fromSide === 'left' ? this.layout.leftActive : this.layout.rightActive;
    if (!activeId || fromTabs.length <= 1) return;

    const idx = fromTabs.indexOf(activeId);
    if (idx >= 0) fromTabs.splice(idx, 1);
    if (!toTabs.includes(activeId)) toTabs.push(activeId);

    if (fromSide === 'left') {
      this.layout.leftActive = fromTabs[0] || '';
      this.layout.rightActive = activeId;
      this.layout.rightOpen = true;
    } else {
      this.layout.rightActive = fromTabs[0] || '';
      this.layout.leftActive = activeId;
      this.layout.leftOpen = true;
    }
    this.render();
  }

  render() {
    const leftDock = document.getElementById('dock-left');
    const rightDock = document.getElementById('dock-right');
    const splitter = document.getElementById('dock-splitter');
    const dashView = document.getElementById('dashboard-view');

    const inDash = this.isDashboardOpen();
    leftDock.hidden = !this.layout.leftOpen;
    rightDock.hidden = !this.layout.rightOpen;
    splitter.hidden = !(this.layout.leftOpen && this.layout.rightOpen);
    dashView.hidden = !inDash;

    document.getElementById('btn-dock-left').classList.toggle('active', this.layout.leftOpen);
    document.getElementById('btn-dock-right').classList.toggle('active', this.layout.rightOpen);
    const dashBtn = document.getElementById('btn-dock-dash');
    if (dashBtn) dashBtn.classList.toggle('active', inDash);

    for (const id of this.moduleIds) {
      const root = this.moduleRoots[id];
      if (root && root.parentNode) root.parentNode.removeChild(root);
    }

    if (inDash) {
      this._renderDashboard();
    } else {
      this._renderDockSide('left', this.layout.leftTabs, this.layout.leftActive);
      this._renderDockSide('right', this.layout.rightTabs, this.layout.rightActive);
    }

    requestAnimationFrame(() => this.onLayoutChange());
  }

  _renderDockSide(side, tabs, activeId) {
    const tabBar = document.getElementById(`tabs-${side}`);
    const body = document.getElementById(`body-${side}`);
    tabBar.innerHTML = '';
    for (const id of tabs) {
      const btn = document.createElement('button');
      btn.type = 'button';
      btn.className = `dock-tab${id === activeId ? ' active' : ''}`;
      btn.role = 'tab';
      btn.dataset.tabModule = id;
      btn.textContent = id;
      btn.addEventListener('click', () => {
        if (side === 'left') this.layout.leftActive = id;
        else this.layout.rightActive = id;
        this.render();
      });
      tabBar.appendChild(btn);
    }
    body.innerHTML = '';
    if (activeId && this.moduleRoots[activeId]) {
      body.appendChild(this.moduleRoots[activeId]);
    }
  }

  _renderDashboard() {
    const togglesEl = document.getElementById('dash-toggles');
    const gridEl = document.getElementById('dash-grid');
    togglesEl.innerHTML = '';
    gridEl.innerHTML = '';

    for (const id of this.moduleIds) {
      const on = this.layout.dashCards.has(id);
      const btn = document.createElement('button');
      btn.type = 'button';
      btn.className = `dash-toggle-btn${on ? ' on' : ''}`;
      btn.dataset.dashCard = id;
      btn.textContent = `${on ? '✓ ' : '+ '}${id}`;
      btn.addEventListener('click', () => {
        if (this.layout.dashCards.has(id)) this.layout.dashCards.delete(id);
        else this.layout.dashCards.add(id);
        this.render();
      });
      togglesEl.appendChild(btn);

      if (on) {
        const card = document.createElement('section');
        card.className = 'dash-card';
        card.dataset.cardModule = id;
        const hdr = document.createElement('div');
        hdr.className = 'dash-card-hdr';
        hdr.innerHTML = `<span>${id}</span>`;
        const closeBtn = document.createElement('button');
        closeBtn.type = 'button';
        closeBtn.className = 'tab-act close';
        closeBtn.textContent = 'X';
        closeBtn.addEventListener('click', () => {
          this.layout.dashCards.delete(id);
          this.render();
        });
        hdr.appendChild(closeBtn);
        const body = document.createElement('div');
        body.className = 'dash-card-body';
        body.appendChild(this.moduleRoots[id]);
        card.appendChild(hdr);
        card.appendChild(body);
        gridEl.appendChild(card);
      }
    }
  }
}
