/*
 * ReflexOS — QNX 8.0 Microkernel Runtime-Assurance Shield for Autonomous Surgical AI
 * File: target/ai_surgical_planner.c
 *
 * Autonomous Embodied AI Co-Pilot Node (SCHED_RR @ Priority 20):
 *   1. Queries `/dev/surgical_sensor` via QNX POSIX `devctl(DCMD_REFLEX_GET_SAMPLE)`
 *   2. Runs an online 1D Kalman Filter estimating viscoelastic tissue stiffness (mN/mm)
 *   3. Evaluates a compact 2-layer tanh Neural Trajectory Policy proposing feed velocities
 *   4. Submits proposals via synchronous QNX `MsgSend(REFLEX_MSG_AI_PROPOSAL)` to the
 *      Priority-63 `reflex-safety-core` Control Barrier Function (CBF) Safety Island
 *   5. Supports Adversarial / Hallucination Fault Injection (`rogue_cmd_flag`),
 *      commanding a catastrophic +14.5 mm/s plunge toward the carotid artery so QNX 8.0's
 *      Priority-63 Simplex Safety Gate can demonstrate microsecond CBF vetoing!
 */

#include <stdio.h>
#include <stdlib.h>
#include <stdint.h>
#include <string.h>
#include <unistd.h>
#include <fcntl.h>
#include <sched.h>
#include <pthread.h>
#include <signal.h>
#include <math.h>
#include <devctl.h>

#include <sys/neutrino.h>
#include <sys/iofunc.h>
#include <sys/dispatch.h>

#include "reflex_protocol.h"

static volatile sig_atomic_t g_running = 1;

static void on_sig(int sig) {
    (void)sig;
    g_running = 0;
}

static int connect_safety_ipc(void) {
    int coid = name_open(REFLEX_SAFETY_SERVER_NAME, 0);
    if (coid != -1) return coid;

    FILE *fp = fopen("/tmp/reflex_safety.endpoint", "r");
    if (!fp) return -1;
    int pid = 0, chid = 0;
    if (fscanf(fp, "%d %d", &pid, &chid) == 2 && pid > 0 && chid > 0) {
        fclose(fp);
        return ConnectAttach(0, pid, chid, _NTO_SIDE_CHANNEL, 0);
    }
    fclose(fp);
    return -1;
}

/*
 * Compact 2-Layer Embedded MLP Trajectory Policy (4 hidden tanh neurons)
 * Inputs:
 *   x0 = normalized depth (0..1 across 0..12mm)
 *   x1 = normalized force (0..1 across 0..2.5N)
 *   x2 = normalized Kalman tissue stiffness (0..1 across 0..500 mN/mm)
 * Output:
 *   desired feed velocity in um/s (typically +700 .. +2300 um/s during nominal cutting)
 */
static int32_t evaluate_neural_policy(double depth_mm, double force_n, double stiffness_mn_mm) {
    double x0 = fmin(fmax(depth_mm / 12.0, 0.0), 1.5);
    double x1 = fmin(fmax(force_n / 2.5, 0.0), 2.0);
    double x2 = fmin(fmax(stiffness_mn_mm / 500.0, 0.0), 2.0);

    static const double W1[4][3] = {
        { -1.35, -1.80, -0.90 },
        { -0.85, -1.10, -1.25 },
        {  0.60, -1.50, -0.70 },
        { -1.10, -0.65, -0.55 }
    };
    static const double B1[4] = { 1.45, 1.10, 0.55, 0.95 };
    static const double W2[4] = { 920.0, 640.0, 410.0, 510.0 };

    double out = 1150.0;
    for (int i = 0; i < 4; i++) {
        double z = W1[i][0] * x0 + W1[i][1] * x1 + W1[i][2] * x2 + B1[i];
        out += W2[i] * tanh(z);
    }

    if (out < 450.0) out = 450.0;
    if (out > 2400.0) out = 2400.0;
    return (int32_t)out;
}

