/* One slow server, six clients: a bottleneck. The server takes two seconds per request;
 * one client is being served, the rest queue up behind it.
 * SPDX-License-Identifier: Apache-2.0 */
#include "common.h"
#include <unistd.h>

static int coid;

static void *client(void *a) { (void)a; char r[8]; for (;;) MsgSend(coid, "fetch", 6, r, sizeof r); return NULL; }

int main(void)
{
    int pipefd[2];
    if (pipe(pipefd) != 0) die("pipe");
    pid_t server = fork();
    if (server < 0) die("fork");
    if (server == 0) {
        pthread_setname_np(pthread_self(), "storage");
        int chid = ChannelCreate(0);
        if (write(pipefd[1], &chid, sizeof chid) != sizeof chid) die("write");
        char buf[8];
        for (;;) {
            int rcvid = MsgReceive(chid, buf, sizeof buf, NULL);
            sleep(2);                                          /* slow disk */
            MsgReply(rcvid, 0, "ok", 3);
        }
    }
    int chid;
    if (read(pipefd[0], &chid, sizeof chid) != sizeof chid) die("read");
    coid = ConnectAttach(0, server, chid, _NTO_SIDE_CHANNEL, 0);
    char name[16];
    for (int i = 1; i <= 6; i++) { snprintf(name, sizeof name, "client-%d", i); start_thread(name, 10, client, NULL); }
    pthread_setname_np(pthread_self(), "main");
    printf("demo_bottleneck: clients %d, storage %d\n", getpid(), server);
    fflush(stdout);
    pause();
    return 0;
}
