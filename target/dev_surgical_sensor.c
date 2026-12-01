/*
 * ReflexOS — Deterministic Microsecond Surgical Safety Engine for QNX 8.0
 * File: target/dev_surgical_sensor.c
 *
 * QNX 8.0 Technologies Demonstrated:
 *   1. Native QNX 8.0 Resource Manager mounting '/dev/surgical_sensor'
 *      via dispatch_create_channel(), iofunc_func_init(), and resmgr_attach()
 *   2. Custom POSIX _IO_READ, _IO_WRITE, and _IO_DEVCTL handlers:
 *      - `cat /dev/surgical_sensor` returns live force/kinematics JSON + summary
 *      - `echo "SPIKE 8500" > /dev/surgical_sensor` triggers immediate hardware-timed spike
 *      - `echo "RESET" > /dev/surgical_sensor` re-arms the surgical trajectory
 *   3. High-frequency 1 kHz kinematics & tissue-force thread communicating with
 *      reflex-safety-core over synchronous QNX IPC (MsgSend) & urgent Pulses (MsgSendPulse)
 */

#include <stdio.h>
#include <stdlib.h>
#include <stdint.h>
#include <stddef.h>
#include <string.h>
#include <errno.h>
#include <unistd.h>
#include <pthread.h>
#include <sched.h>
#include <math.h>
#include <inttypes.h>

#include <sys/iofunc.h>
#include <sys/dispatch.h>
#include <sys/resmgr.h>
#include <sys/neutrino.h>
#include <sys/syspage.h>

#include "reflex_protocol.h"

static pthread_mutex_t       g_state_lock = PTHREAD_MUTEX_INITIALIZER;
static reflex_sensor_sample_t g_latest_sample;
static uint32_t              g_latest_arm_state = ARM_STATE_NOMINAL_CUTTING;
static uint64_t              g_latest_reaction_ns = 0;
static volatile int32_t      g_injected_force_mn = 0;
static int                   g_safety_coid = -1;

