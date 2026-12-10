/* The co-op connection: one TCP connection between the host (player 1) and
 * the player who joins (player 2). A background thread accepts / connects and
 * reads; the game thread sends and takes the received messages from a queue.
 *
 * A message is: u32 length of what follows, u8 type, then the payload.
 *
 * Hosting can ask the router to forward the port (UPnP, Windows' own
 * HNetCfg.NATUPnP object); the mapping is removed again when hosting stops.
 */
#define WIN32_LEAN_AND_MEAN
#include <winsock2.h>
#include <ws2tcpip.h>
#include <windows.h>
#include <ole2.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "net.h"

#define MAX_MSG (8 << 20)

typedef struct msg { struct msg *next; int type, len; unsigned char data[1]; } msg_t;

static CRITICAL_SECTION cs;
static int cs_ready;
static volatile int state = NET_OFF;
static SOCKET listen_sock = INVALID_SOCKET, conn = INVALID_SOCKET;
static HANDLE thread;
static msg_t *q_head, *q_tail;
static char status[256], address[128];
static int host_port, use_upnp, upnp_mapped;
static char join_addr[128];
static void (*log_fn)(const char *, ...);

static void set_status(int st, const char *fmt, ...) {
    va_list ap;
    EnterCriticalSection(&cs);
    va_start(ap, fmt);
    vsnprintf(status, sizeof status, fmt, ap);
    va_end(ap);
    state = st;
    LeaveCriticalSection(&cs);
    if (log_fn) log_fn("net: %s\n", status);
}

static void init(void) {
    static int wsa;
    if (!cs_ready) { InitializeCriticalSection(&cs); cs_ready = 1; }
    if (!wsa) { WSADATA w; WSAStartup(MAKEWORD(2, 2), &w); wsa = 1; }
}

void net_set_logger(void (*logger)(const char *, ...)) { log_fn = logger; }
int net_state(void) { return state; }

void net_status(char *out, int n) {
    if (!cs_ready) { snprintf(out, n, "-"); return; }
    EnterCriticalSection(&cs);
    snprintf(out, n, "%s", status);
    LeaveCriticalSection(&cs);
}

void net_address(char *out, int n) {
    if (!cs_ready) { out[0] = 0; return; }
    EnterCriticalSection(&cs);
    snprintf(out, n, "%s", address);
    LeaveCriticalSection(&cs);
}

/* ------------------------------------------------------------- UPnP (router port) */
/* The interfaces of natupnp.h (not in this compiler's headers): only what is used. */
static const GUID CLSID_UPnPNAT_ = { 0xAE1E00AA, 0x3FD5, 0x403C, { 0x8A, 0x27, 0x2B, 0xBD, 0xC3, 0x0C, 0xD0, 0xE1 } };
static const GUID IID_IUPnPNAT_ = { 0xB171C812, 0xCC76, 0x485A, { 0x94, 0xD8, 0xB6, 0xB3, 0xA2, 0x79, 0x4E, 0x99 } };
typedef struct com { void **vt; } com_t;   /* any COM object: its vtable */
#define CALL(obj, idx, type) ((type)((obj)->vt[idx]))
typedef HRESULT (STDMETHODCALLTYPE *get_coll_fn)(com_t *, com_t **);
typedef HRESULT (STDMETHODCALLTYPE *add_fn)(com_t *, long, BSTR, long, BSTR, VARIANT_BOOL, BSTR, com_t **);
typedef HRESULT (STDMETHODCALLTYPE *remove_fn)(com_t *, long, BSTR);
typedef HRESULT (STDMETHODCALLTYPE *ext_ip_fn)(com_t *, BSTR *);
typedef ULONG (STDMETHODCALLTYPE *release_fn)(com_t *);
/* vtable slots after IDispatch's 7: IUPnPNAT 7 = get_StaticPortMappingCollection;
 * collection 8 = get_Item, 10 = Remove, 11 = Add; mapping 7 = get_ExternalIPAddress */

static void local_ip(char *out, int n) {
    /* the address the default route uses: a UDP "connect" sends nothing */
    SOCKET s = socket(AF_INET, SOCK_DGRAM, 0);
    struct sockaddr_in a, me;
    int len = sizeof me;
    out[0] = 0;
    if (s == INVALID_SOCKET) return;
    memset(&a, 0, sizeof a);
    a.sin_family = AF_INET; a.sin_port = htons(53); a.sin_addr.s_addr = inet_addr("8.8.8.8");
    if (connect(s, (struct sockaddr *)&a, sizeof a) == 0 && getsockname(s, (struct sockaddr *)&me, &len) == 0)
        snprintf(out, n, "%s", inet_ntoa(me.sin_addr));
    closesocket(s);
}

static com_t *upnp_collection(void) {
    com_t *nat = NULL, *coll = NULL;
    if (FAILED(CoCreateInstance(&CLSID_UPnPNAT_, NULL, CLSCTX_ALL, &IID_IUPnPNAT_, (void **)&nat)) || !nat) return NULL;
    CALL(nat, 7, get_coll_fn)(nat, &coll);
    CALL(nat, 2, release_fn)(nat);
    return coll;
}