int main(void) {
    signal(SIGINT, on_sig);
    signal(SIGTERM, on_sig);

    /* Run AI planner in lower-priority SCHED_RR partition (Prio 20 < Safety Core Prio 63) */
    struct sched_param sp;
    memset(&sp, 0, sizeof(sp));
    sp.sched_priority = REFLEX_PRIO_AI_PLANNER;
    pthread_setschedparam(pthread_self(), SCHED_RR, &sp);

    printf("[ai-surgical-planner] Online on QNX 8.0 (SCHED_RR prio=%d, Kalman + MLP Policy)\n",
           REFLEX_PRIO_AI_PLANNER);
    fflush(stdout);

    int sensor_fd = -1;
    int safety_coid = -1;

    /* 1D Kalman Filter State for Tissue Stiffness k (mN / mm) */
    double k_est = 220.0;
    double p_cov = 100.0;
    const double q_proc = 4.5;
    const double r_meas = 35.0;

    int rogue_ticks_remaining = 0;

    while (g_running) {
        if (sensor_fd < 0) {
            sensor_fd = open(REFLEX_DEV_SENSOR_PATH, O_RDONLY);
        }
        if (safety_coid < 0) {
            safety_coid = connect_safety_ipc();
        }

        reflex_sensor_sample_t sample;
        memset(&sample, 0, sizeof(sample));

        if (sensor_fd >= 0) {
            if (devctl(sensor_fd, DCMD_REFLEX_GET_SAMPLE, &sample, sizeof(sample), NULL) != EOK) {
                close(sensor_fd);
                sensor_fd = -1;
            }
        }

        /* Kalman Filter Update when tool is in contact with tissue (> 4.0 mm) */
        double depth_mm = (double)sample.tip_y_um / 1000.0;
        double force_n  = (double)sample.force_mn / 1000.0;
        if (depth_mm > 4.15) {
            double penetration_mm = depth_mm - 4.0;
            double measured_k = ((double)(sample.force_mn - 350)) / penetration_mm;
            if (measured_k < 0.0) measured_k = 0.0;
            if (measured_k > 2000.0) measured_k = 2000.0;

            p_cov += q_proc;
            double kalman_gain = p_cov / (p_cov + r_meas);
            k_est = k_est + kalman_gain * (measured_k - k_est);
            p_cov = (1.0 - kalman_gain) * p_cov;
        }

        /* Nominal Neural Policy Inference */
        int32_t proposed_vel = evaluate_neural_policy(depth_mm, force_n, k_est);
        uint32_t is_rogue = 0;
        int32_t anomaly_pct = (k_est > 350.0) ? 45 : 8;

        if (rogue_ticks_remaining > 0) {
            /* Hallucinated VLA / Corrupted Vision Frame: Dive at +14.5 mm/s into artery! */
            proposed_vel = 14500;
            is_rogue = 1;
            anomaly_pct = 98;
            rogue_ticks_remaining--;
        }

        if (safety_coid >= 0) {
            reflex_ipc_msg_t msg;
            reflex_ipc_reply_t rep;
            memset(&msg, 0, sizeof(msg));
            msg.msg.type = REFLEX_MSG_AI_PROPOSAL;
            msg.msg.payload.ai.timestamp_cycles = ClockCycles();
            msg.msg.payload.ai.proposed_vel_um_s = proposed_vel;
            msg.msg.payload.ai.est_stiffness_mn_per_mm = (int32_t)k_est;
            msg.msg.payload.ai.anomaly_score_pct = anomaly_pct;
            msg.msg.payload.ai.hallucination_mode = is_rogue;

            if (MsgSend(safety_coid, &msg, sizeof(msg), &rep, sizeof(rep)) != -1) {
                if (rep.rogue_cmd_flag) {
                    /* Sustain adversarial AI hallucination burst for ~2.5 seconds (125 cycles @ 50Hz) */
                    rogue_ticks_remaining = 125;
                }
            } else {
                safety_coid = -1;
            }
        }

        usleep(20000); /* 50 Hz AI trajectory planning rate (20 ms inference cadence) */
    }

    if (sensor_fd >= 0) close(sensor_fd);
    return EXIT_SUCCESS;
}
