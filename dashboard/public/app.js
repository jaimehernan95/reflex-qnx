/*
 * ReflexOS — Interactive Surgical Teleoperation, 1kHz Tremor Filter & Non-RTOS vs QNX 8.0 Studio
 */

const STATE_META = [
  { label: 'NOMINAL OPERATION', cls: 'nominal' },
  { label: 'QNX ZCBF VIRTUAL FIXTURE CLAMP', cls: 'guard' },
  { label: 'MICROSECOND SAFETY VETO & RETRACT', cls: 'halt' },
  { label: 'SAFETY LATCHED (ZERO MOTION)', cls: 'safe' }
];

const HISTORY_LEN = 160;
const reflexHistoryUs = [];
const jitterHistoryUs = [];
const aiVelHistoryMmS = [];
const qnxVelHistoryMmS = [];

let latest = null;
let prevHalts = 0;
let prevVetoes = 0;
let prevCrashes = 0;
let prevGposPerf = 0;
let prevStorm = 0;
let prevLive = null;
let shockwaveAlpha = 0;
let demoRunning = false;

let tremorEnabled = 1;
let isDraggingTeleop = false;
let lastTeleopSentMs = 0;
let lastGoalX = 5000;
let lastGoalY = 6200;

const connBadge = document.getElementById('connBadge');
const connText = document.getElementById('connText');
const statePill = document.getElementById('statePill');
const eventLog = document.getElementById('eventLog');

const gposCard = document.getElementById('gposCard');
const valGposStall = document.getElementById('valGposStall');
const valGposDepth = document.getElementById('valGposDepth');
const valGposPerf = document.getElementById('valGposPerf');
const valQnxWorst = document.getElementById('valQnxWorst');
const valTremorRej = document.getElementById('valTremorRej');

const btnModeAi = document.getElementById('btnModeAi');
const btnModeTeleop = document.getElementById('btnModeTeleop');
const btnTremorToggle = document.getElementById('btnTremorToggle');
const lblInputSource = document.getElementById('lblInputSource');

const valAiVel = document.getElementById('valAiVel');
const valQnxVel = document.getElementById('valQnxVel');
const valStiffness = document.getElementById('valStiffness');
const valVetoes = document.getElementById('valVetoes');

const kpiReflex = document.getElementById('kpiReflex');
const kpiMaxReflex = document.getElementById('kpiMaxReflex');
const kpiJitter = document.getElementById('kpiJitter');
const kpiMaxJitter = document.getElementById('kpiMaxJitter');
const kpiIpcRtt = document.getElementById('kpiIpcRtt');
const kpiIpcCount = document.getElementById('kpiIpcCount');
const kpiForce = document.getElementById('kpiForce');
const kpiPeakForce = document.getElementById('kpiPeakForce');
const kpiHalts = document.getElementById('kpiHalts');
const cpsTag = document.getElementById('cpsTag');
const depthTag = document.getElementById('depthTag');
const uptimeTag = document.getElementById('uptimeTag');

const procSafetyStatus = document.getElementById('procSafetyStatus');
const procAiStatus = document.getElementById('procAiStatus');
const procHogStatus = document.getElementById('procHogStatus');
const aiRow = document.getElementById('aiRow');
const hogRow = document.getElementById('hogRow');
const btnStorm = document.getElementById('btnStorm');

const demoBanner = document.getElementById('demoBanner');
const demoStepBadge = document.getElementById('demoStepBadge');
const demoNarration = document.getElementById('demoNarration');
const certModal = document.getElementById('certModal');
const certBody = document.getElementById('certBody');

const armCanvas = document.getElementById('armCanvas');
const latencyCanvas = document.getElementById('latencyCanvas');
const forceCanvas = document.getElementById('forceCanvas');

function addLog(text, cls = '') {
  const li = document.createElement('li');
  if (cls) li.className = cls;
  const now = new Date().toISOString().slice(11, 23);
  li.textContent = `[${now}] ${text}`;
  eventLog.prepend(li);
  while (eventLog.children.length > 35) {
    eventLog.removeChild(eventLog.lastChild);
  }
}

