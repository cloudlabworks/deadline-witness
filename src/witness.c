/*
 * deadline-witness: /dev/witness resource manager for QNX 8.0
 *
 * Step 6: the deadline check runs on its own SCHED_FIFO thread (default
 * priority 40, -P), above the resource manager's dispatch thread, so a busy
 * or starved writer cannot delay the check. Shared state is guarded by
 * priority-inheritance mutexes. The timer pulse and the STOP pulse carry the
 * deadline thread's priority, so the receiver is boosted to handle them.
 *
 * Step 5 core (IPC demo):
 *   - resmgr_attach() registers /dev/witness in the QNX path space.
 *   - Every write() to /dev/witness is an "event": it gets a sequence number,
 *     a CLOCK_MONOTONIC timestamp and a JSON-lines receipt.
 *   - A periodic timer delivers a pulse (timer_create + SIGEV_PULSE) to the
 *     same dispatch loop. On each tick the deadline check runs: if the last
 *     event is older than the deadline, a "miss" receipt is written and a
 *     STOP pulse is sent (MsgSendPulse) on a side-channel connection.
 *   - read() on /dev/witness returns the counters.
 *
 * Copyright 2026 Alex Alvord
 * SPDX-License-Identifier: Apache-2.0
 */

#include <errno.h>
#include <stdarg.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <unistd.h>
#include <signal.h>
#include <pthread.h>
#include <sched.h>
#include <sys/iofunc.h>
#include <sys/dispatch.h>
#include <sys/neutrino.h>

#define DEFAULT_PATH      "/dev/witness"
#define DEFAULT_RECEIPTS  "/tmp/witness.jsonl"
#define MAX_PAYLOAD       200

static resmgr_connect_funcs_t connect_funcs;
static resmgr_io_funcs_t      io_funcs;
static iofunc_attr_t          attr;

static FILE     *receipts;
static int       verbose;
static uint64_t  period_ns   = 10ULL * 1000000ULL;   /* timer tick, 10 ms */
static uint64_t  deadline_ns = 50ULL * 1000000ULL;   /* per-event deadline, 50 ms */
static unsigned  tick_log_every = 100;               /* tick receipt every N ticks */

static uint64_t  n_events, n_misses, n_stops, n_ticks;
static uint64_t  last_event_ns, last_seq;
static int       armed;                              /* waiting for next event */

static pthread_mutex_t state_mx;                    /* PRIO_INHERIT, guards counters */
static pthread_mutex_t rc_mx;                       /* PRIO_INHERIT, guards receipts file */
static int       dl_prio = 40;                      /* deadline thread SCHED_FIFO priority */
static int       dl_chid = -1;
static uint64_t  last_tick_ns, max_late_ns;

#define TICK_CODE (_PULSE_CODE_MINAVAIL)

static int       stop_coid = -1;
static int       stop_code = -1;

static uint64_t now_ns(void)
{
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (uint64_t)ts.tv_sec * 1000000000ULL + (uint64_t)ts.tv_nsec;
}

static void receipt(const char *fmt, ...)
{
    char line[512];
    va_list ap;
    va_start(ap, fmt);
    vsnprintf(line, sizeof line, fmt, ap);
    va_end(ap);
    pthread_mutex_lock(&rc_mx);
    fprintf(receipts, "%s\n", line);
    fflush(receipts);
    if (verbose) {
        printf("%s\n", line);
        fflush(stdout);
    }
    pthread_mutex_unlock(&rc_mx);
}

/* Copy payload into a JSON-safe string (drop control chars, escape quotes). */
static void json_safe(char *dst, size_t dstlen, const char *src, size_t srclen)
{
    size_t j = 0;
    for (size_t i = 0; i < srclen && j + 2 < dstlen; i++) {
        unsigned char c = (unsigned char)src[i];
        if (c < 0x20 || c == 0x7f) continue;
        if (c == '"' || c == '\\') dst[j++] = '\\';
        dst[j++] = (char)c;
    }
    dst[j] = '\0';
}

