/* Two servers that call each other while handling a request: a message-passing deadlock.
 * navd receives a request from mapd and, before replying, asks mapd for a map tile. mapd is
 * still waiting for navd's reply, so it never receives. Neither can ever run again.
 * SPDX-License-Identifier: Apache-2.0 */
#include "common.h"
#include <unistd.h>

int main(void)
{
    int pipefd[2];
    char buf[16];
    if (pipe(pipefd) != 0) die("pipe");
    int ch_nav = ChannelCreate(0);
    pid_t navd = getpid();
    pid_t mapd = fork();
    if (mapd < 0) die("fork");
    if (mapd == 0) {
        pthread_setname_np(pthread_self(), "mapd");
        int ch_map = ChannelCreate(0);
        if (write(pipefd[1], &ch_map, sizeof ch_map) != sizeof ch_map) die("write");
        int coid = ConnectAttach(0, navd, ch_nav, _NTO_SIDE_CHANNEL, 0);
        MsgSend(coid, "route?", 7, buf, sizeof buf);          /* waits for navd's reply forever */
        return 0;
    }
    pthread_setname_np(pthread_self(), "navd");
    int ch_map;
    if (read(pipefd[0], &ch_map, sizeof ch_map) != sizeof ch_map) die("read");
    printf("demo_deadlock: navd %d, mapd %d\n", navd, mapd);
    fflush(stdout);
    if (MsgReceive(ch_nav, buf, sizeof buf, NULL) < 0) die("MsgReceive");
    int coid = ConnectAttach(0, mapd, ch_map, _NTO_SIDE_CHANNEL, 0);
    MsgSend(coid, "tile?", 6, buf, sizeof buf);               /* mapd never receives: forever */
    return 0;
}
