/* Shared transceiver state schema, capability presets, and declarative ui_tile_t definitions.
 * Kept DOM-free so the exact same data model maps cleanly to native Linux / Tab5 / WASM builds.
 */

export const ALL_MODULES = ['PAN', 'DIGI', 'MAIN', 'DSP/CW', 'ALL', 'LOG', 'CMD', 'SET', 'EXT'];

export const BAND_SPOTS = [
  { label: '80M FT8', freq: 3573000, mode: 'FT8' },
  { label: '40M CW',  freq: 7030000, mode: 'CW' },
  { label: '40M FT8', freq: 7074000, mode: 'FT8' },
  { label: '40M SSB', freq: 7185000, mode: 'LSB' },
  { label: '20M CW',  freq: 14025000, mode: 'CW' },
  { label: '20M FT8', freq: 14074000, mode: 'FT8' },
  { label: '20M SSB', freq: 14200000, mode: 'USB' },
  { label: '10M FT8', freq: 28074000, mode: 'FT8' },
];

export function createInitialRadioState() {
  return {
    vfo_active: 'A',
    vfo_a_hz: 14074000,
    vfo_b_hz: 7074000,
    vfo_a_mode: 'FT8',
    vfo_b_mode: 'FT8',
    freq_hz: 14074000,
    mode: 'FT8',
    band: '20M',
    step_hz: 100,
    bw_low_hz: 200,
    bw_high_hz: 3000,
    af_gain: 60,
    if_gain: 60,
    agc: 'SLOW',
    drive: 40,
    mic_gain: 30,
    comp: 0,
    cessb: false,
    rit_on: false,
    rit_hz: 0,
    split: false,
    nr: false,
    nb: false,
    notch_on: false,
    notch_hz: 1000,
    squelch: 0,
    wpm: 18,
    pitch_hz: 700,
    tx_pitch_hz: 1500,
    rx_pitch_hz: 1500,
    tx: false,
    tx_source: 'none',
    tune: false,
    mycall: 'N0CALL',
    mygrid: 'DN70',
    pota_ref: '',
    watchdog_ms: 5000,
  };
}

export function capabilitiesForProfile(profileId) {
  const base = [
    'BAND', 'MODE', 'STEP', 'BW', 'AF', 'AGC', 'RIT', 'SPLIT',
    'NR', 'NB', 'NOTCH', 'WPM', 'PITCH', 'A/B',
  ];
  const extra = profileId === 'qmx'
    ? ['ATT', 'QSK', 'PWR']
    : ['IF', 'DRIVE', 'MIC', 'COMP', 'CESSB', 'SQUELCH', 'TUNE'];
  return new Set([...base, ...extra]);
}

export function formatFreqHz(hz) {
  const n = Math.max(0, Math.round(Number(hz) || 0));
  const mhz = Math.floor(n / 1_000_000);
  const khz = Math.floor((n % 1_000_000) / 1000);
  const rem = n % 1000;
  return `${String(mhz).padStart(2, '0')}.${String(khz).padStart(3, '0')}.${String(rem).padStart(3, '0')}`;
}

/* Declarative ui_tile_t softkey definitions modeled on sbitx_gtk.c
 * Types: PICKER (flat inline options), CYCLE (tap to step), FOCUS (arms contextual bottom strip)
 */