static int io_write(resmgr_context_t *ctp, io_write_t *msg, RESMGR_OCB_T *ocb)
{
    int status;
    char raw[MAX_PAYLOAD + 1];
    char payload[2 * MAX_PAYLOAD + 1];

    if ((status = iofunc_write_verify(ctp, msg, ocb, NULL)) != EOK)
        return status;
    if ((msg->i.xtype & _IO_XTYPE_MASK) != _IO_XTYPE_NONE)
        return ENOSYS;

    uint64_t t = now_ns();
    size_t nbytes = _IO_WRITE_GET_NBYTES(msg);
    size_t take = nbytes < MAX_PAYLOAD ? nbytes : MAX_PAYLOAD;
    ssize_t got = resmgr_msgread(ctp, raw, take, sizeof(msg->i));
    if (got < 0)
        return errno;
    json_safe(payload, sizeof payload, raw, (size_t)got);

    pthread_mutex_lock(&state_mx);
    t = now_ns();                       /* timestamp under the lock: ordered with the deadline check */
    n_events++;
    last_seq = n_events;
    last_event_ns = t;
    armed = 1;
    receipt("{\"kind\":\"event\",\"seq\":%llu,\"t_ns\":%llu,\"bytes\":%zu,\"payload\":\"%s\"}",
            (unsigned long long)last_seq, (unsigned long long)t, nbytes, payload);
    pthread_mutex_unlock(&state_mx);

    _IO_SET_WRITE_NBYTES(ctp, nbytes);
    if (nbytes > 0)
        ocb->attr->flags |= IOFUNC_ATTR_MTIME | IOFUNC_ATTR_CTIME;
    return EOK;
}

static int io_read(resmgr_context_t *ctp, io_read_t *msg, RESMGR_OCB_T *ocb)
{
    int status;
    char buf[256];

    if ((status = iofunc_read_verify(ctp, msg, ocb, NULL)) != EOK)
        return status;
    if ((msg->i.xtype & _IO_XTYPE_MASK) != _IO_XTYPE_NONE)
        return ENOSYS;

    pthread_mutex_lock(&state_mx);
    int len = snprintf(buf, sizeof buf,
                       "events=%llu misses=%llu stops=%llu ticks=%llu period_ns=%llu deadline_ns=%llu\n",
                       (unsigned long long)n_events, (unsigned long long)n_misses,
                       (unsigned long long)n_stops, (unsigned long long)n_ticks,
                       (unsigned long long)period_ns, (unsigned long long)deadline_ns);
    pthread_mutex_unlock(&state_mx);
    off_t off = ocb->offset;
    if (off >= len) {
        MsgReply(ctp->rcvid, 0, NULL, 0);
        return _RESMGR_NOREPLY;
    }
    size_t want = _IO_READ_GET_NBYTES(msg);
    size_t n = (size_t)(len - off);
    if (n > want) n = want;
    ocb->offset += n;
    MsgReply(ctp->rcvid, (long)n, buf + off, n);
    return _RESMGR_NOREPLY;
}

/* STOP pulse handler: in the full build this goes to the actuator side. */
static int on_stop(message_context_t *ctp, int code, unsigned flags, void *handle)
{
    (void)code; (void)flags; (void)handle;
    pthread_mutex_lock(&state_mx);
    n_stops++;
    pthread_mutex_unlock(&state_mx);
    receipt("{\"kind\":\"stop\",\"seq\":%llu,\"t_ns\":%llu}",
            (unsigned long long)ctp->msg->pulse.value.sival_int,
            (unsigned long long)now_ns());
    return 0;
}

