/*
 * deadline-witness: /dev/witness resource manager for QNX 8.0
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
    fprintf(receipts, "%s\n", line);
    fflush(receipts);
    if (verbose) {
        printf("%s\n", line);
        fflush(stdout);
    }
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

    n_events++;
    last_seq = n_events;
    last_event_ns = t;
    armed = 1;
    receipt("{\"kind\":\"event\",\"seq\":%llu,\"t_ns\":%llu,\"bytes\":%zu,\"payload\":\"%s\"}",
            (unsigned long long)last_seq, (unsigned long long)t, nbytes, payload);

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

    int len = snprintf(buf, sizeof buf,
                       "events=%llu misses=%llu stops=%llu ticks=%llu period_ns=%llu deadline_ns=%llu\n",
                       (unsigned long long)n_events, (unsigned long long)n_misses,
                       (unsigned long long)n_stops, (unsigned long long)n_ticks,
                       (unsigned long long)period_ns, (unsigned long long)deadline_ns);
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
    n_stops++;
    receipt("{\"kind\":\"stop\",\"seq\":%llu,\"t_ns\":%llu}",
            (unsigned long long)ctp->msg->pulse.value.sival_int,
            (unsigned long long)now_ns());
    return 0;
}

/* Timer pulse handler: tick + deadline check. */
static int on_tick(message_context_t *ctp, int code, unsigned flags, void *handle)
{
    (void)ctp; (void)code; (void)flags; (void)handle;
    uint64_t t = now_ns();
    n_ticks++;
    if (tick_log_every && (n_ticks % tick_log_every) == 0)
        receipt("{\"kind\":\"tick\",\"n\":%llu,\"t_ns\":%llu}",
                (unsigned long long)n_ticks, (unsigned long long)t);

    if (armed && t - last_event_ns > deadline_ns) {
        n_misses++;
        armed = 0;
        receipt("{\"kind\":\"miss\",\"seq\":%llu,\"t_ns\":%llu,\"age_ns\":%llu,\"deadline_ns\":%llu}",
                (unsigned long long)last_seq, (unsigned long long)t,
                (unsigned long long)(t - last_event_ns), (unsigned long long)deadline_ns);
        if (MsgSendPulse(stop_coid, -1, stop_code, (int)last_seq) == -1)
            receipt("{\"kind\":\"error\",\"what\":\"MsgSendPulse\",\"errno\":%d}", errno);
    }
    return 0;
}

static void usage(const char *argv0)
{
    fprintf(stderr,
            "usage: %s [-p period_ms] [-d deadline_ms] [-o receipts.jsonl] [-n path] [-t tick_log_every] [-v]\n",
            argv0);
}

int main(int argc, char **argv)
{
    const char *path = DEFAULT_PATH;
    const char *out  = DEFAULT_RECEIPTS;
    int opt;

    while ((opt = getopt(argc, argv, "p:d:o:n:t:v")) != -1) {
        switch (opt) {
        case 'p': period_ns   = strtoull(optarg, NULL, 10) * 1000000ULL; break;
        case 'd': deadline_ns = strtoull(optarg, NULL, 10) * 1000000ULL; break;
        case 'o': out = optarg; break;
        case 'n': path = optarg; break;
        case 't': tick_log_every = (unsigned)strtoul(optarg, NULL, 10); break;
        case 'v': verbose = 1; break;
        default:  usage(argv[0]); return EXIT_FAILURE;
        }
    }
    if (period_ns == 0 || deadline_ns == 0) {
        usage(argv[0]);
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

    /* Side-channel connection to our own channel, used for timer and STOP pulses. */
    int coid = message_connect(dpp, MSG_FLAG_SIDE_CHANNEL);
    if (coid == -1) {
        perror("message_connect");
        return EXIT_FAILURE;
    }
    stop_coid = coid;

    int tick_code = pulse_attach(dpp, MSG_FLAG_ALLOC_PULSE, 0, on_tick, NULL);
    stop_code     = pulse_attach(dpp, MSG_FLAG_ALLOC_PULSE, 0, on_stop, NULL);
    if (tick_code == -1 || stop_code == -1) {
        perror("pulse_attach");
        return EXIT_FAILURE;
    }

    struct sigevent ev;
    SIGEV_PULSE_INIT(&ev, coid, SIGEV_PULSE_PRIO_INHERIT, tick_code, 0);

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

    receipt("{\"kind\":\"start\",\"path\":\"%s\",\"t_ns\":%llu,\"period_ns\":%llu,\"deadline_ns\":%llu,\"pid\":%d}",
            path, (unsigned long long)now_ns(), (unsigned long long)period_ns,
            (unsigned long long)deadline_ns, (int)getpid());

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