export const TILE_DEFS = [
  { id: 'BAND',  deck: ['MAIN', 'ALL'], kind: 'PICKER', cap: 'BAND',  label: 'BAND',
    options: ['80M', '60M', '40M', '30M', '20M', '17M', '15M', '12M', '10M'],
    get: (s) => s.band, set: (v, c) => c.send('rig.set', { band: v }) },
  { id: 'MODE',  deck: ['MAIN', 'ALL'], kind: 'PICKER', cap: 'MODE',  label: 'MODE',
    options: ['USB', 'LSB', 'CW', 'CWR', 'FT8', 'FT4', 'AM', 'FM', 'DIGI'],
    get: (s) => s.mode, set: (v, c) => c.send('rig.set', { mode: v }) },
  { id: 'STEP',  deck: ['MAIN', 'ALL'], kind: 'PICKER', cap: 'STEP',  label: 'STEP',
    options: ['10', '100', '500', '1000', '10000'],
    fmt: (v) => (Number(v) >= 1000 ? `${Number(v) / 1000}k` : `${v}Hz`),
    get: (s) => String(s.step_hz), set: (v, c) => c.send('rig.set', { step_hz: Number(v) }) },
  { id: 'BW',    deck: ['MAIN', 'DSP/CW', 'ALL'], kind: 'FOCUS', cap: 'BW', label: 'BW',
    min: 100, max: 5000, step: 50, coarse: 250, unit: 'Hz',
    get: (s) => Math.max(100, (s.bw_high_hz || 3000) - (s.bw_low_hz || 200)),
    set: (v, c, s) => c.send('rig.set', { bw_low_hz: s.bw_low_hz || 200, bw_high_hz: (s.bw_low_hz || 200) + v }) },
  { id: 'AF',    deck: ['MAIN', 'ALL'], kind: 'FOCUS', cap: 'AF', label: 'AF',
    min: 0, max: 100, step: 1, coarse: 10, unit: '%',
    get: (s) => s.af_gain, set: (v, c) => c.send('rig.set', { af_gain: v }) },
  { id: 'IF',    deck: ['MAIN', 'ALL'], kind: 'FOCUS', cap: 'IF', label: 'IF',
    min: 0, max: 100, step: 1, coarse: 10, unit: '%',
    get: (s) => s.if_gain, set: (v, c) => c.send('rig.set', { if_gain: v }) },
  { id: 'AGC',   deck: ['MAIN', 'DSP/CW', 'ALL'], kind: 'CYCLE', cap: 'AGC', label: 'AGC',
    options: ['OFF', 'SLOW', 'MED', 'FAST'],
    get: (s) => s.agc, isActive: (s) => s.agc !== 'OFF',
    set: (v, c) => c.send('rig.set', { agc: v }) },
  { id: 'DRIVE', deck: ['MAIN', 'ALL'], kind: 'FOCUS', cap: 'DRIVE', label: 'DRIVE',
    min: 1, max: 100, step: 1, coarse: 10, unit: '%',
    get: (s) => s.drive, set: (v, c) => c.send('rig.set', { drive: v }) },
  { id: 'MIC',   deck: ['MAIN', 'ALL'], kind: 'FOCUS', cap: 'MIC', label: 'MIC',
    min: 0, max: 100, step: 1, coarse: 10, unit: '%',
    get: (s) => s.mic_gain, set: (v, c) => c.send('rig.set', { mic_gain: v }) },
  { id: 'COMP',  deck: ['MAIN', 'DSP/CW', 'ALL'], kind: 'FOCUS', cap: 'COMP', label: 'COMP',
    min: 0, max: 10, step: 1, coarse: 2, unit: '',
    get: (s) => s.comp, isActive: (s) => s.comp > 0,
    set: (v, c) => c.send('rig.set', { comp: v }) },
  { id: 'RIT',   deck: ['MAIN', 'ALL'], kind: 'FOCUS', cap: 'RIT', label: 'RIT',
    min: -5000, max: 5000, step: 10, coarse: 100, unit: 'Hz',
    get: (s) => s.rit_hz, isActive: (s) => s.rit_on,
    toggle: (c, s) => c.send('rig.set', { rit_on: !s.rit_on, rit_hz: s.rit_hz }),
    set: (v, c) => c.send('rig.set', { rit_on: true, rit_hz: v }) },
  { id: 'SPLIT', deck: ['MAIN', 'ALL'], kind: 'CYCLE', cap: 'SPLIT', label: 'SPLIT',
    options: ['OFF', 'ON'],
    get: (s) => (s.split ? 'ON' : 'OFF'), isActive: (s) => s.split,
    set: (v, c) => c.send('rig.set', { split: v === 'ON' }) },
  { id: 'A/B',   deck: ['MAIN', 'ALL'], kind: 'CYCLE', cap: 'A/B', label: 'VFO A/B',
    options: ['SWAP'],
    get: (s) => `VFO ${s.vfo_active}`,
    set: (_, c) => c.send('rig.set', { vfo_swap: true }) },
  { id: 'NR',    deck: ['DSP/CW', 'ALL'], kind: 'CYCLE', cap: 'NR', label: 'NR',
    options: ['OFF', 'ON'],
    get: (s) => (s.nr ? 'ON' : 'OFF'), isActive: (s) => s.nr,
    set: (v, c) => c.send('rig.set', { nr: v === 'ON' }) },
  { id: 'NB',    deck: ['DSP/CW', 'ALL'], kind: 'CYCLE', cap: 'NB', label: 'NB',
    options: ['OFF', 'ON'],
    get: (s) => (s.nb ? 'ON' : 'OFF'), isActive: (s) => s.nb,
    set: (v, c) => c.send('rig.set', { nb: v === 'ON' }) },
  { id: 'NOTCH', deck: ['DSP/CW', 'ALL'], kind: 'FOCUS', cap: 'NOTCH', label: 'NOTCH',
    min: 200, max: 4000, step: 25, coarse: 200, unit: 'Hz',
    get: (s) => s.notch_hz, isActive: (s) => s.notch_on,
    toggle: (c, s) => c.send('rig.set', { notch_on: !s.notch_on, notch_hz: s.notch_hz }),
    set: (v, c) => c.send('rig.set', { notch_on: true, notch_hz: v }) },
  { id: 'WPM',   deck: ['DSP/CW', 'ALL'], kind: 'FOCUS', cap: 'WPM', label: 'WPM',
    min: 5, max: 50, step: 1, coarse: 5, unit: 'wpm',
    get: (s) => s.wpm, set: (v, c) => c.send('rig.set', { wpm: v }) },
  { id: 'PITCH', deck: ['DSP/CW', 'ALL'], kind: 'FOCUS', cap: 'PITCH', label: 'PITCH',
    min: 300, max: 1200, step: 10, coarse: 50, unit: 'Hz',
    get: (s) => s.pitch_hz, set: (v, c) => c.send('rig.set', { pitch_hz: v }) },
  { id: 'CESSB', deck: ['DSP/CW', 'ALL'], kind: 'CYCLE', cap: 'CESSB', label: 'CESSB',
    options: ['OFF', 'ON'],
    get: (s) => (s.cessb ? 'ON' : 'OFF'), isActive: (s) => s.cessb,
    set: (v, c) => c.send('rig.set', { cessb: v === 'ON' }) },
  { id: 'SQ',    deck: ['DSP/CW', 'ALL'], kind: 'FOCUS', cap: 'SQUELCH', label: 'SQL',
    min: 0, max: 20, step: 1, coarse: 4, unit: '',
    get: (s) => s.squelch, isActive: (s) => s.squelch > 0,
    set: (v, c) => c.send('rig.set', { squelch: v }) },
  /* Capability-masked QMX-specific tiles (automatically shown on QMX backend, hidden on sBitx) */
  { id: 'ATT',   deck: ['MAIN', 'ALL'], kind: 'CYCLE', cap: 'ATT', label: 'ATT',
    options: ['0dB', '-10dB', '-20dB'],
    get: (s) => s.att || '0dB', isActive: (s) => (s.att || '0dB') !== '0dB',
    set: (v, c) => c.send('rig.set', { att: v }) },
  { id: 'QSK',   deck: ['DSP/CW', 'ALL'], kind: 'CYCLE', cap: 'QSK', label: 'QSK',
    options: ['SEMI', 'FULL'],
    get: (s) => s.qsk || 'SEMI', isActive: (s) => s.qsk === 'FULL',
    set: (v, c) => c.send('rig.set', { qsk: v }) },
  { id: 'PWR',   deck: ['MAIN', 'ALL'], kind: 'FOCUS', cap: 'PWR', label: 'PWR',
    min: 1, max: 5, step: 1, coarse: 1, unit: 'W',
    get: (s) => s.pwr_w || 5, set: (v, c) => c.send('rig.set', { pwr_w: v }) },
];
