/* runs the host-address finder of coop.c on this PC and prints what it found */
#include <winsock2.h>
#include <ws2tcpip.h>
#include <windows.h>
#include <iphlpapi.h>
#include <ctype.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
static void net_address(char *out, int n) { snprintf(out, n, "%s", ""); }
static char addr_text[64];
static int addr_edited;

/* the host's addresses: the internet one (when the router opened the port),
 * VPNs (Radmin, ZeroTier, Tailscale, Hamachi) and the home network, best
 * first; "Another address" steps through them */
typedef struct { char ip[48], kind[32]; int rank; } host_addr_t;
static host_addr_t haddr[12];
static int nhaddr, haddr_pick;
static DWORD haddr_time;

static int private_ip(unsigned a, unsigned b) {
    return a == 10 || (a == 172 && b >= 16 && b < 32) || (a == 192 && b == 168);
}

static void add_haddr(const char *ip, const char *kind, int rank) {
    int i;
    for (i = 0; i < nhaddr; i++) if (!strcmp(haddr[i].ip, ip)) return;
    if (nhaddr == (int)(sizeof haddr / sizeof *haddr)) return;
    snprintf(haddr[nhaddr].ip, sizeof haddr[nhaddr].ip, "%s", ip);
    snprintf(haddr[nhaddr].kind, sizeof haddr[nhaddr].kind, "%s", kind);
    haddr[nhaddr].rank = rank;
    for (i = nhaddr++; i > 0 && haddr[i].rank < haddr[i - 1].rank; i--) {   /* keep best first */
        host_addr_t t = haddr[i]; haddr[i] = haddr[i - 1]; haddr[i - 1] = t;
    }
}

static int has_word(const WCHAR *w, const char *word) {
    char s[256], *p;
    if (!w) return 0;
    WideCharToMultiByte(CP_ACP, 0, w, -1, s, sizeof s, NULL, NULL);
    for (p = s; *p; p++) *p = (char)tolower((unsigned char)*p);
    return strstr(s, word) != NULL;
}

static void find_addresses(void) {
    ULONG len = 32768;
    IP_ADAPTER_ADDRESSES *list = (IP_ADAPTER_ADDRESSES *)malloc(len), *a;
    char ext[128], *colon;
    unsigned b[4];
    nhaddr = 0;
    /* what hosting found: the outside address, once the router opened the port */
    net_address(ext, sizeof ext);
    if ((colon = strrchr(ext, ':'))) *colon = 0;
    if (sscanf(ext, "%u.%u.%u.%u", &b[0], &b[1], &b[2], &b[3]) == 4 && !private_ip(b[0], b[1]) &&
        !(b[0] == 100 && b[1] >= 64 && b[1] < 128))
        add_haddr(ext, "Internet", 0);
    if (list && GetAdaptersAddresses(AF_INET, GAA_FLAG_SKIP_ANYCAST | GAA_FLAG_SKIP_MULTICAST | GAA_FLAG_SKIP_DNS_SERVER,
                                     NULL, list, &len) == NO_ERROR) {
        for (a = list; a; a = a->Next) {
            IP_ADAPTER_UNICAST_ADDRESS *u;
            if (a->OperStatus != IfOperStatusUp || a->IfType == IF_TYPE_SOFTWARE_LOOPBACK) continue;
            for (u = a->FirstUnicastAddress; u; u = u->Next) {
                struct sockaddr_in *sin = (struct sockaddr_in *)u->Address.lpSockaddr;
                unsigned char *q = (unsigned char *)&sin->sin_addr;
                char ip[48];
                if (sin->sin_family != AF_INET || q[0] == 127 || (q[0] == 169 && q[1] == 254)) continue;
                snprintf(ip, sizeof ip, "%u.%u.%u.%u", q[0], q[1], q[2], q[3]);
                if (has_word(a->FriendlyName, "radmin") || has_word(a->Description, "radmin") || q[0] == 26)
                    add_haddr(ip, "Radmin VPN", 1);
                else if (has_word(a->FriendlyName, "zerotier") || has_word(a->Description, "zerotier"))
                    add_haddr(ip, "ZeroTier", 1);
                else if (has_word(a->Description, "tailscale") || (q[0] == 100 && q[1] >= 64 && q[1] < 128))
                    add_haddr(ip, "Tailscale", 1);
                else if (has_word(a->Description, "hamachi") || q[0] == 25)
                    add_haddr(ip, "Hamachi", 1);
                else if (private_ip(q[0], q[1])) add_haddr(ip, "Home network", 2);
                else add_haddr(ip, "Internet", 0);
            }
        }
    }
    free(list);
    if (haddr_pick >= nhaddr) haddr_pick = 0;
}

/* the address box follows the list until the host types in it */
static void refresh_host_address(int force) {
    DWORD now = GetTickCount();
    if (addr_edited && !force) return;
    if (force || now - haddr_time > 2000) { find_addresses(); haddr_time = now; }
    if (nhaddr) snprintf(addr_text, sizeof addr_text, "%s", haddr[haddr_pick].ip);
}

int main(void) {
    int i;
    find_addresses();
    for (i = 0; i < nhaddr; i++) printf("%d. %-14s %s\n", i + 1, haddr[i].kind, haddr[i].ip);
    refresh_host_address(1);
    printf("the box starts with: %s\n", addr_text);
    return 0;
}
