/**
 * Sweeping-Needle Analog S-Meter (Canvas)
 * - Damped spring-mass needle ballistics + decaying peak-hold marker
 * - Labelled odd ticks: 1 3 5 7 9 +20 +40 + unlabelled even minor ticks
 * - Auto-switches scales for RX S-units, TX PWR/SWR, and VoIP dBFS
 */

export class AnalogMeter {
  constructor(canvas) {
    this.canvas = canvas;
    this.ctx = canvas.getContext('2d');
    this.mode = 'rx'; // 'rx' | 'tx' | 'voip'
    this.agc = 'SLOW';
    this.targetNorm = 0.25;
    this.needleNorm = 0.25;
    this.peakNorm = 0.25;
    this.peakHoldFrames = 0;
    this.swrVal = 1.0;
    this.fwdWatts = 0.0;
    this._cw = 0;
    this._ch = 0;
    this.rafId = null;
  }

  setAgc(agc) {
    this.agc = agc || 'SLOW';
  }

  setReading({ tx, voip, sUnits, sOverDb, fwdWatts, vswr, voipDbfs }) {
    if (tx) {
      this.mode = 'tx';
      this.fwdWatts = fwdWatts || 0;
      this.swrVal = vswr || 1.0;
      this.targetNorm = Math.max(0, Math.min(1, this.fwdWatts / 40.0));
    } else if (voip) {
      this.mode = 'voip';
      const db = typeof voipDbfs === 'number' ? voipDbfs : -60;
      this.targetNorm = Math.max(0, Math.min(1, (db + 60) / 60));
    } else {
      this.mode = 'rx';
      // 0..1 maps across S1..S9 (0..0.60) and +10..+40 dB (0.60..1.00)
      const su = Math.max(1, Math.min(9, sUnits || 1));
      const over = Math.max(0, Math.min(40, sOverDb || 0));
      if (su < 9 || over <= 0) {
        this.targetNorm = ((su - 1) / 8) * 0.60;
      } else {
        this.targetNorm = 0.60 + (over / 40) * 0.40;
      }
    }
  }

  start() {
    if (this.rafId) return;
    const tick = () => {
      // Critically-damped AGC attack/release ballistics (zero spring overshoot/bounce)
      const rising = this.targetNorm >= this.needleNorm;
      const alpha = rising
        ? 0.24
        : (this.agc === 'FAST' ? 0.14 : (this.agc === 'SLOW' ? 0.035 : (this.agc === 'OFF' ? 0.22 : 0.075)));
      this.needleNorm += (this.targetNorm - this.needleNorm) * alpha;
      if (Math.abs(this.targetNorm - this.needleNorm) < 0.0005) {
        this.needleNorm = this.targetNorm;
      }

      if (this.needleNorm >= this.peakNorm) {
        this.peakNorm = this.needleNorm;
        this.peakHoldFrames = 42;
      } else if (this.peakHoldFrames > 0) {
        this.peakHoldFrames--;
      } else {
        this.peakNorm = Math.max(this.needleNorm, this.peakNorm - 0.004);
      }

      this.draw();
      this.rafId = requestAnimationFrame(tick);
    };
    this.rafId = requestAnimationFrame(tick);
  }

  stop() {
    if (this.rafId) {
      cancelAnimationFrame(this.rafId);
      this.rafId = null;
    }
  }

  _themeColor(varName, fallback) {
    const v = getComputedStyle(document.documentElement).getPropertyValue(varName).trim();
    return v || fallback;
  }