/* Deadline thread: SCHED_FIFO, receives the timer pulse on a private channel. */
static void *deadline_thread(void *arg)
{
    (void)arg;
    struct _pulse pulse;
    for (;;) {
        if (MsgReceivePulse(dl_chid, &pulse, sizeof pulse, NULL) == -1) {
            receipt("{\"kind\":\"error\",\"what\":\"MsgReceivePulse\",\"errno\":%d}", errno);
            continue;
        }
        if (pulse.code != TICK_CODE)
            continue;

        pthread_mutex_lock(&state_mx);
        uint64_t t = now_ns();
        n_ticks++;
        if (last_tick_ns && t - last_tick_ns > period_ns && t - last_tick_ns - period_ns > max_late_ns)
            max_late_ns = t - last_tick_ns - period_ns;
        last_tick_ns = t;
        if (tick_log_every && (n_ticks % tick_log_every) == 0)
            receipt("{\"kind\":\"tick\",\"n\":%llu,\"t_ns\":%llu,\"max_late_ns\":%llu}",
                    (unsigned long long)n_ticks, (unsigned long long)t,
                    (unsigned long long)max_late_ns);

        if (armed && t - last_event_ns > deadline_ns) {
            n_misses++;
            armed = 0;
            uint64_t seq = last_seq;
            receipt("{\"kind\":\"miss\",\"seq\":%llu,\"t_ns\":%llu,\"age_ns\":%llu,\"deadline_ns\":%llu}",
                    (unsigned long long)seq, (unsigned long long)t,
                    (unsigned long long)(t - last_event_ns), (unsigned long long)deadline_ns);
            pthread_mutex_unlock(&state_mx);
            if (MsgSendPulse(stop_coid, dl_prio, stop_code, (int)seq) == -1)
                receipt("{\"kind\":\"error\",\"what\":\"MsgSendPulse\",\"errno\":%d}", errno);
            continue;
        }
        pthread_mutex_unlock(&state_mx);
    }
    return NULL;
}

static int init_pi_mutex(pthread_mutex_t *m)
{
    pthread_mutexattr_t ma;
    pthread_mutexattr_init(&ma);
    pthread_mutexattr_setprotocol(&ma, PTHREAD_PRIO_INHERIT);
    int rc = pthread_mutex_init(m, &ma);
    pthread_mutexattr_destroy(&ma);
    return rc;
}

static void usage(const char *argv0)
{
    fprintf(stderr,
            "usage: %s [-p period_ms] [-d deadline_ms] [-P deadline_prio] [-o receipts.jsonl] [-n path] [-t tick_log_every] [-v]\n",
            argv0);
}