/* returns 1 with the public address when the router accepted the forward */
static int upnp_map(int port, char *ext, int n) {
    com_t *coll, *map = NULL;
    char lip[64];
    BSTR proto, client, desc, ip = NULL;
    WCHAR wl[64];
    int ok = 0;
    ext[0] = 0;
    local_ip(lip, sizeof lip);
    if (!lip[0] || !(coll = upnp_collection())) return 0;
    MultiByteToWideChar(CP_ACP, 0, lip, -1, wl, 64);
    proto = SysAllocString(L"TCP"); client = SysAllocString(wl); desc = SysAllocString(L"Dracula co-op");
    CALL(coll, 10, remove_fn)(coll, port, proto);   /* an old mapping of ours, if any */
    if (SUCCEEDED(CALL(coll, 11, add_fn)(coll, port, proto, port, client, VARIANT_TRUE, desc, &map)) && map) {
        ok = 1;
        if (SUCCEEDED(CALL(map, 7, ext_ip_fn)(map, &ip)) && ip) {
            WideCharToMultiByte(CP_ACP, 0, ip, -1, ext, n, NULL, NULL);
            SysFreeString(ip);
        }
        CALL(map, 2, release_fn)(map);
    }
    SysFreeString(proto); SysFreeString(client); SysFreeString(desc);
    CALL(coll, 2, release_fn)(coll);
    return ok;
}

static void upnp_unmap(int port) {
    com_t *coll;
    BSTR proto;
    HRESULT com = CoInitializeEx(NULL, COINIT_MULTITHREADED);   /* the game's thread may already have COM set up */
    if ((coll = upnp_collection())) {
        proto = SysAllocString(L"TCP");
        CALL(coll, 10, remove_fn)(coll, port, proto);
        SysFreeString(proto);
        CALL(coll, 2, release_fn)(coll);
    }
    if (SUCCEEDED(com)) CoUninitialize();
}

/* ------------------------------------------------------------- the connection */
static int recv_all(SOCKET s, void *buf, int n) {
    char *p = (char *)buf;
    while (n > 0) {
        int r = recv(s, p, n, 0);
        if (r <= 0) return 0;
        p += r; n -= r;
    }
    return 1;
}

static void read_loop(void) {
    for (;;) {
        unsigned int len;
        unsigned char type;
        msg_t *m;
        if (!recv_all(conn, &len, 4) || len < 1 || len > MAX_MSG || !recv_all(conn, &type, 1)) break;
        m = (msg_t *)malloc(sizeof(msg_t) + len);
        if (!m) break;
        m->next = NULL; m->type = type; m->len = (int)len - 1;
        if (m->len && !recv_all(conn, m->data, m->len)) { free(m); break; }
        EnterCriticalSection(&cs);
        if (q_tail) q_tail->next = m; else q_head = m;
        q_tail = m;
        LeaveCriticalSection(&cs);
    }
    if (state == NET_CONNECTED) set_status(NET_LOST, "The other player left");
}

static void tune(SOCKET s) {
    BOOL on = TRUE;
    setsockopt(s, IPPROTO_TCP, TCP_NODELAY, (const char *)&on, sizeof on);
}

static DWORD WINAPI host_thread(LPVOID arg) {
    struct sockaddr_in a;
    char ext[64], lip[64];
    SOCKET s;
    (void)arg;
    listen_sock = socket(AF_INET, SOCK_STREAM, IPPROTO_TCP);
    memset(&a, 0, sizeof a);
    a.sin_family = AF_INET; a.sin_port = htons((u_short)host_port); a.sin_addr.s_addr = INADDR_ANY;
    if (listen_sock == INVALID_SOCKET || bind(listen_sock, (struct sockaddr *)&a, sizeof a) || listen(listen_sock, 1)) {
        set_status(NET_FAILED, "Port %d is busy or blocked", host_port);
        return 0;
    }
    local_ip(lip, sizeof lip);
    EnterCriticalSection(&cs);
    snprintf(address, sizeof address, "%s:%d", lip[0] ? lip : "?", host_port);
    LeaveCriticalSection(&cs);
    if (use_upnp) {
        set_status(NET_HOSTING, "Asking your router to open port %d...", host_port);
        CoInitializeEx(NULL, COINIT_MULTITHREADED);
        upnp_mapped = upnp_map(host_port, ext, sizeof ext);
        CoUninitialize();
        if (upnp_mapped && ext[0]) {
            EnterCriticalSection(&cs);
            snprintf(address, sizeof address, "%s:%d", ext, host_port);
            LeaveCriticalSection(&cs);
            set_status(NET_HOSTING, "Port %d opened. Waiting for player 2...", host_port);
        } else
            set_status(NET_HOSTING, "The router did not open port %d by itself (UPnP). Waiting for player 2...", host_port);
    } else set_status(NET_HOSTING, "Waiting for player 2...");
    s = accept(listen_sock, NULL, NULL);
    closesocket(listen_sock);
    listen_sock = INVALID_SOCKET;
    if (s == INVALID_SOCKET) { if (state == NET_HOSTING) set_status(NET_FAILED, "Stopped"); return 0; }
    tune(s);
    conn = s;
    set_status(NET_CONNECTED, "Player 2 joined");
    read_loop();
    return 0;
}

