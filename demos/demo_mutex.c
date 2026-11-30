/* Two threads take the same two locks in opposite order: a mutex deadlock. main then joins
 * the writer and is stuck behind it.
 * SPDX-License-Identifier: Apache-2.0 */
#include "common.h"
#include <unistd.h>

static pthread_mutex_t config = PTHREAD_MUTEX_INITIALIZER, cache = PTHREAD_MUTEX_INITIALIZER;

static void *writer(void *a) { (void)a; pthread_mutex_lock(&config); usleep(100000); pthread_mutex_lock(&cache); return NULL; }
static void *reader(void *a) { (void)a; pthread_mutex_lock(&cache); usleep(100000); pthread_mutex_lock(&config); return NULL; }

int main(void)
{
    pthread_setname_np(pthread_self(), "main");
    pthread_t w = start_thread("writer", 10, writer, NULL);
    start_thread("reader", 10, reader, NULL);
    printf("demo_mutex: pid %d\n", getpid());
    fflush(stdout);
    pthread_join(w, NULL);                                     /* forever */
    return 0;
}
