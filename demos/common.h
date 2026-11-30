/* Helpers shared by the blockmap demo programs (QNX only).
 * SPDX-License-Identifier: Apache-2.0 */
#ifndef DEMO_COMMON_H
#define DEMO_COMMON_H
#include <pthread.h>
#include <sched.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/neutrino.h>

static inline void die(const char *what) { perror(what); exit(2); }

/* Start a named thread at a fixed SCHED_RR priority. */
static inline pthread_t start_thread(const char *name, int prio, void *(*fn)(void *), void *arg)
{
    pthread_attr_t a;
    struct sched_param sp = { .sched_priority = prio };
    pthread_t t;
    pthread_attr_init(&a);
    pthread_attr_setinheritsched(&a, PTHREAD_EXPLICIT_SCHED);
    pthread_attr_setschedpolicy(&a, SCHED_RR);
    pthread_attr_setschedparam(&a, &sp);
    if (pthread_create(&t, &a, fn, arg) != 0) die("pthread_create");
    pthread_setname_np(t, name);
    return t;
}

/* Keep the calling thread on CPU 0, so priorities decide who runs. */
static inline void pin_cpu0(void) { ThreadCtl(_NTO_TCTL_RUNMASK, (void *)(uintptr_t)1); }

static inline void spin_forever(void) { for (volatile unsigned long n = 0;; n++) { } }
#endif