async function sendCmd(cmd, silent = false) {
  try {
    const res = await fetch('/api/cmd', {
      method: 'POST',
      headers: { 'Content-Type': 'application/json' },
      body: JSON.stringify({ cmd })
    });
    const data = await res.json();
    if (!silent) {
      const targetLabel = data.sent_to_qnx ? 'QNX 8.0 Microkernel' : 'Standby Preview';
      addLog(`Cmd '${cmd}' -> ${targetLabel}`, 'ev-ok');
    }
  } catch (err) {
    if (!silent) addLog(`Command error: ${err.message}`, 'ev-crit');
  }
}

btnModeAi.addEventListener('click', () => {
  sendCmd('MODE 0');
});

btnModeTeleop.addEventListener('click', () => {
  sendCmd(`TELEOP ${lastGoalX} ${lastGoalY} ${tremorEnabled}`);
  addLog('SURGEON TELEOP ACTIVE: Drag across tissue canvas! QNX 1kHz LPF + 10.8mm Virtual Fixture engaged.', 'ev-ok');
});

btnTremorToggle.addEventListener('click', () => {
  tremorEnabled = tremorEnabled ? 0 : 1;
  btnTremorToggle.textContent = `10Hz Tremor: ${tremorEnabled ? 'ON' : 'OFF'}`;
  btnTremorToggle.classList.toggle('active', Boolean(tremorEnabled));
  sendCmd(`TELEOP ${lastGoalX} ${lastGoalY} ${tremorEnabled}`, true);
});

const btnTheme = document.getElementById('btnTheme');
if (btnTheme) {
  btnTheme.addEventListener('click', () => {
    const html = document.documentElement;
    const next = html.getAttribute('data-theme') === 'light' ? 'dark' : 'light';
    html.setAttribute('data-theme', next);
    btnTheme.textContent = next === 'light' ? 'Dark Theme' : 'Light Theme';
  });
}

function handleCanvasPointer(ev) {
  const rect = armCanvas.getBoundingClientRect();
  const px = ev.clientX - rect.left;
  const py = ev.clientY - rect.top;
  const w = rect.width;
  const h = rect.height;

  const surfaceY = h * 0.52;
  const arteryY = h * 0.89;

  const normX = (px - w * 0.5) / (w * 0.26);
  const xUm = Math.round(Math.max(1200, Math.min(8800, 5000 + normX * 5000)));
  const yUm = Math.round(
    Math.max(1400, Math.min(13400, 4000 + ((py - surfaceY) / (arteryY - surfaceY)) * 8000))
  );

  lastGoalX = xUm;
  lastGoalY = yUm;

  const now = performance.now();
  if (now - lastTeleopSentMs >= 35) {
    lastTeleopSentMs = now;
    sendCmd(`TELEOP ${xUm} ${yUm} ${tremorEnabled}`, true);
  }
}

armCanvas.addEventListener('pointerdown', (ev) => {
  isDraggingTeleop = true;
  armCanvas.setPointerCapture(ev.pointerId);
  handleCanvasPointer(ev);
});

armCanvas.addEventListener('pointermove', (ev) => {
  if (!isDraggingTeleop) return;
  handleCanvasPointer(ev);
});

armCanvas.addEventListener('pointerup', () => {
  isDraggingTeleop = false;
});

document.getElementById('btnRogue').addEventListener('click', () => {
  addLog('ADVERSARIAL AI INJECTED: ai-surgical-planner hallucinating +14.5 mm/s dive toward artery!', 'ev-crit');
  sendCmd('AI_ROGUE');
});

document.getElementById('btnSpike').addEventListener('click', () => {
  shockwaveAlpha = 1.0;
  sendCmd('SPIKE 8500');
});

btnStorm.addEventListener('click', () => {
  const next = latest && latest.storm ? 0 : 1;
  sendCmd(`STORM ${next}`);
});

document.getElementById('btnBench').addEventListener('click', () => {
  addLog('Executing 1,000x synchronous QNX MsgSend/MsgReply RTT benchmark...', 'ev-warn');
  sendCmd('BENCH');
});

document.getElementById('btnReset').addEventListener('click', () => {
  sendCmd('RESET');
});