static int connect_to_safety_core(void) {
    /* Try QNX GNS Namespace first */
    int coid = name_open(REFLEX_SAFETY_SERVER_NAME, 0);
    if (coid != -1) {
        return coid;
    }
    /* Fallback to deterministic PID:CHID endpoint */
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

/* ============================================================================
 * Custom QNX Resource Manager I/O Handlers (/dev/surgical_sensor)
 * ============================================================================ */
static int io_read_sensor(resmgr_context_t *ctp, io_read_t *msg, RESMGR_OCB_T *ocb) {
    int status = iofunc_read_verify(ctp, msg, ocb, NULL);
    if (status != EOK) return status;

    if ((msg->i.xtype & _IO_XTYPE_MASK) != _IO_XTYPE_NONE) {
        return ENOSYS;
    }

    char buf[512];
    pthread_mutex_lock(&g_state_lock);
    int len = snprintf(
        buf, sizeof(buf),
        "{\"device\":\"%s\",\"seq\":%u,\"force_mn\":%d,\"tip_x_um\":%d,\"tip_y_um\":%d,"
        "\"velocity_um_s\":%d,\"arm_state\":%u,\"reaction_ns\":%" PRIu64 "}\n",
        REFLEX_DEV_SENSOR_PATH,
        g_latest_sample.sequence_id,
        g_latest_sample.force_mn,
        g_latest_sample.tip_x_um,
        g_latest_sample.tip_y_um,
        g_latest_sample.velocity_um_s,
        g_latest_arm_state,
        g_latest_reaction_ns
    );
    pthread_mutex_unlock(&g_state_lock);

    if (len < 0) len = 0;
    if (ocb->offset >= len) {
        _IO_SET_READ_NBYTES(ctp, 0);
        return _RESMGR_NPARTS(0);
    }

    int nbytes = len - (int)ocb->offset;
    if (nbytes > (int)msg->i.nbytes) {
        nbytes = (int)msg->i.nbytes;
    }

    MsgReply(ctp->rcvid, nbytes, buf + ocb->offset, nbytes);
    ocb->offset += nbytes;
    return _RESMGR_NOREPLY;
}

static int io_write_sensor(resmgr_context_t *ctp, io_write_t *msg, RESMGR_OCB_T *ocb) {
    int status = iofunc_write_verify(ctp, msg, ocb, NULL);
    if (status != EOK) return status;

    if ((msg->i.xtype & _IO_XTYPE_MASK) != _IO_XTYPE_NONE) {
        return ENOSYS;
    }

    size_t nbytes = msg->i.nbytes;
    char cmd_buf[128];
    size_t copy_len = (nbytes < sizeof(cmd_buf) - 1) ? nbytes : (sizeof(cmd_buf) - 1);

    if (resmgr_msgread(ctp, cmd_buf, copy_len, sizeof(msg->i)) == -1) {
        return errno;
    }
    cmd_buf[copy_len] = '\0';

    int32_t spike_val = 0;
    if (sscanf(cmd_buf, "SPIKE %d", &spike_val) == 1 || sscanf(cmd_buf, "%d", &spike_val) == 1) {
        if (spike_val <= 0) spike_val = 8500;
        g_injected_force_mn = spike_val;

        /* Fire immediate high-priority QNX Interrupt Pulse to Safety Core! */
        if (g_safety_coid != -1) {
            MsgSendPulse(g_safety_coid, REFLEX_PRIO_SAFETY_CORE, PULSE_CODE_FORCE_INTERRUPT, spike_val);
        }
    } else if (strncmp(cmd_buf, "RESET", 5) == 0) {
        g_injected_force_mn = 0;
        if (g_safety_coid != -1) {
            reflex_ipc_msg_t ipc;
            reflex_ipc_reply_t rep;
            memset(&ipc, 0, sizeof(ipc));
            ipc.msg.type = REFLEX_MSG_COMMAND;
            ipc.msg.payload.command.cmd = CMD_RESET_SAFETY_LATCH;
            MsgSend(g_safety_coid, &ipc, sizeof(ipc), &rep, sizeof(rep));
        }
    }

    _IO_SET_WRITE_NBYTES(ctp, (int)nbytes);
    return _RESMGR_NPARTS(0);
}

static int io_devctl_sensor(resmgr_context_t *ctp, io_devctl_t *msg, RESMGR_OCB_T *ocb) {
    int status = iofunc_devctl_default(ctp, msg, ocb);
    if (status != _RESMGR_DEFAULT) return status;

    void *data = _DEVCTL_DATA(msg->i);
    int nbytes = 0;

    switch ((unsigned)msg->i.dcmd) {
        case DCMD_REFLEX_INJECT_FORCE: {
            int32_t force = *(int32_t *)data;
            g_injected_force_mn = (force > 0) ? force : 8500;
            if (g_safety_coid != -1) {
                MsgSendPulse(g_safety_coid, REFLEX_PRIO_SAFETY_CORE,
                             PULSE_CODE_FORCE_INTERRUPT, g_injected_force_mn);
            }
            break;
        }
        case DCMD_REFLEX_GET_SAMPLE: {
            pthread_mutex_lock(&g_state_lock);
            *(reflex_sensor_sample_t *)data = g_latest_sample;
            pthread_mutex_unlock(&g_state_lock);
            nbytes = sizeof(reflex_sensor_sample_t);
            break;
        }
        default:
            return ENOTTY;
    }

    memset(&msg->o, 0, sizeof(msg->o));
    msg->o.nbytes = nbytes;
    return _RESMGR_PTR(ctp, &msg->o, sizeof(msg->o) + (size_t)nbytes);
}

/* ============================================================================
 * 1 kHz Surgical Kinematics & Force Sampling Thread (SCHED_FIFO prio 55)
 * ============================================================================ */
static void *sensor_physics_loop(void *arg) {
    (void)arg;
    struct sched_param sp;
    memset(&sp, 0, sizeof(sp));
    sp.sched_priority = REFLEX_PRIO_RESMGR_SENSOR;
    pthread_setschedparam(pthread_self(), SCHED_FIFO, &sp);

    /* Wait briefly for reflex-safety-core to come online */
    for (int retry = 0; retry < 50 && g_safety_coid == -1; retry++) {
        g_safety_coid = connect_to_safety_core();
        if (g_safety_coid == -1) usleep(50000);
    }

    double tip_x_um = 5000.0;
    double tip_y_um = 2200.0;
    double vel_um_s = 1200.0;
    int32_t teleop_x_override_um = -1;
    uint32_t seq = 0;
    double phase = 0.0;

    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);

    while (1) {
        /* Advance 1 ms monotonic deadline (1 kHz) */
        ts.tv_nsec += 1000000L;
        if (ts.tv_nsec >= 1000000000L) {
            ts.tv_sec += 1;
            ts.tv_nsec -= 1000000000L;
        }
        clock_nanosleep(CLOCK_MONOTONIC, TIMER_ABSTIME, &ts, NULL);

        /* Reconnect if needed */
        if (g_safety_coid == -1) {
            g_safety_coid = connect_to_safety_core();
        }

        /* Integrate surgical tool position (dt = 0.001 s) */
        phase += 0.003;
        if (teleop_x_override_um >= 0) {
            tip_x_um = (double)teleop_x_override_um;
        } else {
            tip_x_um = 5000.0 + 3500.0 * sin(phase);
        }
        tip_y_um += vel_um_s * 0.001;
        if (tip_y_um < 1200.0) tip_y_um = 1200.0;

        /* Viscoelastic tissue model + vessel contact simulation */
        int32_t force_mn = 350;
        if (tip_y_um > 4000.0) {
            force_mn += (int32_t)((tip_y_um - 4000.0) * 0.24);
            force_mn += (int32_t)(95.0 * sin(phase * 7.0));
        }

        /* Auto-cycle gentle incision sweep when nominal Autonomous AI and below safe depth */
        if (teleop_x_override_um < 0 &&
            g_latest_arm_state == ARM_STATE_NOMINAL_CUTTING &&
            tip_y_um >= 10200.0 && vel_um_s > 0.0) {
            tip_y_um = 2800.0;
        }

        /* Check if external spike was injected via /dev/surgical_sensor write/devctl */
        if (g_injected_force_mn > 0) {
            force_mn = g_injected_force_mn;
            g_injected_force_mn = 0;
        }

        reflex_sensor_sample_t sample;
        sample.timestamp_cycles = ClockCycles(); /* Hardware cycle stamp right at acquisition! */
        sample.force_mn = force_mn;
        sample.tip_x_um = (int32_t)tip_x_um;
        sample.tip_y_um = (int32_t)tip_y_um;
        sample.velocity_um_s = (int32_t)vel_um_s;
        sample.sequence_id = ++seq;

        uint32_t arm_state = g_latest_arm_state;
        uint64_t reaction_ns = 0;

        if (g_safety_coid != -1) {
            reflex_ipc_msg_t msg;
            reflex_ipc_reply_t rep;
            memset(&msg, 0, sizeof(msg));
            msg.msg.type = REFLEX_MSG_SENSOR_SAMPLE;
            msg.msg.payload.sample = sample;

            if (MsgSend(g_safety_coid, &msg, sizeof(msg), &rep, sizeof(rep)) != -1) {
                vel_um_s = (double)rep.commanded_velocity_um_s;
                teleop_x_override_um = rep.commanded_x_um;
                arm_state = rep.arm_state;
                reaction_ns = rep.reaction_latency_ns;
            } else {
                g_safety_coid = -1;
            }
        }

        pthread_mutex_lock(&g_state_lock);
        g_latest_sample = sample;
        g_latest_arm_state = arm_state;
        g_latest_reaction_ns = reaction_ns;
        pthread_mutex_unlock(&g_state_lock);
    }
    return NULL;
}

