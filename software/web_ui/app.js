'use strict';

(() => {
  const MAX_PRESETS = 128;
  const MAX_NAME_BYTES = 16;
  const MAX_NAM_BYTES = 4 * 1024 * 1024;
  const MAX_IR_BYTES = 8 * 1024 * 1024;
  const SLIDER_THROTTLE_MS = 40;
  const NOTE_NAMES = ['C', 'C#', 'D', 'D#', 'E', 'F', 'F#', 'G', 'G#', 'A', 'A#', 'B'];

  const DEFAULT_NAM_FILES = [
    'fender_twin_clean.nam',
    'marshall_jcm800_crunch.nam',
    'vox_ac30_topboost.nam'
  ];

  const DEFAULT_IR_FILES = [
    '2x12_jensen_c12n_48k.wav',
    '4x12_greenback_sm57_48k.wav',
    '1x12_alnico_blue_48k.wav'
  ];

  function createDefaultState(patchId = 1, name = 'Clean Twin + Amb') {
    return {
      schema_version: 1,
      revision: 1,
      patch_id: patchId,
      name,
      bypass: false,
      ch1: {
        pad: false,
        mute: false,
        input_gain_db: 0.0,
        nam: {
          enabled: true,
          file: 'fender_twin_clean.nam',
          input_trim_db: 0.0,
          output_level_db: 0.0
        },
        ir: {
          enabled: true,
          file: '2x12_jensen_c12n_48k.wav',
          level_db: 0.0,
          low_cut_hz: 80.0,
          high_cut_hz: 8500.0
        },
        fx: [
          {
            slot: 0,
            type: 'comp',
            enabled: true,
            params: {
              threshold_db: -18.0,
              ratio: 4.0,
              attack_ms: 10.0,
              release_ms: 80.0,
              makeup_db: 3.0
            }
          },
          {
            slot: 1,
            type: 'drive',
            enabled: false,
            params: {
              drive: 0.45,
              tone: 0.55,
              level: 0.70,
              mix: 1.0
            }
          },
          {
            slot: 2,
            type: 'mod',
            enabled: false,
            params: {
              mode: 0,
              rate_hz: 0.8,
              depth: 0.35,
              mix: 0.30
            }
          },
          {
            slot: 3,
            type: 'delay_reverb',
            enabled: true,
            params: {
              delay_ms: 380.0,
              feedback: 0.30,
              delay_mix: 0.22,
              reverb_decay: 0.45,
              reverb_mix: 0.25
            }
          }
        ],
        level_db: 0.0,
        pan: 0.0
      },
      ch2: {
        pad: false,
        mute: false,
        input_gain_db: 0.0,
        eq: {
          low_db: 0.0,
          mid_db: 0.0,
          mid_freq_hz: 800.0,
          high_db: 0.0
        },
        send_fx_db: -12.0,
        level_db: -3.0,
        pan: -0.2
      },
      ch3: {
        pad: false,
        mute: true,
        input_gain_db: 0.0,
        eq: {
          low_db: 0.0,
          mid_db: 0.0,
          mid_freq_hz: 1000.0,
          high_db: 0.0
        },
        send_fx_db: -60.0,
        level_db: 0.0,
        pan: 0.0
      },
      master: {
        output_level_db: -6.0,
        limiter_enabled: true,
        limiter_ceiling_db: -1.0,
        hp_level_db: -6.0
      },
      footswitches: [
        { index: 0, label: 'FX1 COMP', target: 'ch1.fx[0].enabled', mode: 'toggle', color: '#2ECC71' },
        { index: 1, label: 'FX2 DRV', target: 'ch1.fx[1].enabled', mode: 'toggle', color: '#E67E22' },
        { index: 2, label: 'FX3 MOD', target: 'ch1.fx[2].enabled', mode: 'toggle', color: '#3498DB' },
        { index: 3, label: 'FX4 AMB', target: 'ch1.fx[3].enabled', mode: 'toggle', color: '#9B59B6' },
        { index: 4, label: 'PATCH -', target: 'system.patch_prev', mode: 'momentary', color: '#95A5A6' },
        { index: 5, label: 'PATCH +', target: 'system.patch_next', mode: 'momentary', color: '#95A5A6' },
        { index: 6, label: 'TUNER', target: 'system.tuner', mode: 'toggle', color: '#F1C40F' },
        { index: 7, label: 'BYPASS', target: 'bypass', mode: 'toggle', color: '#E74C3C' }
      ]
    };
  }

  function createDemoBank() {
    const p1 = createDefaultState(1, 'Clean Twin + Amb');

    const p2 = createDefaultState(2, 'JCM800 Crunch');
    p2.ch1.nam.file = 'marshall_jcm800_crunch.nam';
    p2.ch1.nam.input_trim_db = 4.5;
    p2.ch1.ir.file = '4x12_greenback_sm57_48k.wav';
    p2.ch1.fx[1].enabled = true;
    p2.ch1.fx[1].params.drive = 0.68;
    p2.ch1.fx[3].params.delay_mix = 0.12;
    p2.ch1.fx[3].params.reverb_mix = 0.16;

    const p3 = createDefaultState(3, 'Ambient Swell');
    p3.ch1.nam.file = 'vox_ac30_topboost.nam';
    p3.ch1.ir.file = '1x12_alnico_blue_48k.wav';
    p3.ch1.fx[2].enabled = true;
    p3.ch1.fx[2].params.depth = 0.6;
    p3.ch1.fx[2].params.mix = 0.45;
    p3.ch1.fx[3].params.delay_ms = 520;
    p3.ch1.fx[3].params.feedback = 0.58;
    p3.ch1.fx[3].params.delay_mix = 0.42;
    p3.ch1.fx[3].params.reverb_decay = 0.82;
    p3.ch1.fx[3].params.reverb_mix = 0.55;

    return new Map([
      [1, p1],
      [2, p2],
      [3, p3]
    ]);
  }

  const demoBank = createDemoBank();
  let appState = deepClone(demoBank.get(1));
  let sysState = {
    tuner_active: false,
    recording: false,
    ips_page: 0,
    led_mode: 2,
    wireless_mode: 'wifi',
    rp2040_ok: true
  };
  let presetIndex = new Map([
    [1, 'Clean Twin + Amb'],
    [2, 'JCM800 Crunch'],
    [3, 'Ambient Swell']
  ]);

  let ws = null;
  let mode = 'reconnecting'; // 'live' | 'reconnecting' | 'demo'
  let reconnectAttempt = 0;
  let reconnectTimer = null;
  let demoMeterTimer = null;
  let reqSeq = 1;
  let activeDragPath = null;
  const throttleTimers = new Map();
  const pendingValues = new Map();
  const clipLatched = [false, false, false, false, false];

  // Cached DOM references
  const dom = {
    connPill: document.getElementById('conn-pill'),
    connLabel: document.getElementById('conn-label'),
    cpuVal: document.getElementById('cpu-val'),
    tempVal: document.getElementById('temp-val'),
    xrunVal: document.getElementById('xrun-val'),
    rpStatus: document.getElementById('rp-status'),
    rpVal: document.getElementById('rp-val'),
    btnTuner: document.getElementById('btn-tuner'),
    btnBypass: document.getElementById('btn-bypass'),
    btnPatchPrev: document.getElementById('btn-patch-prev'),
    btnPatchNext: document.getElementById('btn-patch-next'),
    presetSelect: document.getElementById('preset-select'),
    presetName: document.getElementById('preset-name'),
    btnSavePreset: document.getElementById('btn-save-preset'),
    tunerBar: document.getElementById('tuner-bar'),
    tunerNote: document.getElementById('tuner-note'),
    tunerFreq: document.getElementById('tuner-freq'),
    tunerNeedle: document.getElementById('tuner-needle'),
    tunerCents: document.getElementById('tuner-cents'),
    tunerModal: document.getElementById('tuner-modal'),
    btnCloseTuner: document.getElementById('btn-close-tuner'),
    modalTunerNote: document.getElementById('modal-tuner-note'),
    modalTunerFreq: document.getElementById('modal-tuner-freq'),
    modalTunerNeedle: document.getElementById('modal-tuner-needle'),
    modalTunerCents: document.getElementById('modal-tuner-cents'),
    footswitchGrid: document.getElementById('footswitch-grid'),
    recBadge: document.getElementById('rec-badge'),
    recLabel: document.getElementById('rec-label'),
    sysWireless: document.getElementById('sys-wireless'),
    sysRevision: document.getElementById('sys-revision'),
    sysSchema: document.getElementById('sys-schema'),
    namSelect: document.getElementById('p-ch1-nam-file'),
    irSelect: document.getElementById('p-ch1-ir-file'),
    uploadNam: document.getElementById('upload-nam'),
    uploadIr: document.getElementById('upload-ir'),
    toastStack: document.getElementById('toast-stack'),
    meterFills: [
      document.getElementById('meter-fill-in0'),
      document.getElementById('meter-fill-in1'),
      document.getElementById('meter-fill-in2'),
      document.getElementById('meter-fill-out0'),
      document.getElementById('meter-fill-out1')
    ],
    meterDbs: [
      document.getElementById('meter-db-in0'),
      document.getElementById('meter-db-in1'),
      document.getElementById('meter-db-in2'),
      document.getElementById('meter-db-out0'),
      document.getElementById('meter-db-out1')
    ],
    clipLeds: [
      document.getElementById('clip-in0'),
      document.getElementById('clip-in1'),
      document.getElementById('clip-in2'),
      document.getElementById('clip-out0'),
      document.getElementById('clip-out1')
    ]
  };

  function deepClone(obj) {
    return JSON.parse(JSON.stringify(obj));
  }

  function nextReqId() {
    const id = 'ui-' + reqSeq;
    reqSeq += 1;
    return id;
  }

  function pad3(n) {
    return String(n).padStart(3, '0');
  }

  function truncateUtf8(str, maxBytes) {
    const encoder = new TextEncoder();
    let result = '';
    let used = 0;
    for (const ch of str) {
      const len = encoder.encode(ch).length;
      if (used + len > maxBytes) {
        break;
      }
      result += ch;
      used += len;
    }
    return result;
  }

  // Parse dotted/bracket path such as "ch1.fx[1].params.drive"
  function parsePath(path) {
    const tokens = [];
    const re = /([^.[\]]+)|\[(\d+)\]/g;
    let match;
    while ((match = re.exec(path)) !== null) {
      if (match[1] !== undefined) {
        tokens.push(match[1]);
      } else {
        tokens.push(Number(match[2]));
      }
    }
    return tokens;
  }

  function getByPath(root, path) {
    const tokens = parsePath(path);
    let cur = root;
    for (const tok of tokens) {
      if (cur == null || typeof cur !== 'object') {
        return undefined;
      }
      cur = cur[tok];
    }
    return cur;
  }

  function setByPath(root, path, value) {
    const tokens = parsePath(path);
    let cur = root;
    for (let i = 0; i < tokens.length - 1; i += 1) {
      const key = tokens[i];
      if (cur[key] == null || typeof cur[key] !== 'object') {
        return false;
      }
      cur = cur[key];
    }
    cur[tokens[tokens.length - 1]] = value;
    return true;
  }

  function formatParamValue(value, unit) {
    const num = Number(value);
    if (Number.isNaN(num)) {
      return String(value);
    }
    if (unit === 'pan') {
      if (Math.abs(num) < 0.025) {
        return 'C';
      }
      const pct = Math.round(Math.abs(num) * 100);
      return (num < 0 ? 'L' : 'R') + pct;
    }
    if (unit === '%') {
      return Math.round(num * 100) + '%';
    }
    if (unit === 'dB') {
      if (num <= -60) {
        return 'OFF';
      }
      const sign = num > 0 ? '+' : '';
      return sign + num.toFixed(1) + ' dB';
    }
    if (unit === 'dBFS') {
      return num.toFixed(1) + ' dBFS';
    }
    if (unit === ':1') {
      return num.toFixed(1) + ' :1';
    }
    if (unit === 'ms') {
      return (num < 100 ? num.toFixed(1) : Math.round(num)) + ' ms';
    }
    if (unit === 'Hz') {
      if (num >= 1000 && num % 100 === 0) {
        return (num / 1000).toFixed(1) + ' kHz';
      }
      return (num < 20 ? num.toFixed(1) : Math.round(num)) + ' Hz';
    }
    return String(num);
  }

  function midiToNoteName(midi) {
    if (midi == null || midi < 0 || midi > 127 || midi === 0xff) {
      return '--';
    }
    const name = NOTE_NAMES[midi % 12];
    const octave = Math.floor(midi / 12) - 1;
    return name + octave;
  }

  function showToast(message, kind = 'info') {
    const el = document.createElement('div');
    el.className = 'toast' + (kind === 'error' ? ' toast-error' : kind === 'ok' ? ' toast-ok' : '');
    el.textContent = message;
    dom.toastStack.appendChild(el);
    window.setTimeout(() => {
      el.remove();
    }, 3600);
  }

  function setConnectionMode(nextMode) {
    mode = nextMode;
    dom.connPill.classList.remove('pill-live', 'pill-demo', 'pill-reconnecting');
    if (nextMode === 'live') {
      dom.connPill.classList.add('pill-live');
      dom.connLabel.textContent = 'LIVE';
      stopDemoMeters();
    } else if (nextMode === 'demo') {
      dom.connPill.classList.add('pill-demo');
      dom.connLabel.textContent = 'DEMO';
      startDemoMeters();
    } else {
      dom.connPill.classList.add('pill-reconnecting');
      dom.connLabel.textContent = 'RECONNECTING';
    }
  }

  function ensureSelectOption(selectEl, value) {
    if (!value) {
      return;
    }
    const exists = Array.from(selectEl.options).some((opt) => opt.value === value);
    if (!exists) {
      const opt = document.createElement('option');
      opt.value = value;
      opt.textContent = value;
      selectEl.appendChild(opt);
    }
  }

  function initFileSelectors() {
    DEFAULT_NAM_FILES.forEach((f) => ensureSelectOption(dom.namSelect, f));
    DEFAULT_IR_FILES.forEach((f) => ensureSelectOption(dom.irSelect, f));
  }

  function renderPresetSelector() {
    const currentId = appState.patch_id || 1;
    dom.presetSelect.innerHTML = '';
    for (let id = 1; id <= MAX_PRESETS; id += 1) {
      const opt = document.createElement('option');
      opt.value = String(id);
      const savedName = presetIndex.get(id);
      opt.textContent = pad3(id) + ' — ' + (savedName || '(Init Patch)');
      if (id === currentId) {
        opt.selected = true;
      }
      dom.presetSelect.appendChild(opt);
    }
  }

  function isFootswitchActive(sw) {
    if (!sw || !sw.target) {
      return false;
    }
    if (sw.target === 'bypass') {
      return Boolean(appState.bypass);
    }
    if (sw.target === 'system.tuner') {
      return Boolean(sysState.tuner_active);
    }
    if (sw.target.startsWith('system.')) {
      return false;
    }
    return Boolean(getByPath(appState, sw.target));
  }

  function renderFootswitches() {
    const list = Array.isArray(appState.footswitches) ? appState.footswitches : [];
    dom.footswitchGrid.innerHTML = '';
    list.forEach((sw) => {
      const btn = document.createElement('button');
      btn.type = 'button';
      const active = isFootswitchActive(sw);
      btn.className = 'sw-pad' + (active ? ' is-on' : '');
      btn.style.setProperty('--sw-color', sw.color || '#c98a4b');
      btn.dataset.swIndex = String(sw.index);
      btn.setAttribute('aria-pressed', String(active));

      const idSpan = document.createElement('span');
      idSpan.className = 'sw-id num';
      idSpan.textContent = 'SW' + (sw.index + 1);

      const ring = document.createElement('span');
      ring.className = 'sw-led-ring';
      const core = document.createElement('span');
      core.className = 'sw-led-core';
      ring.appendChild(core);

      const lbl = document.createElement('span');
      lbl.className = 'sw-label';
      lbl.textContent = sw.label || ('SW' + (sw.index + 1));

      const tgt = document.createElement('span');
      tgt.className = 'sw-target';
      tgt.textContent = sw.target || '';

      btn.append(idSpan, ring, lbl, tgt);
      btn.addEventListener('click', () => sendToggleSw(sw.index));
      dom.footswitchGrid.appendChild(btn);
    });
  }

  function renderAllControls() {
    // Preset header
    if (document.activeElement !== dom.presetName) {
      dom.presetName.value = appState.name || '';
    }
    dom.presetSelect.value = String(appState.patch_id || 1);

    // Master bypass & tuner buttons
    const bypassOn = Boolean(appState.bypass);
    dom.btnBypass.classList.toggle('is-active', bypassOn);
    dom.btnBypass.setAttribute('aria-pressed', String(bypassOn));

    const tunerOn = Boolean(sysState.tuner_active);
    dom.btnTuner.classList.toggle('is-active', tunerOn);
    dom.btnTuner.setAttribute('aria-pressed', String(tunerOn));

    // Ensure current NAM / IR filenames appear in selects
    if (appState.ch1 && appState.ch1.nam && appState.ch1.nam.file) {
      ensureSelectOption(dom.namSelect, appState.ch1.nam.file);
    }
    if (appState.ch1 && appState.ch1.ir && appState.ch1.ir.file) {
      ensureSelectOption(dom.irSelect, appState.ch1.ir.file);
    }

    // Bind every [data-param] input/select
    const inputs = document.querySelectorAll('[data-param]');
    inputs.forEach((el) => {
      const path = el.dataset.param;
      if (path === activeDragPath) {
        return;
      }
      const val = path.startsWith('system.')
        ? sysState[path.slice(7)]
        : getByPath(appState, path);

      if (val === undefined) {
        return;
      }

      if (el.type === 'checkbox') {
        el.checked = Boolean(val);
      } else {
        el.value = String(val);
      }

      const out = document.querySelector('[data-output="' + path + '"]');
      if (out) {
        out.textContent = formatParamValue(val, el.dataset.unit || '');
      }
    });

    // System & hardware indicators
    const recOn = Boolean(sysState.recording);
    dom.recBadge.classList.toggle('is-recording', recOn);
    dom.recLabel.textContent = recOn ? 'REC ACTIVE' : 'REC IDLE';
    dom.sysWireless.textContent = sysState.wireless_mode || 'wifi';
    dom.sysRevision.textContent = String(appState.revision || 0);
    dom.sysSchema.textContent = 'v' + (appState.schema_version || 1);

    const rpOk = sysState.rp2040_ok !== false;
    dom.rpStatus.classList.toggle('is-warn', !rpOk);
    dom.rpVal.textContent = rpOk ? 'OK' : 'WARN';

    renderFootswitches();
  }

  function dbToPercent(db) {
    const clamped = Math.max(-96, Math.min(0, Number(db)));
    // Slight perceptual boost so -24..-6 dBFS stays clearly readable on stage
    const norm = (clamped + 96) / 96;
    return Math.pow(norm, 1.35) * 100;
  }

  function renderMeterFrame(frame) {
    const inDb = Array.isArray(frame.in_db) ? frame.in_db : [-96, -96, -96];
    const outDb = Array.isArray(frame.out_db) ? frame.out_db : [-96, -96];
    const allDb = [inDb[0], inDb[1], inDb[2], outDb[0], outDb[1]];
    const clipMask = Number(frame.clip_mask || 0);

    for (let i = 0; i < 5; i += 1) {
      const db = Number(allDb[i] ?? -96);
      dom.meterFills[i].style.width = dbToPercent(db).toFixed(1) + '%';
      dom.meterDbs[i].textContent = db <= -95.5 ? '-inf' : db.toFixed(1);
      if ((clipMask & (1 << i)) !== 0) {
        clipLatched[i] = true;
      }
      dom.clipLeds[i].classList.toggle('is-clipped', clipLatched[i]);
    }

    // Tuner bar + modal
    const tuner = frame.tuner || {};
    if (tuner.valid && tuner.note !== 0xff) {
      const noteText = midiToNoteName(tuner.note);
      const cents = Math.max(-50, Math.min(50, Math.round(Number(tuner.cents || 0))));
      const freqText = Number(tuner.freq_hz || 0).toFixed(1) + ' Hz';
      const inTune = Math.abs(cents) <= 3;
      const needlePct = ((cents + 50) / 100) * 100;
      const centsSign = cents > 0 ? '+' : '';

      dom.tunerNote.textContent = noteText;
      dom.tunerNote.classList.toggle('is-tuned', inTune);
      dom.tunerFreq.textContent = freqText;
      dom.tunerNeedle.style.left = needlePct.toFixed(1) + '%';
      dom.tunerNeedle.classList.toggle('is-tuned', inTune);
      dom.tunerCents.textContent = centsSign + cents + ' c';

      dom.modalTunerNote.textContent = noteText;
      dom.modalTunerNote.classList.toggle('is-tuned', inTune);
      dom.modalTunerFreq.textContent = freqText;
      dom.modalTunerNeedle.style.left = needlePct.toFixed(1) + '%';
      dom.modalTunerNeedle.classList.toggle('is-tuned', inTune);
      dom.modalTunerCents.textContent = inTune ? 'IN TUNE (' + centsSign + cents + 'c)' : (centsSign + cents + ' cents');
    } else {
      dom.tunerNote.textContent = '--';
      dom.tunerNote.classList.remove('is-tuned');
      dom.tunerFreq.textContent = '---.- Hz';
      dom.tunerNeedle.style.left = '50%';
      dom.tunerNeedle.classList.remove('is-tuned');
      dom.tunerCents.textContent = '0 c';

      dom.modalTunerNote.textContent = '--';
      dom.modalTunerNote.classList.remove('is-tuned');
      dom.modalTunerFreq.textContent = '---.- Hz';
      dom.modalTunerNeedle.style.left = '50%';
      dom.modalTunerNeedle.classList.remove('is-tuned');
      dom.modalTunerCents.textContent = 'Play a single note';
    }

    // System telemetry
    if (frame.sys) {
      if (frame.sys.cpu_pct != null) {
        dom.cpuVal.textContent = Math.round(frame.sys.cpu_pct) + '%';
      }
      if (frame.sys.temp_c != null) {
        dom.tempVal.textContent = Number(frame.sys.temp_c).toFixed(1) + '\u00B0C';
      }
      if (frame.sys.xrun != null) {
        dom.xrunVal.textContent = String(frame.sys.xrun);
      }
    }
  }

  // ==================== Offline Demo Mode Simulation ====================
  function applyLocalParam(path, value) {
    if (path.startsWith('system.')) {
      const key = path.slice(7);
      if (key === 'tuner') {
        sysState.tuner_active = Boolean(value);
      } else {
        sysState[key] = value;
      }
    } else {
      setByPath(appState, path, value);
    }
    appState.revision = (appState.revision || 0) + 1;
    renderAllControls();
  }

  function applyLocalPatchSelect(patchId) {
    const id = Math.max(1, Math.min(MAX_PRESETS, Number(patchId)));
    const stored = demoBank.get(id);
    if (stored) {
      appState = deepClone(stored);
    } else {
      appState = createDefaultState(id, 'Init Patch');
    }
    appState.revision = (appState.revision || 0) + 1;
    renderPresetSelector();
    renderAllControls();
  }

  function applyLocalToggleSw(index) {
    const sw = (appState.footswitches || [])[index];
    if (!sw) {
      return;
    }
    if (sw.target === 'system.patch_prev') {
      const prev = appState.patch_id > 1 ? appState.patch_id - 1 : MAX_PRESETS;
      applyLocalPatchSelect(prev);
      return;
    }
    if (sw.target === 'system.patch_next') {
      const next = appState.patch_id < MAX_PRESETS ? appState.patch_id + 1 : 1;
      applyLocalPatchSelect(next);
      return;
    }
    if (sw.target === 'system.tuner') {
      sysState.tuner_active = !sysState.tuner_active;
      setTunerModalOpen(sysState.tuner_active);
      renderAllControls();
      return;
    }
    if (sw.target === 'bypass') {
      applyLocalParam('bypass', !appState.bypass);
      return;
    }
    const current = Boolean(getByPath(appState, sw.target));
    applyLocalParam(sw.target, !current);
  }

  function startDemoMeters() {
    if (demoMeterTimer !== null) {
      return;
    }
    let phase = 0;
    demoMeterTimer = window.setInterval(() => {
      phase += 0.16;
      const muted1 = appState.ch1.mute || appState.bypass;
      const muted2 = appState.ch2.mute;
      const muted3 = appState.ch3.mute;

      const in1 = muted1 ? -96 : -18 + Math.sin(phase) * 9 + (Math.random() - 0.5) * 4;
      const in2 = muted2 ? -96 : -28 + Math.sin(phase * 0.7 + 1) * 7 + (Math.random() - 0.5) * 3;
      const in3 = muted3 ? -96 : -32 + Math.cos(phase * 0.5) * 6;
      const masterGain = Number(appState.master.output_level_db || -6);
      const outBase = appState.bypass ? in1 : Math.max(in1, in2 - 4, in3 - 6) + masterGain * 0.35;
      const outL = Math.max(-96, Math.min(-0.5, outBase + (Math.random() - 0.5) * 2));
      const outR = Math.max(-96, Math.min(-0.5, outBase + (Math.random() - 0.5) * 2));

      const cents = Math.round(Math.sin(phase * 0.35) * 14);
      const freq = 440 * Math.pow(2, cents / 1200);

      renderMeterFrame({
        type: 'meter',
        ts_ms: Date.now(),
        in_db: [in1, in2, in3],
        out_db: [outL, outR],
        clip_mask: 0,
        tuner: {
          valid: !muted1,
          note: 69,
          cents,
          freq_hz: freq
        },
        sys: {
          cpu_pct: 31 + Math.round(Math.sin(phase * 0.2) * 4),
          temp_c: 47.4 + Math.sin(phase * 0.1) * 0.4,
          xrun: 0
        }
      });
    }, 50); // 20 Hz
  }

  function stopDemoMeters() {
    if (demoMeterTimer !== null) {
      window.clearInterval(demoMeterTimer);
      demoMeterTimer = null;
    }
  }

  // ==================== WebSocket Client (PROTOCOL.md 2.1) ====================
  function sendWsMessage(payload) {
    if (ws && ws.readyState === WebSocket.OPEN) {
      ws.send(JSON.stringify(payload));
      return true;
    }
    return false;
  }

  function sendSetParam(path, value) {
    const msg = {
      type: 'set_param',
      req_id: nextReqId(),
      path,
      value
    };
    if (!sendWsMessage(msg)) {
      applyLocalParam(path, value);
    }
  }

  function sendSetParamThrottled(path, value) {
    pendingValues.set(path, value);
    if (throttleTimers.has(path)) {
      return;
    }
    sendSetParam(path, value);
    const timer = window.setTimeout(() => {
      throttleTimers.delete(path);
      if (pendingValues.has(path)) {
        const latest = pendingValues.get(path);
        pendingValues.delete(path);
        sendSetParam(path, latest);
      }
    }, SLIDER_THROTTLE_MS);
    throttleTimers.set(path, timer);
  }

  function flushSetParam(path, value) {
    if (throttleTimers.has(path)) {
      window.clearTimeout(throttleTimers.get(path));
      throttleTimers.delete(path);
    }
    pendingValues.delete(path);
    sendSetParam(path, value);
  }

  function sendSelectPatch(patchId) {
    const id = Math.max(1, Math.min(MAX_PRESETS, Number(patchId)));
    const msg = {
      type: 'select_patch',
      req_id: nextReqId(),
      patch_id: id
    };
    if (!sendWsMessage(msg)) {
      applyLocalPatchSelect(id);
    }
  }

  function sendToggleSw(index) {
    const idx = Math.max(0, Math.min(7, Number(index)));
    const msg = {
      type: 'toggle_sw',
      req_id: nextReqId(),
      index: idx
    };
    if (!sendWsMessage(msg)) {
      applyLocalToggleSw(idx);
    }
  }

  function handleWsMessage(raw) {
    let msg;
    try {
      msg = JSON.parse(raw);
    } catch (_) {
      return;
    }

    if (msg.type === 'state_snapshot') {
      if (msg.state && typeof msg.state === 'object') {
        appState = msg.state;
        if (appState.patch_id && appState.name) {
          presetIndex.set(appState.patch_id, appState.name);
        }
      }
      if (msg.system && typeof msg.system === 'object') {
        sysState = Object.assign({}, sysState, msg.system);
      }
      renderPresetSelector();
      renderAllControls();
      return;
    }

    if (msg.type === 'meter') {
      renderMeterFrame(msg);
      return;
    }

    if (msg.type === 'error') {
      const code = msg.code || 'ERROR';
      const detail = msg.message || 'Request rejected';
      showToast('[' + code + '] ' + detail, 'error');
    }
  }

  function connectWebSocket() {
    if (window.location.protocol === 'file:' || !window.location.host) {
      setConnectionMode('demo');
      showToast('Offline Demo Mode active (standalone preview)', 'info');
      return;
    }

    if (reconnectTimer !== null) {
      window.clearTimeout(reconnectTimer);
      reconnectTimer = null;
    }

    if (ws) {
      try {
        ws.close();
      } catch (_) {
        // ignore
      }
      ws = null;
    }

    setConnectionMode('reconnecting');
    const wsProto = window.location.protocol === 'https:' ? 'wss:' : 'ws:';
    const wsUrl = wsProto + '//' + window.location.host + '/ws';

    try {
      ws = new WebSocket(wsUrl);
    } catch (_) {
      enterDemoFallback();
      return;
    }

    let opened = false;
    ws.addEventListener('open', () => {
      opened = true;
      reconnectAttempt = 0;
      setConnectionMode('live');
      fetchPresets();
    });

    ws.addEventListener('message', (event) => {
      handleWsMessage(event.data);
    });

    ws.addEventListener('close', () => {
      ws = null;
      if (!opened && reconnectAttempt === 0) {
        enterDemoFallback();
        return;
      }
      scheduleReconnect();
    });

    ws.addEventListener('error', () => {
      // close event handles fallback/backoff
    });
  }

  function enterDemoFallback() {
    setConnectionMode('demo');
    showToast('migry-ctrl unreachable — running in Demo Mode', 'info');
    scheduleReconnect(true);
  }

  function scheduleReconnect(silent = false) {
    reconnectAttempt += 1;
    const delay = Math.min(10000, Math.round(1000 * Math.pow(1.5, reconnectAttempt - 1)));
    if (!silent) {
      setConnectionMode('reconnecting');
    }
    reconnectTimer = window.setTimeout(() => {
      reconnectTimer = null;
      if (mode !== 'live') {
        connectWebSocket();
      }
    }, delay);
  }

  // ==================== REST API Client (PROTOCOL.md 2.2) ====================
  async function fetchPresets() {
    if (mode !== 'live') {
      renderPresetSelector();
      return;
    }
    try {
      const resp = await fetch('/api/presets', { method: 'GET' });
      if (!resp.ok) {
        throw new Error('HTTP ' + resp.status);
      }
      const data = await resp.json();
      if (Array.isArray(data.presets)) {
        presetIndex.clear();
        data.presets.forEach((p) => {
          if (p && p.patch_id) {
            presetIndex.set(Number(p.patch_id), p.name || 'Init Patch');
          }
        });
      }
      renderPresetSelector();
    } catch (err) {
      showToast('Failed to load presets: ' + err.message, 'error');
    }
  }

  async function saveCurrentPreset() {
    const id = Math.max(1, Math.min(MAX_PRESETS, Number(appState.patch_id || 1)));
    const trimmed = truncateUtf8((dom.presetName.value || '').trim() || 'Init Patch', MAX_NAME_BYTES);
    dom.presetName.value = trimmed;

    if (mode !== 'live') {
      appState.name = trimmed;
      appState.revision = (appState.revision || 0) + 1;
      demoBank.set(id, deepClone(appState));
      presetIndex.set(id, trimmed);
      renderPresetSelector();
      renderAllControls();
      showToast('Saved preset ' + pad3(id) + ' "' + trimmed + '" (Demo)', 'ok');
      return;
    }

    try {
      const resp = await fetch('/api/presets/' + id + '/save', {
        method: 'POST',
        headers: { 'Content-Type': 'application/json' },
        body: JSON.stringify({ name: trimmed })
      });
      if (!resp.ok) {
        const errText = await resp.text();
        throw new Error(errText || ('HTTP ' + resp.status));
      }
      const data = await resp.json();
      presetIndex.set(id, data.name || trimmed);
      renderPresetSelector();
      showToast('Saved preset ' + pad3(id) + ' "' + (data.name || trimmed) + '"', 'ok');
    } catch (err) {
      showToast('Preset save failed: ' + err.message, 'error');
    }
  }

  async function uploadAssetFile(kind, file) {
    if (!file) {
      return;
    }
    const isNam = kind === 'nam';
    const expectedExt = isNam ? '.nam' : '.wav';
    const maxBytes = isNam ? MAX_NAM_BYTES : MAX_IR_BYTES;
    const lower = file.name.toLowerCase();

    if (!lower.endsWith(expectedExt)) {
      showToast('Invalid file type: expected ' + expectedExt, 'error');
      return;
    }
    if (file.size > maxBytes) {
      showToast('File too large (max ' + (maxBytes / (1024 * 1024)) + ' MB)', 'error');
      return;
    }

    const sanitized = file.name.replace(/[^a-zA-Z0-9._-]/g, '_');

    if (mode !== 'live') {
      const targetSelect = isNam ? dom.namSelect : dom.irSelect;
      const paramPath = isNam ? 'ch1.nam.file' : 'ch1.ir.file';
      ensureSelectOption(targetSelect, sanitized);
      sendSetParam(paramPath, sanitized);
      showToast('Loaded ' + sanitized + ' (Demo)', 'ok');
      return;
    }

    const endpoint = isNam ? '/api/files/nam' : '/api/files/ir';
    const form = new FormData();
    form.append('file', file, file.name);

    try {
      showToast('Uploading ' + file.name + '...', 'info');
      const resp = await fetch(endpoint, { method: 'POST', body: form });
      if (!resp.ok) {
        const errText = await resp.text();
        throw new Error(errText || ('HTTP ' + resp.status));
      }
      const data = await resp.json();
      const uploadedName = data.file || sanitized;
      const targetSelect = isNam ? dom.namSelect : dom.irSelect;
      const paramPath = isNam ? 'ch1.nam.file' : 'ch1.ir.file';
      ensureSelectOption(targetSelect, uploadedName);
      sendSetParam(paramPath, uploadedName);
      showToast('Uploaded & selected ' + uploadedName, 'ok');
    } catch (err) {
      showToast('Upload failed: ' + err.message, 'error');
    }
  }

  // ==================== UI Event Binding ====================
  function setTunerModalOpen(open) {
    dom.tunerModal.hidden = !open;
  }

  function bindUiEvents() {
    // Tab switching
    const tabButtons = document.querySelectorAll('.tab-btn');
    const tabPanels = document.querySelectorAll('.tab-panel');
    tabButtons.forEach((btn) => {
      btn.addEventListener('click', () => {
        const target = btn.dataset.tab;
        tabButtons.forEach((b) => {
          const active = b === btn;
          b.classList.toggle('is-active', active);
          b.setAttribute('aria-selected', String(active));
        });
        tabPanels.forEach((panel) => {
          const active = panel.id === 'panel-' + target;
          panel.classList.toggle('is-active', active);
          panel.hidden = !active;
        });
      });
    });

    // Connection pill click -> retry live connection
    dom.connPill.addEventListener('click', () => {
      if (window.location.protocol === 'file:') {
        showToast('Open via migry.local or 192.168.4.1 for LIVE mode', 'info');
        return;
      }
      reconnectAttempt = 0;
      connectWebSocket();
    });

    // Header actions
    dom.btnBypass.addEventListener('click', () => {
      sendSetParam('bypass', !appState.bypass);
    });

    dom.btnTuner.addEventListener('click', () => {
      const next = !sysState.tuner_active;
      sysState.tuner_active = next;
      setTunerModalOpen(next);
      sendSetParam('system.tuner', next);
    });

    dom.tunerBar.addEventListener('click', () => {
      setTunerModalOpen(true);
    });
    dom.tunerBar.addEventListener('keydown', (e) => {
      if (e.key === 'Enter' || e.key === ' ') {
        e.preventDefault();
        setTunerModalOpen(true);
      }
    });

    dom.btnCloseTuner.addEventListener('click', () => {
      setTunerModalOpen(false);
    });
    dom.tunerModal.addEventListener('click', (e) => {
      if (e.target === dom.tunerModal) {
        setTunerModalOpen(false);
      }
    });

    // Preset selection & save
    dom.presetSelect.addEventListener('change', () => {
      sendSelectPatch(Number(dom.presetSelect.value));
    });

    dom.btnPatchPrev.addEventListener('click', () => {
      const prev = appState.patch_id > 1 ? appState.patch_id - 1 : MAX_PRESETS;
      sendSelectPatch(prev);
    });

    dom.btnPatchNext.addEventListener('click', () => {
      const next = appState.patch_id < MAX_PRESETS ? appState.patch_id + 1 : 1;
      sendSelectPatch(next);
    });

    dom.btnSavePreset.addEventListener('click', () => {
      saveCurrentPreset();
    });

    dom.presetName.addEventListener('keydown', (e) => {
      if (e.key === 'Enter') {
        e.preventDefault();
        saveCurrentPreset();
      }
    });

    // Clip LED reset on click
    dom.clipLeds.forEach((led, idx) => {
      led.addEventListener('click', () => {
        clipLatched[idx] = false;
        led.classList.remove('is-clipped');
      });
    });

    // Generic parameter controls
    const controls = document.querySelectorAll('[data-param]');
    controls.forEach((el) => {
      const path = el.dataset.param;
      const unit = el.dataset.unit || '';

      if (el.type === 'checkbox') {
        el.addEventListener('change', () => {
          sendSetParam(path, el.checked);
        });
      } else if (el.type === 'range') {
        const updateOutput = (numVal) => {
          const out = document.querySelector('[data-output="' + path + '"]');
          if (out) {
            out.textContent = formatParamValue(numVal, unit);
          }
        };

        el.addEventListener('pointerdown', () => {
          activeDragPath = path;
        });
        const releaseDrag = () => {
          if (activeDragPath === path) {
            activeDragPath = null;
          }
        };
        el.addEventListener('pointerup', releaseDrag);
        el.addEventListener('pointercancel', releaseDrag);

        el.addEventListener('input', () => {
          const val = Number(el.value);
          updateOutput(val);
          sendSetParamThrottled(path, val);
        });

        el.addEventListener('change', () => {
          releaseDrag();
          const val = Number(el.value);
          updateOutput(val);
          flushSetParam(path, val);
        });
      } else if (el.tagName === 'SELECT') {
        el.addEventListener('change', () => {
          const val = el.dataset.type === 'number' ? Number(el.value) : el.value;
          sendSetParam(path, val);
        });
      }
    });

    // File uploads
    dom.uploadNam.addEventListener('change', () => {
      const file = dom.uploadNam.files && dom.uploadNam.files[0];
      uploadAssetFile('nam', file);
      dom.uploadNam.value = '';
    });

    dom.uploadIr.addEventListener('change', () => {
      const file = dom.uploadIr.files && dom.uploadIr.files[0];
      uploadAssetFile('ir', file);
      dom.uploadIr.value = '';
    });
  }

  function registerServiceWorker() {
    if ('serviceWorker' in navigator && (window.location.protocol === 'http:' || window.location.protocol === 'https:')) {
      window.addEventListener('load', () => {
        navigator.serviceWorker.register('./sw.js').catch(() => {
          // Non-fatal on local HTTP without secure context
        });
      });
    }
  }

  function init() {
    initFileSelectors();
    renderPresetSelector();
    renderAllControls();
    bindUiEvents();
    registerServiceWorker();
    connectWebSocket();
  }

  init();
})();