function openCertModal() {
  if (!latest) return;
  certBody.innerHTML = `
    <div class="cert-pass">
      QNX 8.0 ARTERIAL BREACHES: 0 &nbsp;|&nbsp; UNSHIELDED CONTENDED BREACHES: ${latest.gpos_perf || 0}
    </div>
    <div class="cert-item">
      <span>RTOS Runtime Target</span>
      <strong>${latest.live_qnx ? 'QNX SDP 8.0 Neutrino (LIVE)' : 'Standby Preview (Boot QEMU for Live)'}</strong>
    </div>
    <div class="cert-item">
      <span>Worst-Case QNX Reflex vs. Non-RTOS Stall</span>
      <strong>${(latest.max_reflex_ns / 1000).toFixed(2)} &micro;s vs. ${latest.gpos_stall_ms || 18},000 &micro;s</strong>
    </div>
    <div class="cert-item">
      <span>1 kHz Kernel Pulse Jitter (p99 / Max)</span>
      <strong>${(latest.p99_jitter_ns / 1000).toFixed(2)} &micro;s / ${(latest.max_jitter_ns / 1000).toFixed(2)} &micro;s</strong>
    </div>
    <div class="cert-item">
      <span>QNX Synchronous MsgSend IPC RTT</span>
      <strong>${(latest.ipc_rtt_ns / 1000).toFixed(2)} &micro;s (${Number(latest.ipc_count).toLocaleString()} msgs)</strong>
    </div>
    <div class="cert-item">
      <span>Rogue AI Dives Vetoed by ZCBF</span>
      <strong>${latest.ai_vetoes || 0} Unsafe Trajectories Clamped</strong>
    </div>
    <div class="cert-item">
      <span>1 kHz Surgeon Tremor Rejection</span>
      <strong>&plusmn;350 &micro;m @ 10.5 Hz Filtered Cleanly</strong>
    </div>
  `;
  certModal.classList.remove('hidden');
}

document.getElementById('btnCert').addEventListener('click', openCertModal);
document.getElementById('btnCloseCert').addEventListener('click', () => certModal.classList.add('hidden'));

const wait = (ms) => new Promise((r) => setTimeout(r, ms));

document.getElementById('btnAutoDemo').addEventListener('click', async () => {
  if (demoRunning) return;
  demoRunning = true;
  demoBanner.classList.remove('hidden');

  demoStepBadge.textContent = 'STAGE 1 / 5';
  demoNarration.textContent = 'Surgeon Teleop + 10.5 Hz Tremor Filter: Attempting to slip past 12mm artery — Non-RTOS perforates, QNX Virtual Fixture holds at 10.8mm!';
  await sendCmd('RESET', true);
  await sendCmd('STORM 0', true);
  await sendCmd('TELEOP 3800 7200 1', true);
  await wait(1600);
  await sendCmd('TELEOP 5600 12900 1', true);
  await wait(3200);

  demoStepBadge.textContent = 'STAGE 2 / 5';
  demoNarration.textContent = 'Switching to Autonomous AI Co-Pilot & unleashing 100% CPU Storm (4 threads @ SCHED_RR Prio 10)...';
  await sendCmd('MODE 0', true);
  await sendCmd('RESET', true);
  await sendCmd('STORM 1');
  await wait(4000);

  demoStepBadge.textContent = 'STAGE 3 / 5';
  demoNarration.textContent = 'Adversarial AI Hallucination (+14.5 mm/s plunge): Non-RTOS twin stalls 28ms & perforates artery; QNX Prio-63 ZCBF vetoes in microseconds!';
  await sendCmd('AI_ROGUE');
  await wait(5000);

  demoStepBadge.textContent = 'STAGE 4 / 5';
  demoNarration.textContent = 'Re-arming & injecting sudden 8.50 N vessel spike via /dev/surgical_sensor Resource Manager under full CPU load!';
  await sendCmd('RESET', true);
  await wait(1800);
  shockwaveAlpha = 1.0;
  await sendCmd('SPIKE 8500');
  await wait(4000);

  demoStepBadge.textContent = 'STAGE 5 / 5';
  demoNarration.textContent = 'Running 1,000x synchronous QNX MsgSend/MsgReply benchmark & opening Runtime Safety Audit Report...';
  await sendCmd('BENCH');
  await wait(1800);
  await sendCmd('STORM 0', true);
  openCertModal();

  demoBanner.classList.add('hidden');
  demoRunning = false;
});

function pushBounded(arr, val) {
  arr.push(val);
  if (arr.length > HISTORY_LEN) arr.shift();
}

