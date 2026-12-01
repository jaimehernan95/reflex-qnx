#!/bin/sh
# Runs natively inside the QNX 8.0 target (QEMU x86_64 or Raspberry Pi 5)
set -e

DIR="/data/home/qnxuser/reflex"
if [ ! -d "$DIR" ]; then
    DIR="$(pwd)"
fi

echo "[ReflexOS] Stopping any previous instances on QNX 8.0..."
slay -f telemetry-bridge 2>/dev/null || true
slay -f cpu-storm-hog 2>/dev/null || true
slay -f ai-surgical-planner 2>/dev/null || true
slay -f dev-surgical-sensor 2>/dev/null || true
slay -f reflex-safety-core 2>/dev/null || true
sleep 1

if command -v gns >/dev/null 2>&1; then
    pidin arg | grep -q " gns" || gns &
fi

echo "[ReflexOS] 1/5 Launching reflex-safety-core (SCHED_FIFO prio 63 + mlockall + /reflex_shm)..."
"$DIR/reflex-safety-core" > /tmp/reflex_safety.log 2>&1 &
sleep 1

echo "[ReflexOS] 2/5 Mounting /dev/surgical_sensor Resource Manager (SCHED_FIFO prio 55)..."
"$DIR/dev-surgical-sensor" > /tmp/dev_sensor.log 2>&1 &
if command -v waitfor >/dev/null 2>&1; then
    waitfor /dev/surgical_sensor 5 || true
else
    sleep 1
fi

echo "[ReflexOS] 3/5 Launching ai-surgical-planner (SCHED_RR prio 20 Kalman + Neural Policy)..."
"$DIR/ai-surgical-planner" > /tmp/ai_planner.log 2>&1 &

echo "[ReflexOS] 4/5 Launching cpu-storm-hog (SCHED_RR prio 10 + Empirical Stall Probe)..."
"$DIR/cpu-storm-hog" > /tmp/cpu_hog.log 2>&1 &

echo "[ReflexOS] 5/5 Launching telemetry-bridge on TCP :7070 (SCHED_RR prio 15)..."
"$DIR/telemetry-bridge" > /tmp/telemetry_bridge.log 2>&1 &
sleep 1

echo "=================================================================="
echo " QNX 8.0 Live Verification (uname -a, /dev/surgical_sensor, pidin):"
uname -a
ls -l /dev/surgical_sensor /dev/shmem/reflex_shm 2>/dev/null || ls -l /dev/surgical_sensor
cat /dev/surgical_sensor
pidin | grep -E "pid|reflex|surgical|storm|telemetry"
echo "=================================================================="
