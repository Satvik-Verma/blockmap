/* Prints how QNX 8.0 encodes a mutex owner, by reading a mutex this process holds. */
#include <pthread.h>
#include <stdio.h>
#include <unistd.h>
#include <sys/neutrino.h>
static pthread_mutex_t m = PTHREAD_MUTEX_INITIALIZER;
static void *holder(void *a) { (void)a; pthread_mutex_lock(&m); printf("holder tid %d\n", gettid()); fflush(stdout); sleep(3); pthread_mutex_unlock(&m); return NULL; }
int main(void) {
    pthread_t t; pthread_create(&t, NULL, holder, NULL); sleep(1);
    printf("pid %d main tid %d owner raw 0x%08x count 0x%08x\n", getpid(), gettid(), m.__owner, m.__u.__count);
    pthread_mutex_lock(&m);
    printf("after lock by main: owner raw 0x%08x\n", m.__owner);
    pthread_mutex_unlock(&m); pthread_join(t, NULL); return 0;
}