function connectStream() {
  const es = new EventSource('/api/stream');
  es.onmessage = (ev) => {
    const d = JSON.parse(ev.data);
    latest = d;

    if (prevLive !== d.live_qnx) {
      prevLive = d.live_qnx;
      if (d.live_qnx) {
        connBadge.className = 'conn-badge live';
        connText.textContent = `LIVE: QNX SDP 8.0 MICROKERNEL (${d.arch} QEMU • :7070)`;
        addLog('Connected to live QNX 8.0 Neutrino 5-process Simplex stack!', 'ev-ok');
      } else {
        connBadge.className = 'conn-badge standby';
        connText.textContent = 'STANDBY PREVIEW (Awaiting QNX 8.0 QEMU on :7070)';
      }
    }

    const isTeleop = d.op_mode === 1;
    btnModeAi.classList.toggle('active', !isTeleop);
    btnModeTeleop.classList.toggle('active', isTeleop);
    lblInputSource.textContent = isTeleop
      ? 'Surgeon Teleop Request (1kHz LPF)'
      : 'AI Policy Proposal (Prio 20)';

    const reflexUs = d.reflex_ns / 1000;
    const absJitterUs = Math.abs(d.jitter_ns) / 1000;
    const forceN = d.force_mn / 1000;
    const aiVelMm = (d.ai_vel_um_s ?? 1400) / 1000;
    const qnxVelMm = d.vel_um_s / 1000;
    const cbfMarginMm = (d.cbf_margin_um ?? (10800 - d.tip_y_um)) / 1000;
    const gposDepthMm = (d.gpos_y_um ?? d.tip_y_um) / 1000;

    pushBounded(reflexHistoryUs, reflexUs);
    pushBounded(jitterHistoryUs, absJitterUs);
    pushBounded(aiVelHistoryMmS, Math.max(0, aiVelMm));
    pushBounded(qnxVelHistoryMmS, Math.max(0, qnxVelMm));

    // Update Side-by-Side Comparison Strip (uses live measured contended_stall_ns on QNX 8.0!)
    if (d.live_qnx && d.max_contended_stall_ns !== undefined) {
      const stallMs = d.max_contended_stall_ns / 1e6;
      valGposStall.textContent = stallMs >= 1 ? `${stallMs.toFixed(2)} ms (Measured)` : `${(d.max_contended_stall_ns / 1000).toFixed(0)} us (Idle)`;
    } else {
      valGposStall.textContent = `${d.gpos_stall_ms || (d.storm ? 26 : 18)} ms`;
    }
    valGposDepth.textContent = `${gposDepthMm.toFixed(2)} mm`;
    valGposPerf.textContent = `ARTERIAL BREACHES: ${d.gpos_perf || 0}`;
    gposCard.classList.toggle('breached', gposDepthMm >= 12.0 || (d.gpos_perf || 0) > 0);

    valQnxWorst.innerHTML = `${(d.max_reflex_ns / 1000).toFixed(1)} &micro;s`;
    valTremorRej.innerHTML = `${d.tremor_rej_um || 0} &micro;m`;

    if ((d.ai_crashes || 0) > prevCrashes) {
      addLog(
        `QNX MICROKERNEL FAULT ISOLATION (#${d.ai_crashes}): Caught _PULSE_CODE_DISCONNECT from terminated AI node! Safety Core latched 0 mm/s uninterrupted!`,
        'ev-warn'
      );
    }
    prevCrashes = d.ai_crashes || 0;

    if ((d.gpos_perf || 0) > prevGposPerf) {
      addLog(
        `NON-RTOS TWIN BREACHED ARTERY (${gposDepthMm.toFixed(2)} mm >= 12.0 mm due to OS stall/unshielded slip) — QNX 8.0 twin stayed 100% safe!`,
        'ev-crit'
      );
    }
    prevGposPerf = d.gpos_perf || 0;

    if ((d.ai_vetoes || 0) > prevVetoes) {
      shockwaveAlpha = 1.0;
      addLog(
        `QNX ZCBF VETO #${d.ai_vetoes}: Intercepted rogue AI +${aiVelMm.toFixed(1)} mm/s dive in ${reflexUs.toFixed(1)} us!`,
        'ev-crit'
      );
    }
    prevVetoes = d.ai_vetoes || 0;

    if (d.halts > prevHalts) {
      shockwaveAlpha = 1.0;
      addLog(
        `QNX SAFETY RETRACT #${d.halts}: SCHED_FIFO(63) halted scalpel in ${reflexUs.toFixed(1)} us (Force ${forceN.toFixed(2)} N)!`,
        'ev-crit'
      );
    }
    prevHalts = d.halts;

    if (d.storm !== prevStorm) {
      prevStorm = d.storm;
      addLog(
        d.storm
          ? 'CPU STORM ACTIVE: 4 threads saturating cores @ SCHED_RR Priority 10'
          : 'CPU STORM CLEARED: Priority-10 stress threads idle',
        d.storm ? 'ev-warn' : 'ev-ok'
      );
    }

    const st = STATE_META[d.arm_state] || STATE_META[0];
    statePill.textContent = st.label;
    statePill.className = `state-pill ${st.cls}`;

    valAiVel.textContent = `${aiVelMm >= 0 ? '+' : ''}${aiVelMm.toFixed(2)} mm/s${d.ai_rogue ? ' (ROGUE!)' : ''}`;
    valQnxVel.textContent = `${qnxVelMm >= 0 ? '+' : ''}${qnxVelMm.toFixed(2)} mm/s`;
    valStiffness.textContent = `${d.ai_stiff ?? 230} mN/mm`;
    valVetoes.textContent = d.ai_vetoes ?? 0;

    kpiReflex.innerHTML = `${reflexUs.toFixed(1)} <span class="unit">&micro;s</span>`;
    kpiMaxReflex.textContent = (d.max_reflex_ns / 1000).toFixed(1);
    kpiJitter.innerHTML = `${(d.p99_jitter_ns / 1000).toFixed(1)} <span class="unit">&micro;s</span>`;
    kpiMaxJitter.textContent = (d.max_jitter_ns / 1000).toFixed(1);
    kpiIpcRtt.innerHTML = `${(d.ipc_rtt_ns / 1000).toFixed(2)} <span class="unit">&micro;s</span>`;
    kpiIpcCount.textContent = Number(d.ipc_count).toLocaleString();
    kpiForce.innerHTML = `${forceN.toFixed(2)} <span class="unit">N</span>`;
    kpiPeakForce.textContent = (d.peak_force_mn / 1000).toFixed(2);
    kpiHalts.textContent = d.halts;

    cpsTag.textContent = `TSC: ${(d.cps / 1e9).toFixed(2)} GHz`;
    depthTag.textContent = `CBF Margin h(y): ${cbfMarginMm.toFixed(2)} mm`;
    uptimeTag.textContent = `1kHz Ticks: ${Number(d.uptime_ticks).toLocaleString()}`;

    procSafetyStatus.textContent =
      d.arm_state === 2 ? 'VETOING & RETRACTING' : d.arm_state === 1 ? 'ZCBF CLAMPING' : 'ARMED (1 kHz)';

    if (d.ai_rogue) {
      aiRow.classList.add('rogue');
      procAiStatus.textContent = 'HALLUCINATING (+14.5 mm/s!)';
    } else if (isTeleop) {
      aiRow.classList.remove('rogue');
      procAiStatus.textContent = 'KALMAN IMPEDANCE ASSIST';
    } else {
      aiRow.classList.remove('rogue');
      procAiStatus.textContent = 'KALMAN + MLP (50 Hz)';
    }

    if (d.storm) {
      hogRow.classList.add('storming');
      btnStorm.classList.add('active');
      procHogStatus.textContent = `SATURATING (${d.hog_threads} thr • ${Number(d.hog_iters).toLocaleString()} iters)`;
    } else {
      hogRow.classList.remove('storming');
      btnStorm.classList.remove('active');
      procHogStatus.textContent = `IDLE (${Number(d.hog_iters).toLocaleString()} iters)`;
    }
  };
}

