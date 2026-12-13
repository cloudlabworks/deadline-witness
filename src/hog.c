/*
 * hog: CPU load generator for the overload test.
 *
 * Starts -c busy threads at SCHED_FIFO priority -P, each spinning for -s ms,
 * then exits. Pick a priority above the writer and below the witness
 * deadline thread: the writer starves, and the witness must still detect the
 * missed deadlines and send STOP on time.
 *
 * Copyright 2026 Alex Alvord
 * SPDX-License-Identifier: Apache-2.0
 */

#include <pthread.h>
#include <sched.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <unistd.h>

static uint64_t spin_ns;

static uint64_t now_ns(void)
{
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (uint64_t)ts.tv_sec * 1000000000ULL + (uint64_t)ts.tv_nsec;
}

static void *spin(void *arg)
{
    (void)arg;
    uint64_t end = now_ns() + spin_ns;
    volatile uint64_t x = 0;
    while (now_ns() < end)
        x++;
    return NULL;
}

int main(int argc, char **argv)
{
    int prio = 30, count = 2, opt;
    unsigned long ms = 300;
    while ((opt = getopt(argc, argv, "P:c:s:")) != -1) {
        switch (opt) {
        case 'P': prio = atoi(optarg); break;
        case 'c': count = atoi(optarg); break;
        case 's': ms = strtoul(optarg, NULL, 10); break;
        default:
            fprintf(stderr, "usage: %s [-P prio] [-c threads] [-s spin_ms]\n", argv[0]);
            return EXIT_FAILURE;
        }
    }
    if (count < 1 || count > 64 || ms == 0 || ms > 5000) {
        fprintf(stderr, "hog: threads 1..64, spin_ms 1..5000\n");
        return EXIT_FAILURE;
    }
    spin_ns = (uint64_t)ms * 1000000ULL;

    pthread_t tids[64];
    pthread_attr_t ta;
    struct sched_param sp = { .sched_priority = prio };
    pthread_attr_init(&ta);
    pthread_attr_setinheritsched(&ta, PTHREAD_EXPLICIT_SCHED);
    pthread_attr_setschedpolicy(&ta, SCHED_FIFO);
    pthread_attr_setschedparam(&ta, &sp);
    for (int i = 0; i < count; i++) {
        int rc = pthread_create(&tids[i], &ta, spin, NULL);
        if (rc != 0) {
            fprintf(stderr, "hog: pthread_create: %s\n", strerror(rc));
            return EXIT_FAILURE;
        }
    }
    for (int i = 0; i < count; i++)
        pthread_join(tids[i], NULL);
    printf("hog: %d threads at FIFO %d spun %lu ms\n", count, prio, ms);
    return EXIT_SUCCESS;
}
