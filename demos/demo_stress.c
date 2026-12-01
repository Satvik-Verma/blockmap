/* A busy system with one hidden problem. 24 server processes form a pipeline (each forwards
 * requests to the next), 12 client processes with 3 threads each keep it busy, and somewhere
 * in the middle three servers are wired into a send cycle. blockmap must report exactly the
 * cycle, not the traffic, and stay fast with a few hundred threads.
 * SPDX-License-Identifier: Apache-2.0 */
#include "common.h"
#include <signal.h>
#include <unistd.h>

#define SERVERS 24
#define CLIENTS 12
#define CYCLE_AT 10           /* servers 10, 11, 12 form the deadlock */

static int chids[SERVERS];
static pid_t pids[SERVERS];

static int connect_to(int i) { return ConnectAttach(0, pids[i], chids[i], _NTO_SIDE_CHANNEL, 0); }

/* A pipeline server: receive, pass the request on to the next server (if any), reply. */
static void serve(int i, int pipein)
{
    char name[16];
    snprintf(name, sizeof name, "stage-%02d", i);
    pthread_setname_np(pthread_self(), name);
    int ch = ChannelCreate(0);
    if (write(pipein, &ch, sizeof ch) != sizeof ch) die("write");
    /* Wait until the parent has handed out every server's channel, then read them back. */
    int r = read(STDIN_FILENO, chids, sizeof chids) + read(STDIN_FILENO, pids, sizeof pids);
    (void)r;
    int next = (i + 1 < SERVERS && i != CYCLE_AT + 2) ? connect_to(i + 1) : -1;
    if (i == CYCLE_AT + 2) next = connect_to(CYCLE_AT);              /* closes the cycle */
    char buf[16];
    for (;;) {
        int rcvid = MsgReceive(ch, buf, sizeof buf, NULL);
        if (rcvid < 0) continue;
        if (next >= 0) MsgSend(next, buf, sizeof buf, buf, sizeof buf);
        usleep(2000);
        MsgReply(rcvid, 0, "ok", 3);
    }
}

static void *client(void *arg)
{
    int target = (int)(intptr_t)arg;
    int coid = connect_to(target);
    char r[16];
    for (;;) { MsgSend(coid, "work", 5, r, sizeof r); usleep(5000); }
    return NULL;
}

int main(void)
{
    int pipes[SERVERS][2], feed[SERVERS][2];
    pthread_setname_np(pthread_self(), "main");
    for (int i = 0; i < SERVERS; i++) {
        if (pipe(pipes[i]) || pipe(feed[i])) die("pipe");
        pid_t p = fork();
        if (p < 0) die("fork");
        if (p == 0) { dup2(feed[i][0], STDIN_FILENO); serve(i, pipes[i][1]); }
        pids[i] = p;
    }
    for (int i = 0; i < SERVERS; i++) if (read(pipes[i][0], &chids[i], sizeof chids[i]) != sizeof chids[i]) die("read");
    for (int i = 0; i < SERVERS; i++) {
        if (write(feed[i][1], chids, sizeof chids) != sizeof chids || write(feed[i][1], pids, sizeof pids) != sizeof pids) die("feed");
    }
    usleep(200000);
    for (int c = 0; c < CLIENTS; c++) {
        pid_t p = fork();
        if (p < 0) die("fork");
        if (p == 0) {
            char name[16];
            pthread_setname_np(pthread_self(), "client-main");
            for (int t = 0; t < 3; t++) {
                /* Most clients enter the pipeline after the cycle; two enter at the cycle. */
                int target = (c < 2) ? CYCLE_AT : CYCLE_AT + 3 + (c + t) % (SERVERS - CYCLE_AT - 3);
                snprintf(name, sizeof name, "client-%02d.%d", c, t);
                start_thread(name, 10, client, (void *)(intptr_t)target);
            }
            pause();
        }
    }
    printf("demo_stress: %d servers, %d clients x 3 threads, cycle at stages %d-%d\n", SERVERS, CLIENTS, CYCLE_AT, CYCLE_AT + 2);
    fflush(stdout);
    pause();
    return 0;
}