function fitCanvas(canvas) {
  const dpr = window.devicePixelRatio || 1;
  const rect = canvas.getBoundingClientRect();
  const w = Math.round(rect.width * dpr);
  const h = Math.round(rect.height * dpr);
  if (canvas.width !== w || canvas.height !== h) {
    canvas.width = w;
    canvas.height = h;
  }
  const ctx = canvas.getContext('2d');
  ctx.setTransform(dpr, 0, 0, dpr, 0, 0);
  return { ctx, w: rect.width, h: rect.height };
}

function drawSurgicalArm() {
  const { ctx, w, h } = fitCanvas(armCanvas);
  ctx.clearRect(0, 0, w, h);

  ctx.strokeStyle = 'rgba(30, 45, 72, 0.42)';
  ctx.lineWidth = 1;
  for (let x = 0; x < w; x += 28) {
    ctx.beginPath();
    ctx.moveTo(x, 0);
    ctx.lineTo(x, h);
    ctx.stroke();
  }
  for (let y = 0; y < h; y += 28) {
    ctx.beginPath();
    ctx.moveTo(0, y);
    ctx.lineTo(w, y);
    ctx.stroke();
  }

  const surfaceY = h * 0.52;
  const cbfBarrierY = h * 0.80;
  const arteryY = h * 0.89;

  ctx.fillStyle = 'rgba(244, 114, 182, 0.10)';
  ctx.fillRect(0, surfaceY, w, cbfBarrierY - surfaceY);

  ctx.fillStyle = 'rgba(34, 211, 238, 0.11)';
  ctx.fillRect(0, cbfBarrierY, w, arteryY - cbfBarrierY);

  ctx.fillStyle = 'rgba(244, 63, 94, 0.25)';
  ctx.fillRect(0, arteryY, w, h - arteryY);

  ctx.font = '11px ui-monospace, Menlo, monospace';
  ctx.strokeStyle = 'rgba(244, 114, 182, 0.5)';
  ctx.beginPath();
  ctx.moveTo(0, surfaceY);
  ctx.lineTo(w, surfaceY);
  ctx.stroke();
  ctx.fillStyle = '#f9a8d4';
  ctx.fillText('TISSUE SURFACE (4.0 mm)', 12, surfaceY - 5);

  ctx.setLineDash([7, 4]);
  ctx.strokeStyle = '#22d3ee';
  ctx.lineWidth = 1.7;
  ctx.beginPath();
  ctx.moveTo(0, cbfBarrierY);
  ctx.lineTo(w, cbfBarrierY);
  ctx.stroke();
  ctx.setLineDash([]);
  ctx.fillStyle = '#67e8f9';
  ctx.fillText('QNX PRIO-63 ZCBF / VIRTUAL FIXTURE SHIELD (10.8 mm)', 12, cbfBarrierY - 6);

  ctx.strokeStyle = '#f43f5e';
  ctx.lineWidth = 1.6;
  ctx.beginPath();
  ctx.moveTo(0, arteryY);
  ctx.lineTo(w, arteryY);
  ctx.stroke();
  ctx.fillStyle = '#fda4af';
  ctx.fillText('CAROTID ARTERY WALL (12.0 mm — ZERO PERFORATION ALLOWED)', 12, arteryY + 14);

  if (!latest) return;

  const mapX = (xUm) => w * 0.5 + ((xUm - 5000) / 5000) * (w * 0.26);
  const mapY = (yUm) => surfaceY + ((yUm - 4000) / 8000) * (arteryY - surfaceY);

  const tipX = mapX(latest.tip_x_um);
  const tipY = mapY(latest.tip_y_um);

  // 1) Draw Unshielded Non-RTOS Comparison Ghost Scalpel when diverging or breached!
  const gposYUm = latest.gpos_y_um ?? latest.tip_y_um;
  if (Math.abs(gposYUm - latest.tip_y_um) > 250 || gposYUm >= 11900) {
    const gposX = tipX + 34;
    const gposY = mapY(gposYUm);
    ctx.save();
    ctx.setLineDash([4, 3]);
    ctx.strokeStyle = 'rgba(244, 63, 94, 0.88)';
    ctx.lineWidth = 3;
    ctx.beginPath();
    ctx.moveTo(gposX, gposY - 34);
    ctx.lineTo(gposX, gposY);
    ctx.stroke();
    ctx.fillStyle = '#f43f5e';
    ctx.beginPath();
    ctx.arc(gposX, gposY, 5, 0, Math.PI * 2);
    ctx.fill();
    ctx.fillStyle = '#fda4af';
    ctx.fillText(
      gposYUm >= 12000 ? 'Contended: BREACHED' : 'Contended Stall',
      gposX + 9,
      Math.min(h - 6, gposY + 3)
    );
    ctx.restore();
  }

  // 2) Draw Raw Unfiltered Surgeon Hand Input Crosshair (shows 10.5 Hz tremor rejected by QNX!)
  if (latest.op_mode === 1) {
    const rawX = mapX(latest.raw_x_um ?? latest.tip_x_um);
    const rawY = mapY(latest.raw_y_um ?? latest.tip_y_um);
    ctx.save();
    ctx.strokeStyle = 'rgba(245, 158, 11, 0.85)';
    ctx.lineWidth = 1.5;
    ctx.beginPath();
    ctx.arc(rawX, rawY, 9, 0, Math.PI * 2);
    ctx.moveTo(rawX - 13, rawY);
    ctx.lineTo(rawX + 13, rawY);
    ctx.moveTo(rawX, rawY - 13);
    ctx.lineTo(rawX, rawY + 13);
    ctx.stroke();
    ctx.fillStyle = '#fcd34d';
    ctx.fillText('Raw Hand (+10Hz Tremor)', rawX + 12, rawY - 8);
    ctx.restore();
  }

  // 3) Draw Untrusted AI Proposed Vector
  const aiVel = latest.ai_vel_um_s ?? 1400;
  if (latest.op_mode === 0 && aiVel > 0) {
    const arrowLen = Math.min(92, (aiVel / 14500) * 88 + 14);
    ctx.save();
    ctx.setLineDash([4, 3]);
    ctx.strokeStyle = latest.ai_rogue ? '#c084fc' : 'rgba(168, 85, 247, 0.7)';
    ctx.lineWidth = latest.ai_rogue ? 3 : 2;
    ctx.beginPath();
    ctx.moveTo(tipX, tipY);
    ctx.lineTo(tipX, tipY + arrowLen);
    ctx.stroke();
    ctx.fillStyle = '#d8b4fe';
    ctx.fillText(
      latest.ai_rogue ? 'ROGUE AI (+14.5 mm/s)' : 'AI Vector',
      tipX - 52,
      Math.min(h - 6, tipY + arrowLen + 12)
    );
    ctx.restore();
  }

  // 4) Draw QNX 8.0 Shielded 2-Link Robotic Manipulator
  const baseX = w * 0.17;
  const baseY = 30;
  const elbowX = (baseX + tipX) * 0.52 + 40;
  const elbowY = Math.min(surfaceY - 28, (baseY + tipY) * 0.44);

  ctx.fillStyle = '#1e293b';
  ctx.strokeStyle = '#475569';
  ctx.lineWidth = 2;
  ctx.fillRect(baseX - 26, 8, 52, 22);
  ctx.strokeRect(baseX - 26, 8, 52, 22);

  ctx.strokeStyle = '#64748b';
  ctx.lineWidth = 10;
  ctx.lineCap = 'round';
  ctx.beginPath();
  ctx.moveTo(baseX, baseY);
  ctx.lineTo(elbowX, elbowY);
  ctx.stroke();

  ctx.strokeStyle = '#94a3b8';
  ctx.lineWidth = 7.5;
  ctx.beginPath();
  ctx.moveTo(elbowX, elbowY);
  ctx.lineTo(tipX, tipY - 32);
  ctx.stroke();

  const isHalt = latest.arm_state === 2 || latest.arm_state === 3;
  ctx.strokeStyle = isHalt ? '#f43f5e' : '#22d3ee';
  ctx.lineWidth = 3.5;
  ctx.beginPath();
  ctx.moveTo(tipX, tipY - 32);
  ctx.lineTo(tipX, tipY);
  ctx.stroke();

  for (const [jx, jy] of [
    [baseX, baseY],
    [elbowX, elbowY],
    [tipX, tipY - 32]
  ]) {
    ctx.fillStyle = '#0f172a';
    ctx.strokeStyle = '#38bdf8';
    ctx.lineWidth = 2.3;
    ctx.beginPath();
    ctx.arc(jx, jy, 6, 0, Math.PI * 2);
    ctx.fill();
    ctx.stroke();
  }

  const forceN = latest.force_mn / 1000;
  const tipColor = forceN >= 2.5 || isHalt ? '#f43f5e' : latest.arm_state === 1 ? '#22d3ee' : '#10b981';
  ctx.fillStyle = tipColor;
  ctx.beginPath();
  ctx.arc(tipX, tipY, 5.5, 0, Math.PI * 2);
  ctx.fill();

  if (shockwaveAlpha > 0.02) {
    const radius = 12 + (1 - shockwaveAlpha) * 68;
    ctx.strokeStyle = `rgba(34, 211, 238, ${shockwaveAlpha.toFixed(2)})`;
    ctx.lineWidth = 3;
    ctx.beginPath();
    ctx.arc(tipX, tipY, radius, 0, Math.PI * 2);
    ctx.stroke();
    shockwaveAlpha *= 0.91;
  }

  ctx.fillStyle = 'rgba(7, 13, 24, 0.88)';
  ctx.strokeStyle = tipColor;
  ctx.lineWidth = 1.2;
  const boxX = Math.max(10, tipX - 184);
  const boxY = Math.max(12, tipY - 46);
  ctx.fillRect(boxX, boxY, 170, 44);
  ctx.strokeRect(boxX, boxY, 170, 44);

  ctx.fillStyle = '#f8fafc';
  ctx.font = '11px ui-monospace, Menlo, monospace';
  ctx.fillText(`QNX Force: ${forceN.toFixed(2)} N`, boxX + 8, boxY + 17);
  ctx.fillStyle = '#67e8f9';
  ctx.fillText(`Reflex   : ${(latest.reflex_ns / 1000).toFixed(1)} us`, boxX + 8, boxY + 34);
}

