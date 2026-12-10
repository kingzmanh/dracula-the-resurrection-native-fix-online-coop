/* checks net_join against a plain listening socket on 127.0.0.1 */
#include <windows.h>
#include <stdio.h>
#include <string.h>
#include "../net.h"
static void lg(const char *f, ...) { va_list a; va_start(a, f); vprintf(f, a); va_end(a); }
int main(void) {
    WSADATA w; SOCKET l, c; struct sockaddr_in a;
    unsigned int len; unsigned char ty; char b[16] = { 0 };
    int t, type, n;
    net_set_logger(lg);
    WSAStartup(MAKEWORD(2, 2), &w);
    l = socket(AF_INET, SOCK_STREAM, 0);
    memset(&a, 0, sizeof a); a.sin_family = AF_INET; a.sin_port = htons(27598); a.sin_addr.s_addr = inet_addr("127.0.0.1");
    bind(l, (struct sockaddr *)&a, sizeof a); listen(l, 1);
    net_join("127.0.0.1:27598", 27500);
    c = accept(l, NULL, NULL);
    for (t = 0; t < 50 && net_state() != NET_CONNECTED; t++) Sleep(20);
    printf("join state %d (3 = connected)\n", net_state());
    net_send(5, "vote", 4);
    recv(c, (char *)&len, 4, 0); recv(c, (char *)&ty, 1, 0); recv(c, b, len - 1, 0);
    printf("host side got type %d: %s\n", ty, b);
    len = 1 + 3; ty = 9; send(c, (char *)&len, 4, 0); send(c, (char *)&ty, 1, 0); send(c, "bye", 3, 0);
    for (t = 0; t < 50; t++) { char g[8] = { 0 }; if ((n = net_recv(&type, g, 8)) >= 0) { printf("joiner got type %d: %s\n", type, g); break; } Sleep(20); }
    net_stop();
    net_join("127.0.0.1:1", 27500);   /* nobody there */
    for (t = 0; t < 600 && net_state() == NET_JOINING; t++) Sleep(20);
    printf("joining a closed port: state %d (4 = failed)\n", net_state());
    return 0;
}
