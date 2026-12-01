/*
 * ReflexOS — QNX 8.0 Deterministic Surgical Workstation & AI Runtime-Assurance Shield
 * File: target/telemetry_bridge.c
 */

#include <stdio.h>
#include <stdlib.h>
#include <stdint.h>
#include <string.h>
#include <errno.h>
#include <unistd.h>
#include <fcntl.h>
#include <sched.h>
#include <pthread.h>
#include <signal.h>
#include <inttypes.h>
#include <sys/socket.h>
#include <sys/select.h>
#include <netinet/in.h>
#include <netinet/tcp.h>
#include <arpa/inet.h>

#include <sys/neutrino.h>
#include <sys/syspage.h>
#include <sys/iofunc.h>
#include <sys/dispatch.h>

#include "reflex_protocol.h"

static volatile sig_atomic_t g_running = 1;

static void on_sig(int sig) {
    (void)sig;
    g_running = 0;
}

static inline uint64_t cycles_to_ns(uint64_t delta_cycles, uint64_t cps) {
    if (cps == 0) return 0;
    uint64_t sec = delta_cycles / cps;
    uint64_t rem = delta_cycles % cps;
    return sec * 1000000000ULL + (rem * 1000000000ULL) / cps;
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

static void write_to_resmgr_device(const char *cmd_text) {
    int fd = open(REFLEX_DEV_SENSOR_PATH, O_WRONLY);
    if (fd >= 0) {
        (void)write(fd, cmd_text, strlen(cmd_text));
        close(fd);
    }
}

static uint64_t run_1000x_ipc_benchmark(int coid, uint64_t cps) {
    if (coid == -1) return 0;
    reflex_ipc_msg_t msg;
    reflex_ipc_reply_t rep;
    memset(&msg, 0, sizeof(msg));
    msg.msg.type = REFLEX_MSG_COMMAND;
    msg.msg.payload.command.cmd = CMD_RUN_JITTER_BENCH;
    MsgSend(coid, &msg, sizeof(msg), &rep, sizeof(rep));

    msg.msg.type = REFLEX_MSG_GET_TELEMETRY;
    uint64_t start = ClockCycles();
    const int iterations = 1000;
    for (int i = 0; i < iterations; i++) {
        if (MsgSend(coid, &msg, sizeof(msg), &rep, sizeof(rep)) == -1) break;
    }
    uint64_t total_ns = cycles_to_ns(ClockCycles() - start, cps);
    return total_ns / (uint64_t)iterations;
}

static void handle_client_command(const char *line, int *coid_ptr, uint64_t cps, uint64_t *bench_rtt_ns) {
    if (*coid_ptr == -1) *coid_ptr = connect_safety_ipc();
    int coid = *coid_ptr;

    reflex_ipc_msg_t msg;
    reflex_ipc_reply_t rep;
    memset(&msg, 0, sizeof(msg));
    msg.msg.type = REFLEX_MSG_COMMAND;

    int p1 = 0, p2 = 0, p3 = 1;
    if (sscanf(line, "TELEOP %d %d %d", &p1, &p2, &p3) >= 2) {
        if (coid != -1) {
            msg.msg.payload.command.cmd = CMD_TELEOP_TARGET;
            msg.msg.payload.command.param = p1;
            msg.msg.payload.command.aux1 = p2;
            msg.msg.payload.command.aux2 = p3;
            MsgSend(coid, &msg, sizeof(msg), &rep, sizeof(rep));
        }
    } else if (sscanf(line, "MODE %d", &p1) == 1) {
        if (coid != -1) {
            msg.msg.payload.command.cmd = CMD_SET_OP_MODE;
            msg.msg.payload.command.param = p1;
            MsgSend(coid, &msg, sizeof(msg), &rep, sizeof(rep));
        }
    } else if (sscanf(line, "SPIKE %d", &p1) == 1 || strncmp(line, "SPIKE", 5) == 0) {
        if (p1 <= 0) p1 = 8500;
        char dev_cmd[64];
        snprintf(dev_cmd, sizeof(dev_cmd), "SPIKE %d\n", p1);
        write_to_resmgr_device(dev_cmd);
        if (coid != -1) {
            msg.msg.payload.command.cmd = CMD_INJECT_FORCE_SPIKE;
            msg.msg.payload.command.param = p1;
            MsgSend(coid, &msg, sizeof(msg), &rep, sizeof(rep));
        }
    } else if (strncmp(line, "AI_ROGUE", 8) == 0) {
        if (coid != -1) {
            msg.msg.payload.command.cmd = CMD_TRIGGER_AI_ROGUE_DIVE;
            MsgSend(coid, &msg, sizeof(msg), &rep, sizeof(rep));
        }
    } else if (strncmp(line, "RESET", 5) == 0) {
        write_to_resmgr_device("RESET\n");
        if (coid != -1) {
            msg.msg.payload.command.cmd = CMD_RESET_SAFETY_LATCH;
            MsgSend(coid, &msg, sizeof(msg), &rep, sizeof(rep));
        }
    } else if (sscanf(line, "STORM %d", &p1) == 1) {
        if (coid != -1) {
            msg.msg.payload.command.cmd = CMD_SET_CPU_STORM;
            msg.msg.payload.command.param = p1;
            MsgSend(coid, &msg, sizeof(msg), &rep, sizeof(rep));
        }
    } else if (strncmp(line, "BENCH", 5) == 0) {
        if (coid != -1) {
            *bench_rtt_ns = run_1000x_ipc_benchmark(coid, cps);
        }
    }
}

int main(void) {
    signal(SIGINT, on_sig);
    signal(SIGTERM, on_sig);
    signal(SIGPIPE, SIG_IGN);

    struct sched_param sp;
    memset(&sp, 0, sizeof(sp));
    sp.sched_priority = REFLEX_PRIO_TELEMETRY;
    pthread_setschedparam(pthread_self(), SCHED_RR, &sp);

    uint64_t cps = SYSPAGE_ENTRY(qtime)->cycles_per_sec;

    int listen_fd = socket(AF_INET, SOCK_STREAM, 0);
    if (listen_fd < 0) return EXIT_FAILURE;

    int opt = 1;
    setsockopt(listen_fd, SOL_SOCKET, SO_REUSEADDR, &opt, sizeof(opt));

    struct sockaddr_in addr;
    memset(&addr, 0, sizeof(addr));
    addr.sin_family = AF_INET;
    addr.sin_addr.s_addr = htonl(INADDR_ANY);
    addr.sin_port = htons(REFLEX_TELEMETRY_TCP_PORT);

    if (bind(listen_fd, (struct sockaddr *)&addr, sizeof(addr)) < 0 || listen(listen_fd, 4) < 0) {
        perror("[telemetry-bridge] bind/listen");
        close(listen_fd);
        return EXIT_FAILURE;
    }

    printf("[telemetry-bridge] Listening on QNX 8.0 TCP 0.0.0.0:%d\n", REFLEX_TELEMETRY_TCP_PORT);
    fflush(stdout);

    int client_fd = -1;
    int coid = connect_safety_ipc();
    uint64_t last_bench_rtt_ns = 0;

    while (g_running) {
        fd_set rfds;
        FD_ZERO(&rfds);
        FD_SET(listen_fd, &rfds);
        int max_fd = listen_fd;
        if (client_fd >= 0) {
            FD_SET(client_fd, &rfds);
            if (client_fd > max_fd) max_fd = client_fd;
        }

        struct timeval tv = { .tv_sec = 0, .tv_usec = 33000 };
        int ready = select(max_fd + 1, &rfds, NULL, NULL, &tv);
        if (ready > 0) {
            if (FD_ISSET(listen_fd, &rfds)) {
                int new_fd = accept(listen_fd, NULL, NULL);
                if (new_fd >= 0) {
                    int nodelay = 1;
                    setsockopt(new_fd, IPPROTO_TCP, TCP_NODELAY, &nodelay, sizeof(nodelay));
                    if (client_fd >= 0) close(client_fd);
                    client_fd = new_fd;
                }
            }

            if (client_fd >= 0 && FD_ISSET(client_fd, &rfds)) {
                char rx[512];
                ssize_t n = recv(client_fd, rx, sizeof(rx) - 1, 0);
                if (n <= 0) {
                    close(client_fd);
                    client_fd = -1;
                } else {
                    rx[n] = '\0';
                    char *saveptr = NULL;
                    char *line = strtok_r(rx, "\r\n", &saveptr);
                    while (line != NULL) {
                        handle_client_command(line, &coid, cps, &last_bench_rtt_ns);
                        line = strtok_r(NULL, "\r\n", &saveptr);
                    }
                }
            }
        }

        if (client_fd >= 0) {
            if (coid == -1) coid = connect_safety_ipc();
            if (coid != -1) {
                reflex_ipc_msg_t msg;
                reflex_ipc_reply_t rep;
                memset(&msg, 0, sizeof(msg));
                msg.msg.type = REFLEX_MSG_GET_TELEMETRY;

                uint64_t t0 = ClockCycles();
                if (MsgSend(coid, &msg, sizeof(msg), &rep, sizeof(rep)) != -1) {
                    uint64_t rtt_ns = cycles_to_ns(ClockCycles() - t0, cps);
                    if (last_bench_rtt_ns > 0) rtt_ns = last_bench_rtt_ns;
                    reflex_telemetry_t *t = &rep.telemetry;

                    char json[1600];
                    int len = snprintf(
                        json, sizeof(json),
                        "{\"source\":\"QNX_8.0_MICROKERNEL\",\"arch\":\"x86_64\","
                        "\"uptime_ticks\":%" PRIu64 ",\"cps\":%" PRIu64 ","
                        "\"op_mode\":%u,\"tremor_on\":%u,"
                        "\"raw_x_um\":%d,\"raw_y_um\":%d,\"tremor_rej_um\":%d,"
                        "\"force_mn\":%d,\"peak_force_mn\":%d,"
                        "\"tip_x_um\":%d,\"tip_y_um\":%d,\"vel_um_s\":%d,"
                        "\"arm_state\":%u,\"halts\":%u,"
                        "\"gpos_y_um\":%d,\"gpos_stall_ms\":%u,\"gpos_perf\":%u,"
                        "\"contended_stall_ns\":%" PRIu64 ",\"max_contended_stall_ns\":%" PRIu64 ","
                        "\"ai_vel_um_s\":%d,\"ai_stiff\":%d,\"cbf_margin_um\":%d,"
                        "\"ai_rogue\":%u,\"ai_vetoes\":%u,\"ai_crashes\":%u,"
                        "\"reflex_ns\":%" PRIu64 ",\"min_reflex_ns\":%" PRIu64 ",\"max_reflex_ns\":%" PRIu64 ","
                        "\"jitter_ns\":%" PRId64 ",\"p99_jitter_ns\":%" PRIu64 ",\"max_jitter_ns\":%" PRIu64 ","
                        "\"ipc_count\":%" PRIu64 ",\"ipc_rtt_ns\":%" PRIu64 ","
                        "\"storm\":%u,\"hog_threads\":%u,\"hog_iters\":%" PRIu64 "}\n",
                        t->uptime_ticks, t->cycles_per_sec,
                        t->op_mode, t->tremor_sim_enabled,
                        t->raw_input_x_um, t->raw_input_y_um, t->tremor_rejected_um,
                        t->force_mn, t->peak_force_mn,
                        t->tip_x_um, t->tip_y_um, t->target_velocity_um_s,
                        t->arm_state, t->emergency_halts_count,
                        t->gpos_tip_y_um, t->gpos_stall_ms, t->gpos_perforations,
                        t->contended_stall_ns, t->max_contended_stall_ns,
                        t->ai_proposed_vel_um_s, t->ai_stiffness_mn_mm, t->cbf_margin_um,
                        t->ai_rogue_active, t->ai_vetoes_count, t->ai_crash_count,
                        t->last_reflex_latency_ns, t->min_reflex_latency_ns, t->max_reflex_latency_ns,
                        t->last_timer_jitter_ns, t->p99_timer_jitter_ns, t->max_timer_jitter_ns,
                        t->ipc_messages_processed, rtt_ns,
                        t->cpu_storm_active, t->cpu_hog_threads, t->cpu_hog_iterations
                    );
                    if (len > 0 && send(client_fd, json, (size_t)len, 0) <= 0) {
                        close(client_fd);
                        client_fd = -1;
                    }
                } else {
                    coid = -1;
                }
            }
        }
    }

    if (client_fd >= 0) close(client_fd);
    close(listen_fd);
    return EXIT_SUCCESS;
}