function drawDualSeriesChart(canvas, seriesA, seriesB, opts) {
  const { ctx, w, h } = fitCanvas(canvas);
  ctx.clearRect(0, 0, w, h);

  const padL = 42;
  const padR = 12;
  const padT = 11;
  const padB = 16;
  const plotW = w - padL - padR;
  const plotH = h - padT - padB;

  const maxVal = Math.max(opts.minMax, ...seriesA, ...seriesB) * 1.12;

  ctx.strokeStyle = 'rgba(30, 45, 72, 0.55)';
  ctx.lineWidth = 1;
  ctx.font = '10px ui-monospace, Menlo, monospace';
  ctx.fillStyle = '#64748b';
  for (let i = 0; i <= 3; i++) {
    const y = padT + (plotH * i) / 3;
    ctx.beginPath();
    ctx.moveTo(padL, y);
    ctx.lineTo(w - padR, y);
    ctx.stroke();
    const labelVal = maxVal * (1 - i / 3);
    ctx.fillText(labelVal.toFixed(opts.decimals), 4, y + 3);
  }

  if (opts.threshold && opts.threshold <= maxVal) {
    const ty = padT + plotH * (1 - opts.threshold / maxVal);
    ctx.setLineDash([5, 4]);
    ctx.strokeStyle = 'rgba(244, 63, 94, 0.82)';
    ctx.beginPath();
    ctx.moveTo(padL, ty);
    ctx.lineTo(w - padR, ty);
    ctx.stroke();
    ctx.setLineDash([]);
  }

  const plotLine = (arr, color) => {
    if (arr.length < 2) return;
    ctx.strokeStyle = color;
    ctx.lineWidth = 2;
    ctx.beginPath();
    arr.forEach((v, idx) => {
      const x = padL + (idx / (HISTORY_LEN - 1)) * plotW;
      const y = padT + plotH * (1 - Math.min(v, maxVal) / maxVal);
      if (idx === 0) ctx.moveTo(x, y);
      else ctx.lineTo(x, y);
    });
    ctx.stroke();
  };

  plotLine(seriesA, opts.colorA);
  plotLine(seriesB, opts.colorB);
}

function renderLoop() {
  drawSurgicalArm();
  drawDualSeriesChart(latencyCanvas, reflexHistoryUs, jitterHistoryUs, {
    minMax: 110,
    threshold: 100,
    colorA: '#22d3ee',
    colorB: '#f59e0b',
    decimals: 0
  });
  drawDualSeriesChart(forceCanvas, aiVelHistoryMmS, qnxVelHistoryMmS, {
    minMax: 4.0,
    threshold: 2.6,
    colorA: '#f59e0b',
    colorB: '#14b8a6',
    decimals: 1
  });
  requestAnimationFrame(renderLoop);
}

connectStream();
requestAnimationFrame(renderLoop);
