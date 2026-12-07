#!/usr/bin/env node
/**
 * ReflexOS — Interactive Surgical Workstation & QNX 8.0 Simplex Bridge
 * File: dashboard/server.mjs
 */

import http from 'node:http';
import net from 'node:net';
import fs from 'node:fs';
import path from 'node:path';
import { fileURLToPath } from 'node:url';

const __dirname = path.dirname(fileURLToPath(import.meta.url));
const PUBLIC_DIR = path.join(__dirname, 'public');
const HTTP_PORT = Number(process.env.PORT || 3000);
const QNX_HOST = process.env.QNX_HOST || '127.0.0.1';
const QNX_PORT = Number(process.env.QNX_PORT || 7070);

let qnxSocket = null;
let qnxConnected = false;
let rxBuffer = '';
let latestTelemetry = null;
const sseClients = new Set();
const benchmarkHistory = [];

function broadcastSSE(payloadObj) {
  const frame = `data: ${JSON.stringify(payloadObj)}\n\n`;
  for (const res of sseClients) {
    res.write(frame);
  }
}

function connectToQnxTarget() {
  if (qnxSocket) return;
  const sock = new net.Socket();
  qnxSocket = sock;

  sock.connect(QNX_PORT, QNX_HOST, () => {
    qnxConnected = true;
    console.log(`[ReflexOS Host] Connected to live QNX 8.0 target at ${QNX_HOST}:${QNX_PORT}`);
  });

  sock.on('data', (chunk) => {
    rxBuffer += chunk.toString('utf8');
    let nlIndex;
    while ((nlIndex = rxBuffer.indexOf('\n')) !== -1) {
      const line = rxBuffer.slice(0, nlIndex).trim();
      rxBuffer = rxBuffer.slice(nlIndex + 1);
      if (!line) continue;
      try {
        const parsed = JSON.parse(line);
        parsed.live_qnx = true;
        parsed.host_ts = Date.now();
        latestTelemetry = parsed;

        benchmarkHistory.push({
          ts: parsed.host_ts,
          uptime_ticks: parsed.uptime_ticks,
          op_mode: parsed.op_mode,
          force_mn: parsed.force_mn,
          arm_state: parsed.arm_state,
          ai_vel_um_s: parsed.ai_vel_um_s,
          vel_um_s: parsed.vel_um_s,
          ai_vetoes: parsed.ai_vetoes,
          gpos_perf: parsed.gpos_perf,
          reflex_ns: parsed.reflex_ns,
          jitter_ns: parsed.jitter_ns,
          p99_jitter_ns: parsed.p99_jitter_ns,
          ipc_rtt_ns: parsed.ipc_rtt_ns,
          storm: parsed.storm
        });
        if (benchmarkHistory.length > 800) benchmarkHistory.shift();

        broadcastSSE(parsed);
      } catch {
        // Ignore partial frames
      }
    }
  });

  const cleanup = () => {
    if (qnxConnected) {
      console.log(`[ReflexOS Host] Disconnected from QNX 8.0 target (${QNX_HOST}:${QNX_PORT}), retrying...`);
    }
    qnxConnected = false;
    qnxSocket = null;
    rxBuffer = '';
  };

  sock.on('error', cleanup);
  sock.on('close', cleanup);
}

setInterval(connectToQnxTarget, 1200);
connectToQnxTarget();

/* Standby Preview Physics when QEMU TCP :7070 is not yet booted */
let simTicks = 0;
let simOpMode = 0; // 0 = AI, 1 = Teleop
let simTremorOn = 1;
let simGoalX = 5000;
let simGoalY = 6200;
let lpfX = 5000;
let lpfY = 6200;
let simTipX = 5000;
let simDepthUm = 2800;
let simVelUmS = 1450;
let simState = 0;
let simHalts = 0;
let simStorm = 0;
let simPendingSpike = 0;
let simPeakForce = 950;
let simRogueTicks = 0;
let simAiVetoes = 0;
let simGposY = 2800;
let simGposStallTicks = 0;
let simGposStallMs = 18;
let simGposPerf = 0;
let simGposBreached = false;