static DWORD WINAPI join_thread(LPVOID arg) {
    struct addrinfo hints, *res = NULL, *ai;
    char host[128], port[16], *colon;
    SOCKET s = INVALID_SOCKET;
    (void)arg;
    snprintf(host, sizeof host, "%s", join_addr);
    snprintf(port, sizeof port, "%d", host_port);
    if ((colon = strrchr(host, ':')) && strchr(host, ':') == colon) {   /* "address:port" */
        *colon = 0;
        snprintf(port, sizeof port, "%s", colon + 1);
    }
    memset(&hints, 0, sizeof hints);
    hints.ai_family = AF_UNSPEC; hints.ai_socktype = SOCK_STREAM; hints.ai_protocol = IPPROTO_TCP;
    set_status(NET_JOINING, "Connecting to %s:%s...", host, port);
    if (getaddrinfo(host, port, &hints, &res) != 0) { set_status(NET_FAILED, "Unknown address %s", host); return 0; }
    for (ai = res; ai; ai = ai->ai_next) {
        u_long nb = 1;
        fd_set w;
        struct timeval tv = { 8, 0 };
        s = socket(ai->ai_family, ai->ai_socktype, ai->ai_protocol);
        if (s == INVALID_SOCKET) continue;
        ioctlsocket(s, FIONBIO, &nb);
        connect(s, ai->ai_addr, (int)ai->ai_addrlen);
        FD_ZERO(&w); FD_SET(s, &w);
        if (select(0, NULL, &w, NULL, &tv) == 1) {
            int err = 0, len = sizeof err;
            getsockopt(s, SOL_SOCKET, SO_ERROR, (char *)&err, &len);
            if (!err) { nb = 0; ioctlsocket(s, FIONBIO, &nb); break; }
        }
        closesocket(s);
        s = INVALID_SOCKET;
    }
    freeaddrinfo(res);
    if (s == INVALID_SOCKET) {
        if (state == NET_JOINING) set_status(NET_FAILED, "No answer from %s:%s", host, port);
        return 0;
    }
    tune(s);
    conn = s;
    set_status(NET_CONNECTED, "Connected to player 1");
    read_loop();
    return 0;
}

int net_host(int port, int upnp) {
    init();
    net_stop();
    host_port = port; use_upnp = upnp;
    address[0] = 0;
    set_status(NET_HOSTING, "Starting...");
    thread = CreateThread(NULL, 0, host_thread, NULL, 0, NULL);
    return thread != NULL;
}

int net_join(const char *addr, int port) {
    init();
    net_stop();
    host_port = port;
    snprintf(join_addr, sizeof join_addr, "%s", addr);
    set_status(NET_JOINING, "Connecting...");
    thread = CreateThread(NULL, 0, join_thread, NULL, 0, NULL);
    return thread != NULL;
}

void net_stop(void) {
    msg_t *m;
    if (!cs_ready) return;
    state = NET_OFF;
    if (listen_sock != INVALID_SOCKET) { closesocket(listen_sock); listen_sock = INVALID_SOCKET; }
    if (conn != INVALID_SOCKET) { shutdown(conn, SD_BOTH); closesocket(conn); conn = INVALID_SOCKET; }
    if (thread) { WaitForSingleObject(thread, 3000); CloseHandle(thread); thread = NULL; }
    if (upnp_mapped) { upnp_unmap(host_port); upnp_mapped = 0; }
    EnterCriticalSection(&cs);
    while ((m = q_head)) { q_head = m->next; free(m); }
    q_tail = NULL;
    status[0] = 0;
    LeaveCriticalSection(&cs);
}

int net_send(int type, const void *data, int len) {
    unsigned char head[5];
    unsigned int n = (unsigned)len + 1;
    const char *p = (const char *)data;
    if (state != NET_CONNECTED || conn == INVALID_SOCKET) return 0;
    memcpy(head, &n, 4); head[4] = (unsigned char)type;
    EnterCriticalSection(&cs);
    if (send(conn, (const char *)head, 5, 0) != 5) { LeaveCriticalSection(&cs); return 0; }
    while (len > 0) {
        int r = send(conn, p, len, 0);
        if (r <= 0) { LeaveCriticalSection(&cs); return 0; }
        p += r; len -= r;
    }
    LeaveCriticalSection(&cs);
    return 1;
}

int net_recv(int *type, void *buf, int cap) {
    msg_t *m;
    int n;
    if (!cs_ready) return -1;
    EnterCriticalSection(&cs);
    m = q_head;
    if (m) { q_head = m->next; if (!q_head) q_tail = NULL; }
    LeaveCriticalSection(&cs);
    if (!m) return -1;
    *type = m->type;
    n = m->len < cap ? m->len : cap;
    memcpy(buf, m->data, n);
    free(m);
    return n;
}