int main(int argc, char **argv)
{
    const char *path = DEFAULT_PATH;
    const char *out  = DEFAULT_RECEIPTS;
    int opt;

    while ((opt = getopt(argc, argv, "p:d:P:o:n:t:v")) != -1) {
        switch (opt) {
        case 'p': period_ns   = strtoull(optarg, NULL, 10) * 1000000ULL; break;
        case 'd': deadline_ns = strtoull(optarg, NULL, 10) * 1000000ULL; break;
        case 'P': dl_prio = atoi(optarg); break;
        case 'o': out = optarg; break;
        case 'n': path = optarg; break;
        case 't': tick_log_every = (unsigned)strtoul(optarg, NULL, 10); break;
        case 'v': verbose = 1; break;
        default:  usage(argv[0]); return EXIT_FAILURE;
        }
    }
    if (period_ns == 0 || deadline_ns == 0 || dl_prio < 1 || dl_prio > 254) {
        usage(argv[0]);
        return EXIT_FAILURE;
    }

    if (init_pi_mutex(&state_mx) != EOK || init_pi_mutex(&rc_mx) != EOK) {
        fprintf(stderr, "pthread_mutex_init failed\n");
        return EXIT_FAILURE;
    }

    receipts = fopen(out, "a");
    if (receipts == NULL) {
        perror("fopen receipts");
        return EXIT_FAILURE;
    }

    dispatch_t *dpp = dispatch_create_channel(-1, DISPATCH_FLAG_NOLOCK);
    if (dpp == NULL) {
        perror("dispatch_create_channel");
        return EXIT_FAILURE;
    }

    iofunc_func_init(_RESMGR_CONNECT_NFUNCS, &connect_funcs, _RESMGR_IO_NFUNCS, &io_funcs);
    io_funcs.write = io_write;
    io_funcs.read  = io_read;
    iofunc_attr_init(&attr, S_IFCHR | 0666, NULL, NULL);

    resmgr_attr_t rattr;
    memset(&rattr, 0, sizeof rattr);
    rattr.nparts_max   = 1;
    rattr.msg_max_size = 2048;

    if (resmgr_attach(dpp, &rattr, path, _FTYPE_ANY, 0, &connect_funcs, &io_funcs, &attr) == -1) {
        perror("resmgr_attach");
        return EXIT_FAILURE;
    }

    /* Side-channel connection to the dispatch channel, used for STOP pulses. */
    int coid = message_connect(dpp, MSG_FLAG_SIDE_CHANNEL);
    if (coid == -1) {
        perror("message_connect");
        return EXIT_FAILURE;
    }
    stop_coid = coid;

    stop_code = pulse_attach(dpp, MSG_FLAG_ALLOC_PULSE, 0, on_stop, NULL);
    if (stop_code == -1) {
        perror("pulse_attach");
        return EXIT_FAILURE;
    }

    /* Private channel for the deadline thread; the timer pulse goes there at dl_prio. */
    dl_chid = ChannelCreate(0);
    if (dl_chid == -1) {
        perror("ChannelCreate");
        return EXIT_FAILURE;
    }
    int dl_coid = ConnectAttach(0, 0, dl_chid, _NTO_SIDE_CHANNEL, 0);
    if (dl_coid == -1) {
        perror("ConnectAttach");
        return EXIT_FAILURE;
    }

    pthread_attr_t ta;
    struct sched_param sp = { .sched_priority = dl_prio };
    pthread_attr_init(&ta);
    pthread_attr_setinheritsched(&ta, PTHREAD_EXPLICIT_SCHED);
    pthread_attr_setschedpolicy(&ta, SCHED_FIFO);
    pthread_attr_setschedparam(&ta, &sp);
    pthread_t dl_tid;
    int rc = pthread_create(&dl_tid, &ta, deadline_thread, NULL);
    pthread_attr_destroy(&ta);
    if (rc != EOK) {
        fprintf(stderr, "pthread_create deadline thread: %s\n", strerror(rc));
        return EXIT_FAILURE;
    }
    int got_policy = -1;
    struct sched_param got_sp = { 0 };
    pthread_getschedparam(dl_tid, &got_policy, &got_sp);

    struct sigevent ev;
    SIGEV_PULSE_INIT(&ev, dl_coid, dl_prio, TICK_CODE, 0);

    timer_t tid;
    if (timer_create(CLOCK_MONOTONIC, &ev, &tid) == -1) {
        perror("timer_create");
        return EXIT_FAILURE;
    }
    struct itimerspec its;
    its.it_value.tv_sec     = (time_t)(period_ns / 1000000000ULL);
    its.it_value.tv_nsec    = (long)(period_ns % 1000000000ULL);
    its.it_interval         = its.it_value;
    if (timer_settime(tid, 0, &its, NULL) == -1) {
        perror("timer_settime");
        return EXIT_FAILURE;
    }

    receipt("{\"kind\":\"start\",\"path\":\"%s\",\"t_ns\":%llu,\"period_ns\":%llu,\"deadline_ns\":%llu,\"pid\":%d,"
            "\"deadline_policy\":\"%s\",\"deadline_prio\":%d}",
            path, (unsigned long long)now_ns(), (unsigned long long)period_ns,
            (unsigned long long)deadline_ns, (int)getpid(),
            got_policy == SCHED_FIFO ? "SCHED_FIFO" : "OTHER", got_sp.sched_priority);

    dispatch_context_t *ctp = dispatch_context_alloc(dpp);
    if (ctp == NULL) {
        perror("dispatch_context_alloc");
        return EXIT_FAILURE;
    }
    for (;;) {
        if ((ctp = dispatch_block(ctp)) == NULL) {
            perror("dispatch_block");
            return EXIT_FAILURE;
        }
        dispatch_handler(ctp);
    }
}