  draw() {
    const canvas = this.canvas;
    const ctx = this.ctx;
    const dpr = Math.min(2, window.devicePixelRatio || 1);
    const box = canvas.parentElement;
    const rawW = (box ? box.clientWidth : canvas.clientWidth) || 258;
    const rawH = (box ? box.clientHeight : canvas.clientHeight) || 54;
    if (Math.abs(rawW - this._cw) > 1 || Math.abs(rawH - this._ch) > 1 || !this._cw) {
      this._cw = rawW;
      this._ch = rawH;
      canvas.width = Math.round(rawW * dpr);
      canvas.height = Math.round(rawH * dpr);
    }
    const w = this._cw;
    const h = this._ch;

    ctx.save();
    ctx.setTransform(dpr, 0, 0, dpr, 0, 0);

    const bg = this._themeColor('--meter-bg', '#060b11');
    const arcCol = this._themeColor('--meter-arc', '#4a6a8a');
    const redCol = this._themeColor('--meter-red', '#e03c3c');
    const txtCol = this._themeColor('--meter-text', '#d6e6f5');
    const needleCol = this._themeColor('--meter-needle', '#ff5232');
    const peakCol = this._themeColor('--meter-peak', '#38c6ff');

    ctx.fillStyle = bg;
    ctx.fillRect(0, 0, w, h);

    // Sweeping arc geometry (scales cleanly down to compact 126x34 inline mobile bezel)
    const compact = w < 160;
    const cx = w * 0.5;
    const cy = h + (compact ? Math.max(46, w * 0.42) : Math.max(62, w * 0.34));
    const radius = cy - (compact ? 11 : 13);
    const startAngle = -Math.PI * 0.5 - 0.56;
    const endAngle = -Math.PI * 0.5 + 0.56;
    const normToAngle = (n) => startAngle + n * (endAngle - startAngle);

    // Main scale arc (0..0.60 normal, 0.60..1.00 red over-S9 / high-power zone)
    ctx.lineWidth = 1.5;
    ctx.strokeStyle = arcCol;
    ctx.beginPath();
    ctx.arc(cx, cy, radius, normToAngle(0), normToAngle(0.60));
    ctx.stroke();

    ctx.strokeStyle = redCol;
    ctx.lineWidth = 2.0;
    ctx.beginPath();
    ctx.arc(cx, cy, radius, normToAngle(0.60), normToAngle(1.0));
    ctx.stroke();

    ctx.font = compact ? 'bold 8px "Liberation Mono", monospace' : 'bold 9px "Liberation Mono", monospace';
    ctx.textAlign = 'center';
    ctx.textBaseline = 'bottom';

    if (this.mode === 'rx') {
      // Odd labelled ticks: 1 3 5 7 9 +20 +40; unlabelled even minor ticks (thinner labels on compact mobile)
      const ticks = [
        { n: 0.000, label: '1',   major: true,  red: false },
        { n: 0.075, label: '',    major: false, red: false },
        { n: 0.150, label: compact ? '' : '3', major: !compact, red: false },
        { n: 0.225, label: '',    major: false, red: false },
        { n: 0.300, label: '5',   major: true,  red: false },
        { n: 0.375, label: '',    major: false, red: false },
        { n: 0.450, label: compact ? '' : '7', major: !compact, red: false },
        { n: 0.525, label: '',    major: false, red: false },
        { n: 0.600, label: '9',   major: true,  red: false },
        { n: 0.700, label: '',    major: false, red: true },
        { n: 0.800, label: '+20', major: true,  red: true },
        { n: 0.900, label: '',    major: false, red: true },
        { n: 1.000, label: compact ? '' : '+40', major: true, red: true },
      ];
      this._drawTicks(ctx, cx, cy, radius, normToAngle, ticks, arcCol, redCol, txtCol);
      ctx.fillStyle = txtCol;
      ctx.textAlign = 'left';
      ctx.fillText('S', 4, h - 2);
    } else if (this.mode === 'tx') {
      const ticks = [
        { n: 0.00, label: '0',   major: true,  red: false },
        { n: 0.125, label: '',   major: false, red: false },
        { n: 0.25, label: '10W', major: true,  red: false },
        { n: 0.375, label: '',   major: false, red: false },
        { n: 0.50, label: '20W', major: true,  red: false },
        { n: 0.625, label: '',   major: false, red: true },
        { n: 0.75, label: '30W', major: true,  red: true },
        { n: 0.875, label: '',   major: false, red: true },
        { n: 1.00, label: '40W', major: true,  red: true },
      ];
      this._drawTicks(ctx, cx, cy, radius, normToAngle, ticks, arcCol, redCol, txtCol);
      ctx.fillStyle = redCol;
      ctx.textAlign = 'left';
      ctx.fillText(`TX SWR ${this.swrVal.toFixed(1)}`, 5, h - 3);
    } else {
      const ticks = [
        { n: 0.00, label: '-60', major: true,  red: false },
        { n: 0.25, label: '-45', major: true,  red: false },
        { n: 0.50, label: '-30', major: true,  red: false },
        { n: 0.75, label: '-15', major: true,  red: true },
        { n: 1.00, label: '0dB', major: true,  red: true },
      ];
      this._drawTicks(ctx, cx, cy, radius, normToAngle, ticks, arcCol, redCol, txtCol);
      ctx.fillStyle = txtCol;
      ctx.textAlign = 'left';
      ctx.fillText('dBFS', 5, h - 3);
    }

    // Decaying Peak-Hold Marker
    const pa = normToAngle(Math.max(0, Math.min(1, this.peakNorm)));
    ctx.strokeStyle = peakCol;
    ctx.lineWidth = 2;
    ctx.beginPath();
    ctx.moveTo(cx + Math.cos(pa) * (radius - 6), cy + Math.sin(pa) * (radius - 6));
    ctx.lineTo(cx + Math.cos(pa) * (radius + 3), cy + Math.sin(pa) * (radius + 3));
    ctx.stroke();

    // Sweeping Needle
    const na = normToAngle(Math.max(0, Math.min(1, this.needleNorm)));
    ctx.strokeStyle = needleCol;
    ctx.lineWidth = 2;
    ctx.beginPath();
    ctx.moveTo(cx + Math.cos(na) * (radius - 40), cy + Math.sin(na) * (radius - 40));
    ctx.lineTo(cx + Math.cos(na) * (radius + 2), cy + Math.sin(na) * (radius + 2));
    ctx.stroke();

    ctx.restore();
  }

  _drawTicks(ctx, cx, cy, radius, normToAngle, ticks, arcCol, redCol, txtCol) {
    for (const t of ticks) {
      const a = normToAngle(t.n);
      const len = t.major ? 7 : 4;
      ctx.strokeStyle = t.red ? redCol : arcCol;
      ctx.lineWidth = t.major ? 1.5 : 1;
      ctx.beginPath();
      ctx.moveTo(cx + Math.cos(a) * (radius - len), cy + Math.sin(a) * (radius - len));
      ctx.lineTo(cx + Math.cos(a) * radius, cy + Math.sin(a) * radius);
      ctx.stroke();

      if (t.label) {
        ctx.fillStyle = t.red ? redCol : txtCol;
        const lx = cx + Math.cos(a) * (radius + 4);
        const ly = cy + Math.sin(a) * (radius + 4);
        ctx.fillText(t.label, lx, ly + 2);
      }
    }
  }
}
