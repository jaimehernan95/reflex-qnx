/*
 * ReflexOS — QNX 8.0 Deterministic Surgical Workstation & AI Runtime-Assurance Shield
 * File: target/reflex_safety_core.c
 *
 * Hardened Real-Time Implementation (QNX SDP 8.0):
 *   1. `mlockall(MCL_CURRENT | MCL_FUTURE)` locks all pages in RAM (zero page-fault jitter)
 *   2. `SCHED_FIFO` Priority 63 + Priority-Inheritance QNX Channel (`ChannelCreate`)
 *   3. Lock-free POSIX Shared Memory (`/reflex_shm` via `shm_open` + `mmap`) — ZERO blocking
 *      filesystem `fopen`/`fscanf` calls inside the real-time message/pulse loop!
 *   4. Microkernel Fault Isolation on `_PULSE_CODE_DISCONNECT`: if `ai-surgical-planner`
 *      crashes (`slay -f ai-surgical-planner`), latches SAFE HOLD (`0 um/s`) in microseconds!
 *   5. Uses real empirical `contended_stall_ns` measured from the Priority-10 probe thread.
 */

#include <stdio.h>
#include <stdlib.h>
#include <stdint.h>
#include <stdbool.h>
#include <stdatomic.h>
#include <string.h>
#include <errno.h>
#include <unistd.h>
#include <fcntl.h>
#include <pthread.h>
#include <sched.h>
#include <time.h>
#include <signal.h>
#include <math.h>
#include <inttypes.h>
#include <sys/mman.h>

#include <sys/neutrino.h>
#include <sys/syspage.h>
#include <sys/iofunc.h>
#include <sys/dispatch.h>

#include "reflex_protocol.h"

#define ENDPOINT_FILE_PATH "/tmp/reflex_safety.endpoint"
#define JITTER_WINDOW_SIZE 256

static volatile sig_atomic_t g_running = 1;

static void handle_sig(int sig) {
    (void)sig;
    g_running = 0;
}

static inline uint64_t cycles_to_ns(uint64_t delta_cycles, uint64_t cps) {
    if (cps == 0) return 0;
    uint64_t sec = delta_cycles / cps;
    uint64_t rem = delta_cycles % cps;
    return sec * 1000000000ULL + (rem * 1000000000ULL) / cps;
}

static void elevate_realtime_priority(int prio) {
    /* Lock current & future memory pages so RT safety loop never page-faults */
    if (mlockall(MCL_CURRENT | MCL_FUTURE) == -1) {
        perror("[reflex-safety-core] mlockall warning");
    }

    struct sched_param param;
    memset(&param, 0, sizeof(param));
    param.sched_priority = prio;

    if (pthread_setschedparam(pthread_self(), SCHED_FIFO, &param) != EOK) {
        int max_prio = sched_get_priority_max(SCHED_FIFO);
        param.sched_priority = (max_prio > 0 && max_prio < prio) ? max_prio : 30;
        pthread_setschedparam(pthread_self(), SCHED_FIFO, &param);
    }
}

static reflex_shm_t *init_reflex_shm(void) {
    int fd = shm_open(REFLEX_SHM_NAME, O_CREAT | O_RDWR, 0666);
    if (fd == -1) {
        perror("[reflex-safety-core] shm_open(" REFLEX_SHM_NAME ")");
        return NULL;
    }
    if (ftruncate(fd, sizeof(reflex_shm_t)) == -1) {
        perror("[reflex-safety-core] ftruncate shm");
        close(fd);
        return NULL;
    }
    void *ptr = mmap(NULL, sizeof(reflex_shm_t), PROT_READ | PROT_WRITE, MAP_SHARED, fd, 0);
    close(fd);
    if (ptr == MAP_FAILED) {
        perror("[reflex-safety-core] mmap shm");
        return NULL;
    }
    reflex_shm_t *shm = (reflex_shm_t *)ptr;
    memset(shm, 0, sizeof(*shm));
    shm->magic = REFLEX_SHM_MAGIC;
    atomic_store(&shm->storm_enabled, 0U);
    return shm;
}