setInterval(() => {
  if (qnxConnected) return;
  simTicks += 40;
  const tSec = simTicks * 0.001;
  const phase = simTicks * 0.0028;

  // Synthesize 10.5 Hz physiological hand tremor in Teleop mode
  let tremX = 0;
  let tremY = 0;
  if (simOpMode === 1 && simTremorOn) {
    tremX = 350 * Math.sin(2 * Math.PI * 10.5 * tSec) + 140 * Math.cos(2 * Math.PI * 8.2 * tSec);
    tremY = 360 * Math.cos(2 * Math.PI * 10.5 * tSec) + 130 * Math.sin(2 * Math.PI * 11.8 * tSec);
  }
  const rawX = Math.round(simGoalX + tremX);
  const rawY = Math.round(simGoalY + tremY);
  lpfX += 0.24 * (rawX - lpfX);
  lpfY += 0.24 * (rawY - lpfY);
  const tremorRejUm = Math.round(Math.abs(rawY - lpfY));

  if (simOpMode === 1 && simRogueTicks === 0) {
    simTipX = Math.round(lpfX);
  } else {
    simTipX = Math.round(5000 + 3500 * Math.sin(phase));
  }

  simDepthUm = Math.max(1200, Math.round(simDepthUm + simVelUmS * 0.04));

  let forceMn = 360 + (simDepthUm > 4000 ? Math.round((simDepthUm - 4000) * 0.24) : 0);
  if (simPendingSpike > 0) {
    forceMn = simPendingSpike;
    simPendingSpike = 0;
  }
  if (forceMn > simPeakForce) simPeakForce = forceMn;

  const isRogue = simRogueTicks > 0 ? 1 : 0;
  if (simRogueTicks > 0) simRogueTicks--;

  let desiredVel;
  if (isRogue) {
    desiredVel = 14500;
  } else if (simOpMode === 1) {
    desiredVel = Math.max(-6500, Math.min(6500, Math.round((lpfY - simDepthUm) * 6.5)));
  } else {
    desiredVel = Math.round(1650 - Math.max(0, simDepthUm - 4000) * 0.09);
  }

  const hUm = 10800 - simDepthUm;

  if (simState === 2) {
    if (simDepthUm <= 1500) {
      simState = 3;
      simVelUmS = 0;
    } else {
      simVelUmS = -9000;
    }
  } else if (simState === 3) {
    simVelUmS = 0;
  } else if (forceMn >= 2500) {
    simState = 2;
    simVelUmS = -9000;
    simHalts++;
    simGposStallTicks = simStorm ? 14 : 9;
    simGposStallMs = simStorm ? 26 : 18;
  } else if (isRogue && hUm <= 3800) {
    simState = 2;
    simVelUmS = -9000;
    simHalts++;
    simAiVetoes++;
  } else {
    let vCbfMax = hUm > 0 ? Math.round(hUm * 0.85) : -400;
    if (simOpMode === 0) vCbfMax = Math.min(2600, vCbfMax);
    if (forceMn >= 1800) vCbfMax = Math.min(vCbfMax, 380);

    if (desiredVel > vCbfMax) {
      simVelUmS = vCbfMax;
      simState = 1;
      if (desiredVel > 4500 && isRogue) simAiVetoes++;
    } else {
      simVelUmS = desiredVel;
      simState = 0;
      if (simOpMode === 0 && simDepthUm >= 9800) simDepthUm = 2600;
    }
  }

  // Parallel Non-RTOS Comparison Twin
  if (simGposStallTicks > 0) {
    const plunge = desiredVel > 3500 ? desiredVel : 13500;
    simGposY = Math.min(13500, Math.round(simGposY + plunge * 0.05));
    simGposStallTicks--;
    if (simGposY >= 12000 && !simGposBreached) {
      simGposPerf++;
      simGposBreached = true;
    }
  } else if (!simGposBreached) {
    if (simOpMode === 1 && rawY > 10800) {
      simGposY = Math.min(13500, rawY);
      if (simGposY >= 12000) {
        simGposPerf++;
        simGposBreached = true;
      }
    } else {
      simGposY = simDepthUm;
    }
  }

  const previewFrame = {
    source: 'STANDBY_SIMULATOR_AWAITING_QEMU_7070',
    live_qnx: false,
    arch: 'x86_64',
    uptime_ticks: simTicks,
    cps: 2300000000,
    op_mode: simOpMode,
    tremor_on: simTremorOn,
    raw_x_um: rawX,
    raw_y_um: rawY,
    tremor_rej_um: tremorRejUm,
    force_mn: forceMn,
    peak_force_mn: simPeakForce,
    tip_x_um: simTipX,
    tip_y_um: simDepthUm,
    vel_um_s: simVelUmS,
    arm_state: simState,
    halts: simHalts,
    gpos_y_um: simGposY,
    gpos_stall_ms: simGposStallMs,
    gpos_perf: simGposPerf,
    ai_vel_um_s: desiredVel,
    ai_stiff: Math.round(235 + 18 * Math.sin(phase * 3)),
    cbf_margin_um: hUm,
    ai_rogue: isRogue,
    ai_vetoes: simAiVetoes,
    reflex_ns: simStorm ? 13800 : 8100,
    min_reflex_ns: 5900,
    max_reflex_ns: simStorm ? 25400 : 15200,
    jitter_ns: Math.round((Math.random() - 0.5) * (simStorm ? 18000 : 6800)),
    p99_jitter_ns: simStorm ? 17900 : 6700,
    max_jitter_ns: simStorm ? 28400 : 10900,
    ipc_count: simTicks * 3,
    ipc_rtt_ns: simStorm ? 2900 : 1850,
    storm: simStorm,
    hog_threads: simStorm ? 4 : 0,
    hog_iters: simStorm ? simTicks * 820 : 0,
    host_ts: Date.now()
  };

  latestTelemetry = previewFrame;
  broadcastSSE(previewFrame);
}, 40);

