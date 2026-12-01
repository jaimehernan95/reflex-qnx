/*
 * ReflexOS — QNX 8.0 Deterministic Surgical Workstation & AI Runtime-Assurance Shield
 * File: include/reflex_protocol.h
 *
 * QNX SDP 8.0 Primitives Used:
 *   - Synchronous IPC with Priority Inheritance (`ChannelCreate`, `MsgSend`/`MsgReceive`/`MsgReply`)
 *   - Kernel Monotonic Pulses (`TimerCreate(CLOCK_MONOTONIC)` + `SIGEV_PULSE_INIT`)
 *   - Lock-Free POSIX Shared Memory (`shm_open("/reflex_shm")` + `mmap` + C11 `<stdatomic.h>`)
 *   - Custom Resource Manager (`dispatch_create_channel` + `resmgr_attach("/dev/surgical_sensor")`)
 *   - Microkernel Fault Isolation (`_PULSE_CODE_DISCONNECT` crash detection)
 *   - Hardware Cycle-Counter Timing (`ClockCycles()` + `SYSPAGE_ENTRY(qtime)->cycles_per_sec`)
 */

#ifndef REFLEX_PROTOCOL_H
#define REFLEX_PROTOCOL_H

#include <stdint.h>
#include <stdatomic.h>

#ifdef __QNX__
#include <sys/neutrino.h>
#include <sys/iofunc.h>
#include <sys/dispatch.h>
#include <devctl.h>
#endif

/* QNX Namespace & Shared Memory Endpoints */
#define REFLEX_SAFETY_SERVER_NAME   "reflex_safety"
#define REFLEX_DEV_SENSOR_PATH      "/dev/surgical_sensor"
#define REFLEX_SHM_NAME             "/reflex_shm"
#define REFLEX_SHM_MAGIC            0x514E5838U /* 'QNX8' */
#define REFLEX_TELEMETRY_TCP_PORT   7070

/* Real-Time Scheduling Priorities (QNX Preemptive Microkernel Hierarchy) */
#define REFLEX_PRIO_SAFETY_CORE     63   /* Trusted ZCBF + 1kHz Tremor Filter (SCHED_FIFO + mlockall) */
#define REFLEX_PRIO_RESMGR_SENSOR   55   /* /dev/surgical_sensor Resource Manager (SCHED_FIFO) */
#define REFLEX_PRIO_AI_PLANNER      20   /* Untrusted Autonomous AI Planner (SCHED_RR) */
#define REFLEX_PRIO_TELEMETRY       15   /* Non-critical TCP telemetry bridge (SCHED_RR) */
#define REFLEX_PRIO_CPU_HOG         9    /* Background CPU/cache stress + Contended Probe (SCHED_RR < sshd 10r) */

/* Deterministic Control Loop & Control Barrier Function (CBF) Limits */
#define REFLEX_LOOP_PERIOD_NS       1000000ULL  /* 1 kHz (1,000 us) deterministic tick */
#define REFLEX_FORCE_WARN_MN        1800        /* 1.80 N tissue guard threshold */
#define REFLEX_FORCE_CRITICAL_MN    2500        /* 2.50 N hard vascular perforation limit */
#define REFLEX_CBF_HARD_DEPTH_UM    10800       /* 10.8 mm QNX Virtual Fixture / ZCBF barrier */
#define REFLEX_ARTERY_WALL_UM       12000       /* 12.0 mm critical carotid artery wall */

/* Lock-Free Shared Memory Segment (/reflex_shm) — Zero Blocking Filesystem I/O in RT Loop */
typedef struct {
    uint32_t        magic;
    atomic_uint     storm_enabled;          /* 1 = Unleash 4x CPU stress threads */
    atomic_uint     hog_threads;            /* Active hog worker thread count */
    atomic_ullong   hog_iterations;         /* Cumulative matrix/cache stress iterations */
    atomic_ullong   contended_stall_ns;     /* Latest measured wakeup stall of Prio-10 probe (ns) */
    atomic_ullong   max_contended_stall_ns; /* Worst measured wakeup stall of Prio-10 probe (ns) */
    atomic_uint     ai_crash_count;         /* Count of _PULSE_CODE_DISCONNECT AI crash recoveries */
} reflex_shm_t;

/* Operating Modes */
typedef enum {
    OP_MODE_AUTONOMOUS_AI  = 0,
    OP_MODE_SURGEON_TELEOP = 1
} reflex_op_mode_t;

/* QNX Pulse Codes */
#ifdef __QNX__
#define PULSE_CODE_TIMER_TICK       (_PULSE_CODE_MINAVAIL + 1)
#define PULSE_CODE_FORCE_INTERRUPT  (_PULSE_CODE_MINAVAIL + 2)
#else
#define PULSE_CODE_TIMER_TICK       1
#define PULSE_CODE_FORCE_INTERRUPT  2
#endif

/* Custom QNX Synchronous IPC Message Types (> _IO_MAX) */
#ifdef __QNX__
#define REFLEX_MSG_BASE             (_IO_MAX + 0x100)
#else
#define REFLEX_MSG_BASE             0x500
#endif

