/* checks net.c on its own: two connections in one process over 127.0.0.1 */
#include <windows.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "../net.h"
static void lg(const char *f, ...) { va_list a; va_start(a, f); vprintf(f, a); va_end(a); }
int main(void) {
    static unsigned char big[1 << 20], got[1 << 20];
    int type, n, i, t;
    net_set_logger(lg);
    /* host and join in one process is not possible with one net.c instance, so: host here,
       a raw socket client below */
    if (!net_host(27599, 0)) { printf("host failed\n"); return 1; }
    Sleep(300);
    {
        WSADATA w; SOCKET s; struct sockaddr_in a;
        unsigned int len; unsigned char ty;
        WSAStartup(MAKEWORD(2, 2), &w);
        s = socket(AF_INET, SOCK_STREAM, 0);
        memset(&a, 0, sizeof a); a.sin_family = AF_INET; a.sin_port = htons(27599); a.sin_addr.s_addr = inet_addr("127.0.0.1");
        if (connect(s, (struct sockaddr *)&a, sizeof a)) { printf("connect failed\n"); return 1; }
        for (t = 0; t < 50 && net_state() != NET_CONNECTED; t++) Sleep(20);
        printf("host state %d (3 = connected)\n", net_state());
        /* client -> host: a small message and a 1 MB one */
        len = 1 + 5; ty = 7; send(s, (char *)&len, 4, 0); send(s, (char *)&ty, 1, 0); send(s, "hello", 5, 0);
        for (i = 0; i < (int)sizeof big; i++) big[i] = (unsigned char)(i * 7);
        len = 1 + sizeof big; ty = 2; send(s, (char *)&len, 4, 0); send(s, (char *)&ty, 1, 0);
        { int left = sizeof big; char *p = (char *)big; while (left > 0) { int r = send(s, p, left, 0); if (r <= 0) break; p += r; left -= r; } }
        for (t = 0; t < 100; t++) {
            n = net_recv(&type, got, sizeof got);
            if (n >= 0) {
                printf("host got type %d, %d bytes%s\n", type, n,
                       type == 2 ? (memcmp(got, big, sizeof big) ? " (DIFFERENT)" : " (same)") : "");
                if (type == 2) break;
            } else Sleep(20);
        }
        /* host -> client */
        net_send(4, "state!", 6);
        recv(s, (char *)&len, 4, 0); recv(s, (char *)&ty, 1, 0);
        { char b[16] = { 0 }; recv(s, b, len - 1, 0); printf("client got type %d: %s\n", ty, b); }
        closesocket(s);
        for (t = 0; t < 50 && net_state() == NET_CONNECTED; t++) Sleep(20);
        printf("after the client left: state %d (5 = lost)\n", net_state());
    }
    net_stop();
    printf("stopped: state %d\n", net_state());
    return 0;
}