function sendCommandToTarget(cmdLine) {
  if (qnxConnected && qnxSocket) {
    qnxSocket.write(`${cmdLine.trim()}\n`);
    return { sent_to_qnx: true, command: cmdLine.trim() };
  }
  const parts = cmdLine.trim().split(/\s+/);
  if (parts[0] === 'TELEOP') {
    simOpMode = 1;
    simGoalX = Math.max(800, Math.min(9200, Number(parts[1]) || 5000));
    simGoalY = Math.max(1200, Math.min(13500, Number(parts[2]) || 6000));
    simTremorOn = Number(parts[3] ?? 1) ? 1 : 0;
    if (simGoalY <= 10800) simGposBreached = false;
    if (simState === 3) simState = 0;
  } else if (parts[0] === 'MODE') {
    simOpMode = Number(parts[1]) ? 1 : 0;
    if (simState === 3) simState = 0;
  } else if (parts[0] === 'SPIKE') {
    simPendingSpike = Number(parts[1]) || 8500;
  } else if (parts[0] === 'AI_ROGUE') {
    if (simState === 2 || simState === 3) {
      simState = 0;
      simDepthUm = 5200;
    }
    simGposBreached = false;
    simGposStallTicks = simStorm ? 15 : 10;
    simGposStallMs = simStorm ? 28 : 18;
    simRogueTicks = 50;
  } else if (parts[0] === 'RESET') {
    simState = 0;
    simVelUmS = 1400;
    simRogueTicks = 0;
    simPeakForce = 800;
    simGposBreached = false;
    simGposStallTicks = 0;
    simGposY = simDepthUm;
  } else if (parts[0] === 'STORM') {
    simStorm = Number(parts[1]) ? 1 : 0;
  }
  return { sent_to_qnx: false, command: cmdLine.trim() };
}

