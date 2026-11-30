/* Priority inversion over a fixed-priority channel.
 *   control (prio 50) asks the server for a result and waits for the reply.
 *   server  (prio 10) does the work, but its channel is created with _NTO_CHF_FIXED_PRIORITY,
 *           so it does not inherit control's priority.
 *   logger  (prio 30) starts spinning on the same CPU: it starves the server, and so,
 *           indirectly, the priority-50 control thread.
 * With the argument "inherit" the channel is normal: the server runs at 50 and the logger
 * cannot get in its way. Everything is pinned to CPU 0.
 * SPDX-License-Identifier: Apache-2.0 */
#include "common.h"
#include <unistd.h>

static int chid = -1;
static volatile int ready;

static void *server(void *a)
{
    pin_cpu0();
    chid = ChannelCreate(a ? 0 : _NTO_CHF_FIXED_PRIORITY);
    ready = 1;
    char buf[16];
    int rcvid = MsgReceive(chid, buf, sizeof buf, NULL);
    for (volatile unsigned long n = 0; n < 4000000000ul; n++) { }   /* the "work": many seconds of CPU */
    MsgReply(rcvid, 0, "done", 5);
    return NULL;
}

static void *control(void *a)
{
    (void)a;
    pin_cpu0();
    char reply[16];
    while (!ready) usleep(1000);
    int coid = ConnectAttach(0, 0, chid, _NTO_SIDE_CHANNEL, 0);
    MsgSend(coid, "compute", 8, reply, sizeof reply);
    return NULL;
}

static void *logger(void *a) { (void)a; pin_cpu0(); usleep(300000); spin_forever(); return NULL; }

int main(int argc, char **argv)
{
    int inherit = argc > 1 && strcmp(argv[1], "inherit") == 0;
    pthread_setname_np(pthread_self(), "main");
    start_thread("server", 10, server, inherit ? (void *)1 : NULL);
    pthread_t c = start_thread("control", 50, control, NULL);
    start_thread("logger", 30, logger, NULL);
    printf("demo_inversion: pid %d, %s channel\n", getpid(), inherit ? "inheriting" : "fixed-priority");
    fflush(stdout);
    pthread_join(c, NULL);
    return 0;
}
