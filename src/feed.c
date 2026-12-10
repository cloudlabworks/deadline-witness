/*
 * feed: test client for /dev/witness
 *
 * Writes N events at a fixed interval. With -g K -G ms it inserts one gap of
 * the given length after event K, which should make the witness record a
 * deadline miss and a STOP pulse when the gap exceeds the deadline.
 *
 * Copyright 2026 Alex Alvord
 * SPDX-License-Identifier: Apache-2.0
 */

#include <errno.h>
#include <fcntl.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <unistd.h>

static void sleep_ms(unsigned long ms)
{
    struct timespec ts = { (time_t)(ms / 1000), (long)(ms % 1000) * 1000000L };
    while (nanosleep(&ts, &ts) == -1 && errno == EINTR) { }
}

int main(int argc, char **argv)
{
    const char *path = "/dev/witness";
    unsigned long count = 10, interval_ms = 20, gap_after = 0, gap_ms = 0;
    int opt;

    while ((opt = getopt(argc, argv, "n:i:g:G:p:")) != -1) {
        switch (opt) {
        case 'n': count = strtoul(optarg, NULL, 10); break;
        case 'i': interval_ms = strtoul(optarg, NULL, 10); break;
        case 'g': gap_after = strtoul(optarg, NULL, 10); break;
        case 'G': gap_ms = strtoul(optarg, NULL, 10); break;
        case 'p': path = optarg; break;
        default:
            fprintf(stderr, "usage: %s [-n count] [-i interval_ms] [-g gap_after] [-G gap_ms] [-p path]\n", argv[0]);
            return EXIT_FAILURE;
        }
    }

    int fd = open(path, O_WRONLY);
    if (fd == -1) {
        perror("open");
        return EXIT_FAILURE;
    }
    for (unsigned long i = 1; i <= count; i++) {
        char buf[64];
        int len = snprintf(buf, sizeof buf, "evt %lu", i);
        if (write(fd, buf, (size_t)len) != len) {
            perror("write");
            return EXIT_FAILURE;
        }
        if (gap_after && i == gap_after)
            sleep_ms(gap_ms);
        else if (i < count)
            sleep_ms(interval_ms);
    }
    close(fd);
    printf("feed: wrote %lu events to %s\n", count, path);
    return EXIT_SUCCESS;
}