#define REFLEX_MSG_SENSOR_SAMPLE    (REFLEX_MSG_BASE + 1)
#define REFLEX_MSG_GET_TELEMETRY    (REFLEX_MSG_BASE + 2)
#define REFLEX_MSG_COMMAND          (REFLEX_MSG_BASE + 3)
#define REFLEX_MSG_AI_PROPOSAL      (REFLEX_MSG_BASE + 4)

/* Actuator / Simplex Safety State Machine */
typedef enum {
    ARM_STATE_NOMINAL_CUTTING  = 0,
    ARM_STATE_CBF_SHIELD_CLAMP = 1,
    ARM_STATE_EMERGENCY_HALT   = 2,
    ARM_STATE_RETRACTED_SAFE   = 3
} reflex_arm_state_t;

/* Workstation & Fault-Injection Commands */
typedef enum {
    CMD_NONE                  = 0,
    CMD_INJECT_FORCE_SPIKE    = 1,
    CMD_RESET_SAFETY_LATCH    = 2,
    CMD_SET_CPU_STORM         = 3,
    CMD_RUN_JITTER_BENCH      = 4,
    CMD_TRIGGER_AI_ROGUE_DIVE = 5,
    CMD_SET_OP_MODE           = 6,
    CMD_TELEOP_TARGET         = 7
} reflex_cmd_type_t;

typedef struct {
    uint64_t timestamp_cycles;
    int32_t  force_mn;
    int32_t  tip_x_um;
    int32_t  tip_y_um;
    int32_t  velocity_um_s;
    uint32_t sequence_id;
} reflex_sensor_sample_t;

typedef struct {
    uint64_t timestamp_cycles;
    int32_t  proposed_vel_um_s;
    int32_t  est_stiffness_mn_per_mm;
    int32_t  anomaly_score_pct;
    uint32_t hallucination_mode;
} reflex_ai_proposal_t;

/* Complete Real-Time Surgical Workstation Telemetry */
typedef struct {
    uint64_t uptime_ticks;
    uint64_t cycles_per_sec;

    /* Workstation Mode & Teleoperation / Tremor Cancellation */
    uint32_t op_mode;
    uint32_t tremor_sim_enabled;
    int32_t  raw_input_x_um;
    int32_t  raw_input_y_um;
    int32_t  tremor_rejected_um;

    /* Surgical Kinematics & Force State (QNX 8.0 Priority-63 Shielded Twin) */
    int32_t  force_mn;
    int32_t  peak_force_mn;
    int32_t  tip_x_um;
    int32_t  tip_y_um;
    int32_t  target_velocity_um_s;
    uint32_t arm_state;
    uint32_t emergency_halts_count;

    /* Contended Low-Priority / Unshielded Comparison Twin (Driven by Measured Stall!) */
    int32_t  gpos_tip_y_um;
    uint64_t contended_stall_ns;      /* Live measured wakeup delay of contended Prio-10 thread */
    uint64_t max_contended_stall_ns;  /* Peak measured wakeup delay of contended Prio-10 thread */
    uint32_t gpos_stall_ms;           /* Rounded ms for compact HUD display */
    uint32_t gpos_perforations;

    /* Embodied AI + QNX Simplex Runtime-Assurance + Fault Isolation Metrics */
    int32_t  ai_proposed_vel_um_s;
    int32_t  ai_stiffness_mn_mm;
    int32_t  cbf_margin_um;
    uint32_t ai_rogue_active;
    uint32_t ai_vetoes_count;
    uint32_t ai_crash_count;          /* _PULSE_CODE_DISCONNECT fault isolation events */

    /* QNX Microsecond Determinism & IPC Metrics (nanoseconds) */
    uint64_t last_reflex_latency_ns;
    uint64_t min_reflex_latency_ns;
    uint64_t max_reflex_latency_ns;
    int64_t  last_timer_jitter_ns;
    uint64_t p99_timer_jitter_ns;
    uint64_t max_timer_jitter_ns;
    uint64_t ipc_messages_processed;
    uint64_t last_ipc_rtt_ns;

    /* Background Compute Stress Status */
    uint32_t cpu_storm_active;
    uint32_t cpu_hog_threads;
    uint64_t cpu_hog_iterations;
} reflex_telemetry_t;

#ifdef __QNX__
typedef union {
    struct _pulse pulse;
    struct {
        uint16_t type;
        uint16_t subtype;
        uint32_t reserved;
        union {
            reflex_sensor_sample_t sample;
            reflex_ai_proposal_t   ai;
            struct {
                uint32_t cmd;
                int32_t  param;
                int32_t  aux1;
                int32_t  aux2;
            } command;
        } payload;
    } msg;
} reflex_ipc_msg_t;

typedef struct {
    int32_t            status;
    int32_t            commanded_velocity_um_s;
    int32_t            commanded_x_um;
    uint32_t           arm_state;
    uint32_t           rogue_cmd_flag;
    uint64_t           reaction_latency_ns;
    reflex_telemetry_t telemetry;
} reflex_ipc_reply_t;

#define DCMD_REFLEX_INJECT_FORCE  __DIOT(_DCMD_MISC, 1, int32_t)
#define DCMD_REFLEX_GET_SAMPLE    __DIOF(_DCMD_MISC, 2, reflex_sensor_sample_t)
#endif /* __QNX__ */

#endif /* REFLEX_PROTOCOL_H */