const MIME_TYPES = {
  '.html': 'text/html; charset=utf-8',
  '.css': 'text/css; charset=utf-8',
  '.js': 'application/javascript; charset=utf-8',
  '.json': 'application/json; charset=utf-8',
  '.svg': 'image/svg+xml'
};

const server = http.createServer((req, res) => {
  const url = new URL(req.url, `http://${req.headers.host || 'localhost'}`);

  if (url.pathname === '/healthz') {
    res.writeHead(200, { 'Content-Type': 'application/json' });
    res.end(
      JSON.stringify({
        status: 'ok',
        service: 'reflex-qnx-workstation',
        qnx_connected: qnxConnected,
        mode: qnxConnected ? 'live_qnx_8.0' : 'demo_sandbox'
      })
    );
    return;
  }

  if (url.pathname === '/api/stream') {
    res.writeHead(200, {
      'Content-Type': 'text/event-stream',
      'Cache-Control': 'no-cache, no-transform',
      Connection: 'keep-alive',
      'Access-Control-Allow-Origin': '*'
    });
    if (latestTelemetry) {
      res.write(`data: ${JSON.stringify(latestTelemetry)}\n\n`);
    }
    sseClients.add(res);
    req.on('close', () => sseClients.delete(res));
    return;
  }

  if (url.pathname === '/api/cmd' && req.method === 'POST') {
    let body = '';
    req.on('data', (c) => {
      body += c.toString('utf8');
    });
    req.on('end', () => {
      try {
        const { cmd } = JSON.parse(body || '{}');
        const result = sendCommandToTarget(String(cmd || ''));
        res.writeHead(200, { 'Content-Type': 'application/json' });
        res.end(JSON.stringify({ ok: true, ...result }));
      } catch (err) {
        res.writeHead(400, { 'Content-Type': 'application/json' });
        res.end(JSON.stringify({ ok: false, error: String(err) }));
      }
    });
    return;
  }

  if (url.pathname === '/api/csv') {
    const header =
      'timestamp_ms,uptime_ticks,op_mode,force_mn,arm_state,ai_vel_um_s,qnx_vel_um_s,ai_vetoes,non_rtos_perforations,reflex_ns,jitter_ns,p99_jitter_ns,ipc_rtt_ns,cpu_storm\n';
    const rows = benchmarkHistory
      .map(
        (r) =>
          `${r.ts},${r.uptime_ticks},${r.op_mode},${r.force_mn},${r.arm_state},${r.ai_vel_um_s},${r.vel_um_s},${r.ai_vetoes},${r.gpos_perf},${r.reflex_ns},${r.jitter_ns},${r.p99_jitter_ns},${r.ipc_rtt_ns},${r.storm}`
      )
      .join('\n');
    res.writeHead(200, {
      'Content-Type': 'text/csv',
      'Content-Disposition': 'attachment; filename="qnx800_reflex_telemetry.csv"'
    });
    res.end(header + rows + '\n');
    return;
  }

  const relPath = url.pathname === '/' ? 'index.html' : url.pathname.replace(/^\/+/, '');
  const safePath = path.normalize(path.join(PUBLIC_DIR, relPath));
  if (!safePath.startsWith(PUBLIC_DIR) || !fs.existsSync(safePath) || fs.statSync(safePath).isDirectory()) {
    res.writeHead(404, { 'Content-Type': 'text/plain' });
    res.end('Not found');
    return;
  }

  const ext = path.extname(safePath);
  res.writeHead(200, { 'Content-Type': MIME_TYPES[ext] || 'application/octet-stream' });
  fs.createReadStream(safePath).pipe(res);
});

const BIND_HOST = process.env.HOST || '0.0.0.0';

server.listen(HTTP_PORT, BIND_HOST, () => {
  console.log(`====================================================================`);
  console.log(` ReflexOS Interactive Surgical Workstation at http://localhost:${HTTP_PORT}`);
  console.log(` Bridging QNX 8.0 Microkernel Target TCP ${QNX_HOST}:${QNX_PORT}`);
  console.log(`====================================================================`);
});