int main(void) {
    resmgr_attr_t          resmgr_attr;
    resmgr_connect_funcs_t connect_funcs;
    resmgr_io_funcs_t      io_funcs;
    iofunc_attr_t          attr;

    /* QNX 8.0 dispatch channel creation */
    dispatch_t *dpp = dispatch_create_channel(-1, 0);
    if (dpp == NULL) {
        perror("[dev-surgical-sensor] dispatch_create_channel failed");
        return EXIT_FAILURE;
    }

    memset(&resmgr_attr, 0, sizeof(resmgr_attr));
    resmgr_attr.nparts_max = 1;
    resmgr_attr.msg_max_size = 2048;

    iofunc_func_init(_RESMGR_CONNECT_NFUNCS, &connect_funcs,
                     _RESMGR_IO_NFUNCS, &io_funcs);
    io_funcs.read = io_read_sensor;
    io_funcs.write = io_write_sensor;
    io_funcs.devctl = io_devctl_sensor;

    iofunc_attr_init(&attr, S_IFNAM | 0666, NULL, NULL);

    int id = resmgr_attach(dpp, &resmgr_attr, REFLEX_DEV_SENSOR_PATH,
                           _FTYPE_ANY, 0, &connect_funcs, &io_funcs, &attr);
    if (id == -1) {
        perror("[dev-surgical-sensor] resmgr_attach(" REFLEX_DEV_SENSOR_PATH ") failed");
        return EXIT_FAILURE;
    }

    printf("[dev-surgical-sensor] Mounted QNX 8.0 Resource Manager at %s\n", REFLEX_DEV_SENSOR_PATH);
    fflush(stdout);

    pthread_t phys_tid;
    if (pthread_create(&phys_tid, NULL, sensor_physics_loop, NULL) != EOK) {
        perror("[dev-surgical-sensor] pthread_create failed");
        return EXIT_FAILURE;
    }

    dispatch_context_t *ctp = dispatch_context_alloc(dpp);
    if (!ctp) {
        perror("[dev-surgical-sensor] dispatch_context_alloc failed");
        return EXIT_FAILURE;
    }

    while (1) {
        dispatch_context_t *res = dispatch_block(ctp);
        if (res == NULL) {
            if (errno == EINTR) continue;
            perror("[dev-surgical-sensor] dispatch_block");
            break;
        }
        ctp = res;
        dispatch_handler(ctp);
    }

    return EXIT_SUCCESS;
}