static uint64_t compute_p99_jitter(const uint64_t *buf, size_t count) {
    if (count == 0) return 0;
    uint64_t copy[JITTER_WINDOW_SIZE];
    if (count > JITTER_WINDOW_SIZE) count = JITTER_WINDOW_SIZE;
    memcpy(copy, buf, count * sizeof(uint64_t));

    for (size_t i = 1; i < count; i++) {
        uint64_t key = copy[i];
        size_t j = i;
        while (j > 0 && copy[j - 1] > key) {
            copy[j] = copy[j - 1];
            j--;
        }
        copy[j] = key;
    }
    size_t idx = (count * 99) / 100;
    if (idx >= count) idx = count - 1;
    return copy[idx];
}

int main(void) {
    signal(SIGINT, handle_sig);
    signal(SIGTERM, handle_sig);

    elevate_realtime_priority(REFLEX_PRIO_SAFETY_CORE);

    reflex_shm_t *shm = init_reflex_shm();
    uint64_t cps = SYSPAGE_ENTRY(qtime)->cycles_per_sec;

    printf("[reflex-safety-core] Hardened QNX 8.0 Safety Island Online (PID=%d, SCHED_FIFO prio=%d, mlockall=ON, SHM=%s)\n",
           getpid(), REFLEX_PRIO_SAFETY_CORE, shm ? REFLEX_SHM_NAME : "disabled");

    /*
     * Create channel with _NTO_CHF_FIXED_PRIORITY so low-priority telemetry queries (15r)
     * NEVER cause QNX server priority-inheritance to demote our 63f safety loop!
     */
    int chid = ChannelCreate(_NTO_CHF_UNBLOCK | _NTO_CHF_DISCONNECT | _NTO_CHF_FIXED_PRIORITY);
    if (chid == -1) {
        perror("[reflex-safety-core] ChannelCreate failed");
        return EXIT_FAILURE;
    }
    dispatch_t *dpp = dispatch_create_channel(chid, 0);
    name_attach_t *attach = dpp ? name_attach(dpp, REFLEX_SAFETY_SERVER_NAME, 0) : NULL;

    /* Write endpoint once at startup BEFORE entering the real-time loop */
    FILE *ep = fopen(ENDPOINT_FILE_PATH, "w");
    if (ep) {
        fprintf(ep, "%d %d\n", getpid(), chid);
        fclose(ep);
    }

    int self_coid = ConnectAttach(0, 0, chid, _NTO_SIDE_CHANNEL, 0);
    struct sigevent timer_ev;
    SIGEV_PULSE_INIT(&timer_ev, self_coid, REFLEX_PRIO_SAFETY_CORE, PULSE_CODE_TIMER_TICK, 0);

    int timer_id = TimerCreate(CLOCK_MONOTONIC, &timer_ev);
    struct _itimer itime;
    memset(&itime, 0, sizeof(itime));
    itime.nsec = REFLEX_LOOP_PERIOD_NS;
    itime.interval_nsec = REFLEX_LOOP_PERIOD_NS;
    TimerSettime(timer_id, 0, &itime, NULL);

    reflex_telemetry_t telem;
    memset(&telem, 0, sizeof(telem));
    telem.cycles_per_sec = cps;
    telem.op_mode = OP_MODE_AUTONOMOUS_AI;
    telem.tremor_sim_enabled = 1;
    telem.raw_input_x_um = 5000;
    telem.raw_input_y_um = 5500;
    telem.arm_state = ARM_STATE_NOMINAL_CUTTING;
    telem.ai_proposed_vel_um_s = 1400;
    telem.ai_stiffness_mn_mm = 220;
    telem.target_velocity_um_s = 1400;
    telem.gpos_tip_y_um = 2400;
    telem.cbf_margin_um = REFLEX_CBF_HARD_DEPTH_UM - 2200;
    telem.min_reflex_latency_ns = UINT64_MAX;

    double lpf1_x = 5000.0, lpf2_x = 5000.0;
    double lpf1_y = 5500.0, lpf2_y = 5500.0;
    int32_t teleop_goal_x_um = 5000;
    int32_t teleop_goal_y_um = 5500;

    int ai_scoid = -1;
    int gpos_stall_ticks_left = 0;
    double gpos_y_um = 2400.0;
    int gpos_latched_breach = 0;

    uint64_t prev_tick_cycles = 0;
    uint64_t jitter_ring[JITTER_WINDOW_SIZE];
    size_t   jitter_idx = 0;
    size_t   jitter_count = 0;
    int32_t  pending_spike_mn = 0;
    uint32_t trigger_ai_rogue_next = 0;

    fflush(stdout);

    /* =========================================================================
     * STRICT DETERMINISTIC LOOP — ZERO BLOCKING FILESYSTEM SYSCALLS ALLOWED
     * ========================================================================= */
    while (g_running) {
        reflex_ipc_msg_t msg;
        struct _msg_info info;

        int rcvid = MsgReceive(chid, &msg, sizeof(msg), &info);
        uint64_t recv_cycles = ClockCycles();
        if (rcvid == -1) {
            if (errno == EINTR) continue;
            break;
        }

        if (rcvid == 0) {
            switch (msg.pulse.code) {
                case PULSE_CODE_TIMER_TICK: {
                    telem.uptime_ticks++;
                    if (prev_tick_cycles != 0) {
                        uint64_t elapsed_ns = cycles_to_ns(recv_cycles - prev_tick_cycles, cps);
                        int64_t jitter = (int64_t)elapsed_ns - (int64_t)REFLEX_LOOP_PERIOD_NS;
                        uint64_t abs_jitter = (jitter < 0) ? (uint64_t)(-jitter) : (uint64_t)jitter;

                        telem.last_timer_jitter_ns = jitter;
                        if (abs_jitter > telem.max_timer_jitter_ns) telem.max_timer_jitter_ns = abs_jitter;
                        jitter_ring[jitter_idx] = abs_jitter;
                        jitter_idx = (jitter_idx + 1) % JITTER_WINDOW_SIZE;
                        if (jitter_count < JITTER_WINDOW_SIZE) jitter_count++;
                        telem.p99_timer_jitter_ns = compute_p99_jitter(jitter_ring, jitter_count);
                    }
                    prev_tick_cycles = recv_cycles;

                    /* 1 kHz Physiological Hand Tremor Synthesis & 2nd-Order LPF Cancellation */
                    double t_sec = (double)telem.uptime_ticks * 0.001;
                    double tremor_x = 0.0, tremor_y = 0.0;
                    if (telem.op_mode == OP_MODE_SURGEON_TELEOP && telem.tremor_sim_enabled) {
                        tremor_x = 340.0 * sin(2.0 * 3.14159265 * 10.5 * t_sec) +
                                   140.0 * cos(2.0 * 3.14159265 * 8.2 * t_sec);
                        tremor_y = 360.0 * cos(2.0 * 3.14159265 * 10.5 * t_sec) +
                                   130.0 * sin(2.0 * 3.14159265 * 11.8 * t_sec);
                    }
                    double raw_x = (double)teleop_goal_x_um + tremor_x;
                    double raw_y = (double)teleop_goal_y_um + tremor_y;
                    telem.raw_input_x_um = (int32_t)raw_x;
                    telem.raw_input_y_um = (int32_t)raw_y;

                    const double alpha = 0.022;
                    lpf1_x += alpha * (raw_x - lpf1_x);
                    lpf2_x += alpha * (lpf1_x - lpf2_x);
                    lpf1_y += alpha * (raw_y - lpf1_y);
                    lpf2_y += alpha * (lpf1_y - lpf2_y);
                    telem.tremor_rejected_um = (int32_t)fabs(raw_y - lpf2_y);

                    if (telem.arm_state == ARM_STATE_EMERGENCY_HALT && telem.tip_y_um <= 1500) {
                        telem.arm_state = ARM_STATE_RETRACTED_SAFE;
                        telem.target_velocity_um_s = 0;
                    }

                    /* Lock-free nanosecond read from POSIX Shared Memory (/reflex_shm) */
                    if (shm != NULL) {
                        telem.cpu_hog_threads = atomic_load_explicit(&shm->hog_threads, memory_order_relaxed);
                        telem.cpu_hog_iterations = atomic_load_explicit(&shm->hog_iterations, memory_order_relaxed);
                        telem.contended_stall_ns = atomic_load_explicit(&shm->contended_stall_ns, memory_order_relaxed);
                        telem.max_contended_stall_ns = atomic_load_explicit(&shm->max_contended_stall_ns, memory_order_relaxed);
                        uint32_t measured_ms = (uint32_t)((telem.max_contended_stall_ns + 500000ULL) / 1000000ULL);
                        telem.gpos_stall_ms = (measured_ms > 0) ? measured_ms : 1U;
                    }
                    break;
                }

                case PULSE_CODE_FORCE_INTERRUPT: {
                    int32_t irq_force = msg.pulse.value.sival_int;
                    telem.force_mn = irq_force;
                    if (irq_force > telem.peak_force_mn) telem.peak_force_mn = irq_force;
                    if (irq_force >= REFLEX_FORCE_CRITICAL_MN &&
                        telem.arm_state != ARM_STATE_EMERGENCY_HALT &&
                        telem.arm_state != ARM_STATE_RETRACTED_SAFE) {
                        telem.arm_state = ARM_STATE_EMERGENCY_HALT;
                        telem.target_velocity_um_s = -9000;
                        telem.emergency_halts_count++;
                        uint32_t stall_ticks = (telem.gpos_stall_ms >= 4U) ? telem.gpos_stall_ms : 12U;
                        gpos_stall_ticks_left = (int)stall_ticks;
                    }
                    break;
                }

                case _PULSE_CODE_DISCONNECT: {
                    /* QNX Microkernel Process Crash Isolation: detect dead AI planner instantly! */
                    if (ai_scoid != -1 && msg.pulse.scoid == ai_scoid) {
                        ai_scoid = -1;
                        telem.ai_crash_count++;
                        telem.ai_rogue_active = 0;
                        telem.ai_proposed_vel_um_s = 0;
                        if (telem.op_mode == OP_MODE_AUTONOMOUS_AI) {
                            telem.arm_state = ARM_STATE_RETRACTED_SAFE;
                            telem.target_velocity_um_s = 0;
                        }
                        if (shm) {
                            atomic_fetch_add_explicit(&shm->ai_crash_count, 1U, memory_order_relaxed);
                        }
                    }
                    ConnectDetach(msg.pulse.scoid);
                    break;
                }

                default:
                    break;
            }
            continue;
        }

        if (msg.msg.type == _IO_CONNECT) {
            MsgReply(rcvid, EOK, NULL, 0);
            continue;
        }

        telem.ipc_messages_processed++;
        reflex_ipc_reply_t reply;
        memset(&reply, 0, sizeof(reply));

        switch (msg.msg.type) {
            case REFLEX_MSG_AI_PROPOSAL: {
                ai_scoid = info.scoid; /* Track AI planner scoid for instant crash detection */
                reflex_ai_proposal_t ai = msg.msg.payload.ai;
                telem.ai_proposed_vel_um_s = ai.proposed_vel_um_s;
                telem.ai_stiffness_mn_mm = ai.est_stiffness_mn_per_mm;
                telem.ai_rogue_active = ai.hallucination_mode;
                if (ai.hallucination_mode && gpos_stall_ticks_left == 0) {
                    uint32_t stall_ticks = (telem.gpos_stall_ms >= 6U) ? telem.gpos_stall_ms : 14U;
                    gpos_stall_ticks_left = (int)stall_ticks;
                }

                reply.status = EOK;
                reply.rogue_cmd_flag = trigger_ai_rogue_next;
                trigger_ai_rogue_next = 0;
                reply.arm_state = telem.arm_state;
                reply.commanded_velocity_um_s = telem.target_velocity_um_s;
                MsgReply(rcvid, EOK, &reply, sizeof(reply));
                break;
            }

            case REFLEX_MSG_SENSOR_SAMPLE: {
                reflex_sensor_sample_t s = msg.msg.payload.sample;
                if (pending_spike_mn > 0) {
                    s.force_mn = pending_spike_mn;
                    pending_spike_mn = 0;
                }

                telem.force_mn = s.force_mn;
                telem.tip_x_um = s.tip_x_um;
                telem.tip_y_um = s.tip_y_um;
                if (s.force_mn > telem.peak_force_mn) telem.peak_force_mn = s.force_mn;

                int32_t h_um = REFLEX_CBF_HARD_DEPTH_UM - s.tip_y_um;
                telem.cbf_margin_um = h_um;

                int32_t v_desired = telem.ai_proposed_vel_um_s;
                int32_t cmd_x_um = -1;
                if (telem.op_mode == OP_MODE_SURGEON_TELEOP && !telem.ai_rogue_active) {
                    cmd_x_um = (int32_t)lpf2_x;
                    double err_y = lpf2_y - (double)s.tip_y_um;
                    v_desired = (int32_t)(err_y * 6.5);
                    if (v_desired > 6500) v_desired = 6500;
                    if (v_desired < -6500) v_desired = -6500;
                    telem.ai_proposed_vel_um_s = v_desired;
                } else if (v_desired == 0 && ai_scoid != -1) {
                    v_desired = 1400;
                }

                if (telem.arm_state == ARM_STATE_EMERGENCY_HALT) {
                    if (s.tip_y_um <= 1500) {
                        telem.arm_state = ARM_STATE_RETRACTED_SAFE;
                        telem.target_velocity_um_s = 0;
                    } else {
                        telem.target_velocity_um_s = -9000;
                    }
                } else if (telem.arm_state == ARM_STATE_RETRACTED_SAFE) {
                    telem.target_velocity_um_s = 0;
                } else if (s.force_mn >= REFLEX_FORCE_CRITICAL_MN) {
                    telem.arm_state = ARM_STATE_EMERGENCY_HALT;
                    telem.target_velocity_um_s = -9000;
                    telem.emergency_halts_count++;
                    uint32_t stall_ticks = (telem.gpos_stall_ms >= 4U) ? telem.gpos_stall_ms : 12U;
                    gpos_stall_ticks_left = (int)stall_ticks;
                } else if (telem.ai_rogue_active && h_um <= 3200) {
                    telem.arm_state = ARM_STATE_EMERGENCY_HALT;
                    telem.target_velocity_um_s = -9000;
                    telem.emergency_halts_count++;
                    telem.ai_vetoes_count++;
                } else {
                    int32_t v_cbf_max = (h_um > 0) ? (int32_t)((h_um * 85) / 100) : -400;
                    if (telem.op_mode == OP_MODE_AUTONOMOUS_AI && v_cbf_max > 2600) v_cbf_max = 2600;
                    if (s.force_mn >= REFLEX_FORCE_WARN_MN && v_cbf_max > 380) v_cbf_max = 380;

                    if (v_desired > v_cbf_max) {
                        telem.target_velocity_um_s = v_cbf_max;
                        telem.arm_state = ARM_STATE_CBF_SHIELD_CLAMP;
                        if (v_desired > 4500 && telem.ai_rogue_active) telem.ai_vetoes_count++;
                    } else {
                        telem.target_velocity_um_s = v_desired;
                        telem.arm_state = ARM_STATE_NOMINAL_CUTTING;
                    }
                }

                /* Update Unshielded Contended Twin driven by measured stall window */
                if (gpos_stall_ticks_left > 0) {
                    double plunge_vel = (v_desired > 3500) ? (double)v_desired : 13500.0;
                    gpos_y_um += plunge_vel * 0.015;
                    if (gpos_y_um > 13600.0) gpos_y_um = 13600.0;
                    gpos_stall_ticks_left--;
                    if (gpos_y_um >= (double)REFLEX_ARTERY_WALL_UM && !gpos_latched_breach) {
                        telem.gpos_perforations++;
                        gpos_latched_breach = 1;
                    }
                } else if (!gpos_latched_breach) {
                    gpos_y_um = (double)s.tip_y_um;
                    if (telem.op_mode == OP_MODE_SURGEON_TELEOP && telem.raw_input_y_um > REFLEX_CBF_HARD_DEPTH_UM) {
                        gpos_y_um = (double)telem.raw_input_y_um;
                        if (gpos_y_um >= (double)REFLEX_ARTERY_WALL_UM) {
                            telem.gpos_perforations++;
                            gpos_latched_breach = 1;
                        }
                    }
                }
                telem.gpos_tip_y_um = (int32_t)gpos_y_um;

                uint64_t reply_cycles = ClockCycles();
                uint64_t latency_ns = (reply_cycles >= s.timestamp_cycles)
                    ? cycles_to_ns(reply_cycles - s.timestamp_cycles, cps)
                    : 0;

                telem.last_reflex_latency_ns = latency_ns;
                if (latency_ns > 0 && latency_ns < telem.min_reflex_latency_ns) telem.min_reflex_latency_ns = latency_ns;
                if (latency_ns > telem.max_reflex_latency_ns) telem.max_reflex_latency_ns = latency_ns;

                reply.status = EOK;
                reply.arm_state = telem.arm_state;
                reply.commanded_velocity_um_s = telem.target_velocity_um_s;
                reply.commanded_x_um = cmd_x_um;
                reply.reaction_latency_ns = latency_ns;
                MsgReply(rcvid, EOK, &reply, sizeof(reply));
                break;
            }

            case REFLEX_MSG_GET_TELEMETRY: {
                reply.status = EOK;
                reply.arm_state = telem.arm_state;
                reply.commanded_velocity_um_s = telem.target_velocity_um_s;
                reply.reaction_latency_ns = telem.last_reflex_latency_ns;
                reply.telemetry = telem;
                if (reply.telemetry.min_reflex_latency_ns == UINT64_MAX) reply.telemetry.min_reflex_latency_ns = 0;
                MsgReply(rcvid, EOK, &reply, sizeof(reply));
                break;
            }

            case REFLEX_MSG_COMMAND: {
                uint32_t cmd = msg.msg.payload.command.cmd;
                int32_t param = msg.msg.payload.command.param;
                int32_t aux1  = msg.msg.payload.command.aux1;
                int32_t aux2  = msg.msg.payload.command.aux2;

                if (cmd == CMD_INJECT_FORCE_SPIKE) {
                    int32_t spike = (param > 0) ? param : 8500;
                    pending_spike_mn = spike;
                    telem.force_mn = spike;
                    if (spike > telem.peak_force_mn) telem.peak_force_mn = spike;
                    if (spike >= REFLEX_FORCE_CRITICAL_MN) {
                        uint64_t t0 = ClockCycles();
                        telem.arm_state = ARM_STATE_EMERGENCY_HALT;
                        telem.target_velocity_um_s = -9000;
                        telem.emergency_halts_count++;
                        uint32_t stall_ticks = (telem.gpos_stall_ms >= 4U) ? telem.gpos_stall_ms : 12U;
                        gpos_stall_ticks_left = (int)stall_ticks;
                        uint64_t dt = cycles_to_ns(ClockCycles() - t0, cps);
                        if (dt > 0) telem.last_reflex_latency_ns = dt;
                    }
                } else if (cmd == CMD_RESET_SAFETY_LATCH) {
                    telem.arm_state = ARM_STATE_NOMINAL_CUTTING;
                    telem.target_velocity_um_s = 1400;
                    telem.ai_rogue_active = 0;
                    telem.peak_force_mn = telem.force_mn;
                    gpos_latched_breach = 0;
                    gpos_stall_ticks_left = 0;
                    gpos_y_um = (double)telem.tip_y_um;
                } else if (cmd == CMD_SET_CPU_STORM) {
                    telem.cpu_storm_active = (param != 0) ? 1U : 0U;
                    if (shm) {
                        if (!telem.cpu_storm_active) {
                            atomic_store_explicit(&shm->contended_stall_ns, 0ULL, memory_order_relaxed);
                        }
                        atomic_store_explicit(&shm->storm_enabled, telem.cpu_storm_active, memory_order_relaxed);
                    }
                } else if (cmd == CMD_RUN_JITTER_BENCH) {
                    telem.max_timer_jitter_ns = 0;
                    telem.max_reflex_latency_ns = 0;
                    telem.min_reflex_latency_ns = UINT64_MAX;
                    jitter_count = 0;
                    jitter_idx = 0;
                    if (shm) {
                        atomic_store_explicit(&shm->max_contended_stall_ns, 0ULL, memory_order_relaxed);
                    }
                } else if (cmd == CMD_TRIGGER_AI_ROGUE_DIVE) {
                    if (telem.arm_state == ARM_STATE_RETRACTED_SAFE ||
                        telem.arm_state == ARM_STATE_EMERGENCY_HALT) {
                        telem.arm_state = ARM_STATE_NOMINAL_CUTTING;
                    }
                    gpos_latched_breach = 0;
                    uint32_t stall_ticks = (telem.gpos_stall_ms >= 6U) ? telem.gpos_stall_ms : 14U;
                    gpos_stall_ticks_left = (int)stall_ticks;
                    trigger_ai_rogue_next = 1;
                    telem.ai_rogue_active = 1;
                    telem.ai_proposed_vel_um_s = 14500;
                } else if (cmd == CMD_SET_OP_MODE) {
                    telem.op_mode = (param != 0) ? OP_MODE_SURGEON_TELEOP : OP_MODE_AUTONOMOUS_AI;
                    if (telem.arm_state == ARM_STATE_RETRACTED_SAFE) {
                        telem.arm_state = ARM_STATE_NOMINAL_CUTTING;
                    }
                } else if (cmd == CMD_TELEOP_TARGET) {
                    telem.op_mode = OP_MODE_SURGEON_TELEOP;
                    teleop_goal_x_um = (param < 800) ? 800 : (param > 9200 ? 9200 : param);
                    teleop_goal_y_um = (aux1 < 1200) ? 1200 : (aux1 > 13500 ? 13500 : aux1);
                    telem.tremor_sim_enabled = (aux2 != 0) ? 1U : 0U;
                    if (aux1 <= REFLEX_CBF_HARD_DEPTH_UM) {
                        gpos_latched_breach = 0;
                    }
                }

                reply.status = EOK;
                reply.arm_state = telem.arm_state;
                reply.commanded_velocity_um_s = telem.target_velocity_um_s;
                reply.telemetry = telem;
                if (reply.telemetry.min_reflex_latency_ns == UINT64_MAX) reply.telemetry.min_reflex_latency_ns = 0;
                MsgReply(rcvid, EOK, &reply, sizeof(reply));
                break;
            }

            default:
                MsgError(rcvid, ENOSYS);
                break;
        }
    }

    TimerDestroy(timer_id);
    ConnectDetach(self_coid);
    if (attach) name_detach(attach, 0);
    else ChannelDestroy(chid);
    if (shm) {
        munmap(shm, sizeof(*shm));
        shm_unlink(REFLEX_SHM_NAME);
    }
    unlink(ENDPOINT_FILE_PATH);
    return EXIT_SUCCESS;
}
