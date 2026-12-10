/* Dracula Update Server: shares this PC's newest Dracula Fix with friends.
 *
 * While this window is open, a friend's game that starts (and asks this PC:
 * ddraw.ini [update] server=, or the address they last joined for co-op) sees
 * "A new Dracula Fix is ready" on its menu when its ddraw.dll differs from the
 * one here, and one click downloads it (ddraw/update.c has the other side).
 *
 * It shares files\ddraw.dll (co-op build) and files\ddraw_nocoop.dll, next to
 * this program, read again for every request, so rebuilding them while it runs
 * is fine. TCP port 27501 (or the number given: "Dracula Update Server.exe 27600").
 *   server.c  - this program;  protocol: see update.c */
#define WIN32_LEAN_AND_MEAN
#include <winsock2.h>
#include <ws2tcpip.h>
#include <windows.h>
#include <iphlpapi.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define TITLE "Dracula Update Server"
#define WM_LOG (WM_APP + 1)
enum { UPD_SAME = 0, UPD_NEW = 1, UPD_NOFILE = 2 };
#pragma pack(push, 1)
typedef struct { char magic[4]; DWORD variant, size, crc, want; } upd_req_t;
typedef struct { char magic[4]; DWORD status, size, crc; char date[24]; } upd_ans_t;
#pragma pack(pop)

static HWND win, log_box;
static char files_dir[MAX_PATH];
static int port = 27501;

/* a line for the log (from any thread) */
static void say(const char *fmt, ...) {
    char *line = (char *)malloc(400), *p;
    SYSTEMTIME t;
    va_list ap;
    if (!line) return;
    GetLocalTime(&t);
    p = line + snprintf(line, 400, "%02d:%02d  ", t.wHour, t.wMinute);
    va_start(ap, fmt);
    vsnprintf(p, 400 - (p - line), fmt, ap);
    va_end(ap);
    PostMessageA(win, WM_LOG, 0, (LPARAM)line);
}

static DWORD crc32_of(const BYTE *p, DWORD n) {
    static DWORD table[256];
    DWORD c = 0xFFFFFFFF, i;
    if (!table[1])
        for (i = 0; i < 256; i++) {
            DWORD k = i;
            int j;
            for (j = 0; j < 8; j++) k = k & 1 ? 0xEDB88320 ^ (k >> 1) : k >> 1;
            table[i] = k;
        }
    while (n--) c = table[(c ^ *p++) & 0xFF] ^ (c >> 8);
    return ~c;
}

/* the file for a build (0 co-op, 1 no co-op): bytes, crc, date */
typedef struct { BYTE *data; DWORD size, crc; char date[24]; } shared_t;
static int load_shared(DWORD variant, shared_t *f) {
    char path[MAX_PATH];
    HANDLE h;
    FILETIME ft, lt;
    SYSTEMTIME st;
    DWORD got = 0;
    static const char *months[] = { "Jan", "Feb", "Mar", "Apr", "May", "Jun", "Jul", "Aug", "Sep", "Oct", "Nov", "Dec" };
    memset(f, 0, sizeof *f);
    snprintf(path, sizeof path, "%s\\%s", files_dir, variant ? "ddraw_nocoop.dll" : "ddraw.dll");
    h = CreateFileA(path, GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE, NULL, OPEN_EXISTING, 0, NULL);
    if (h == INVALID_HANDLE_VALUE) return 0;
    f->size = GetFileSize(h, NULL);
    GetFileTime(h, NULL, NULL, &ft);
    f->data = (BYTE *)malloc(f->size ? f->size : 1);
    if (f->data) ReadFile(h, f->data, f->size, &got, NULL);
    CloseHandle(h);
    if (!f->data || got != f->size) { free(f->data); f->data = NULL; return 0; }
    f->crc = crc32_of(f->data, f->size);
    FileTimeToLocalFileTime(&ft, &lt);
    FileTimeToSystemTime(&lt, &st);
    snprintf(f->date, sizeof f->date, "%d %s %02d:%02d", st.wDay, months[(st.wMonth + 11) % 12], st.wHour, st.wMinute);
    return 1;
}

static int recv_all(SOCKET s, void *buf, int n) {
    char *p = (char *)buf;
    while (n > 0) {
        int r = recv(s, p, n, 0);
        if (r <= 0) return 0;
        p += r; n -= r;
    }
    return 1;
}

static int send_all(SOCKET s, const void *buf, int n) {
    const char *p = (const char *)buf;
    while (n > 0) {
        int r = send(s, p, n > 65536 ? 65536 : n, 0);
        if (r <= 0) return 0;
        p += r; n -= r;
    }
    return 1;
}

typedef struct { SOCKET s; char who[64]; } client_t;

static DWORD WINAPI client_thread(void *arg) {
    client_t *c = (client_t *)arg;
    upd_req_t q;
    upd_ans_t a;
    shared_t f;
    DWORD ms = 15000;
    setsockopt(c->s, SOL_SOCKET, SO_RCVTIMEO, (const char *)&ms, sizeof ms);
    setsockopt(c->s, SOL_SOCKET, SO_SNDTIMEO, (const char *)&ms, sizeof ms);
    if (recv_all(c->s, &q, sizeof q) && !memcmp(q.magic, "DFU1", 4) && q.variant <= 1) {
        const char *build = q.variant ? "no co-op" : "co-op";
        memset(&a, 0, sizeof a);
        memcpy(a.magic, "DFU1", 4);
        if (!load_shared(q.variant, &f)) a.status = UPD_NOFILE;
        else {
            a.status = f.size == q.size && f.crc == q.crc ? UPD_SAME : UPD_NEW;
            a.size = f.size; a.crc = f.crc;
            memcpy(a.date, f.date, sizeof a.date);
        }
        if (send_all(c->s, &a, sizeof a)) {
            if (q.want == 0)
                say("%s: game started (%s build), %s\r\n", c->who, build,
                    a.status == UPD_SAME ? "already up to date" : a.status == UPD_NEW ? "an update is offered" :
                    "nothing to share for that build (file missing)");
            else if (a.status == UPD_NEW) {
                say("%s: downloading the update (%s build, %lu KB)...\r\n", c->who, build, f.size / 1024);
                say(send_all(c->s, f.data, (int)f.size) ? "%s: download finished\r\n" : "%s: download broke off\r\n", c->who);
            }
        }
        free(f.data);
    }
    shutdown(c->s, SD_SEND);
    Sleep(200);
    closesocket(c->s);
    free(c);
    return 0;
}

static DWORD WINAPI listen_thread(void *unused) {
    struct sockaddr_in6 sa;
    SOCKET ls = socket(AF_INET6, SOCK_STREAM, IPPROTO_TCP);
    DWORD off = 0;
    memset(&sa, 0, sizeof sa);
    sa.sin6_family = AF_INET6;
    sa.sin6_port = htons((u_short)port);
    setsockopt(ls, IPPROTO_IPV6, IPV6_V6ONLY, (const char *)&off, sizeof off);   /* IPv4 too */
    if (ls == INVALID_SOCKET || bind(ls, (struct sockaddr *)&sa, sizeof sa) || listen(ls, 16)) {
        say("Could not open port %d (is the server already running?)\r\n", port);
        return 0;
    }
    for (;;) {
        struct sockaddr_storage from;
        int fl = sizeof from;
        SOCKET s = accept(ls, (struct sockaddr *)&from, &fl);
        client_t *c;
        if (s == INVALID_SOCKET) continue;
        c = (client_t *)calloc(1, sizeof *c);
        if (!c) { closesocket(s); continue; }
        c->s = s;
        getnameinfo((struct sockaddr *)&from, fl, c->who, sizeof c->who, NULL, 0, NI_NUMERICHOST);
        if (!strncmp(c->who, "::ffff:", 7)) memmove(c->who, c->who + 7, strlen(c->who + 7) + 1);
        CloseHandle(CreateThread(NULL, 0, client_thread, c, 0, NULL));
    }
}

/* this PC's addresses, to tell friends (Radmin VPN and the like first) */
static void list_addresses(char *out, int n) {
    ULONG len = 32768;
    IP_ADAPTER_ADDRESSES *aa = (IP_ADAPTER_ADDRESSES *)malloc(len), *a;
    int pass, used = 0;
    out[0] = 0;
    if (!aa || GetAdaptersAddresses(AF_INET, GAA_FLAG_SKIP_ANYCAST | GAA_FLAG_SKIP_MULTICAST | GAA_FLAG_SKIP_DNS_SERVER,
                                    NULL, aa, &len) != NO_ERROR) { free(aa); return; }
    for (pass = 0; pass < 2; pass++)
        for (a = aa; a; a = a->Next) {
            IP_ADAPTER_UNICAST_ADDRESS *u;
            char name[64];
            int vpn;
            if (a->OperStatus != IfOperStatusUp || a->IfType == IF_TYPE_SOFTWARE_LOOPBACK) continue;
            WideCharToMultiByte(CP_ACP, 0, a->FriendlyName, -1, name, sizeof name, NULL, NULL);
            {
                char d[128];
                WideCharToMultiByte(CP_ACP, 0, a->Description, -1, d, sizeof d, NULL, NULL);
                vpn = strstr(d, "Radmin") || strstr(name, "Radmin") || strstr(d, "ZeroTier") || strstr(d, "Tailscale") ||
                      strstr(name, "Tailscale") || strstr(d, "Hamachi");
            }
            if (vpn != (pass == 0)) continue;
            for (u = a->FirstUnicastAddress; u; u = u->Next) {
                char ip[48];
                getnameinfo(u->Address.lpSockaddr, u->Address.iSockaddrLength, ip, sizeof ip, NULL, 0, NI_NUMERICHOST);
                if (!strncmp(ip, "169.254.", 8)) continue;
                used += snprintf(out + used, n - used, "    %s   (%s)\r\n", ip, name);
                if (used >= n - 1) { free(aa); return; }
            }
        }
    free(aa);
}

static LRESULT CALLBACK wnd_proc(HWND h, UINT m, WPARAM wp, LPARAM lp) {
    switch (m) {
    case WM_LOG: {
        char *line = (char *)lp;
        int len = GetWindowTextLengthA(log_box);
        SendMessageA(log_box, EM_SETSEL, len, len);
        SendMessageA(log_box, EM_REPLACESEL, FALSE, (LPARAM)line);
        free(line);
        return 0;
    }
    case WM_CTLCOLORSTATIC:
        if ((HWND)lp == log_box) { SetBkColor((HDC)wp, GetSysColor(COLOR_WINDOW)); return (LRESULT)GetSysColorBrush(COLOR_WINDOW); }
        break;
    case WM_DESTROY:
        PostQuitMessage(0);
        return 0;
    }
    return DefWindowProcA(h, m, wp, lp);
}

int WINAPI WinMain(HINSTANCE inst, HINSTANCE prev, LPSTR cmd, int show) {
    WNDCLASSA wc;
    WSADATA wd;
    MSG msg;
    HFONT font, big;
    HWND t;
    char *p, info[1024], addrs[700];
    shared_t f0, f1;
    if (cmd && atoi(cmd) > 0 && atoi(cmd) < 65536) port = atoi(cmd);
    GetModuleFileNameA(NULL, files_dir, MAX_PATH);
    if ((p = strrchr(files_dir, '\\'))) strcpy(p, "\\files");
    WSAStartup(MAKEWORD(2, 2), &wd);

    memset(&wc, 0, sizeof wc);
    wc.lpfnWndProc = wnd_proc;
    wc.hInstance = inst;
    wc.hIcon = LoadIconA(inst, MAKEINTRESOURCEA(1));
    wc.hCursor = LoadCursorA(NULL, IDC_ARROW);
    wc.hbrBackground = (HBRUSH)(COLOR_BTNFACE + 1);
    wc.lpszClassName = "DraculaUpdateServer";
    RegisterClassA(&wc);
    win = CreateWindowA(wc.lpszClassName, TITLE, WS_OVERLAPPEDWINDOW & ~(WS_MAXIMIZEBOX | WS_THICKFRAME),
                        CW_USEDEFAULT, CW_USEDEFAULT, 600, 520, NULL, NULL, inst, NULL);
    font = CreateFontA(-15, 0, 0, 0, FW_NORMAL, 0, 0, 0, DEFAULT_CHARSET, 0, 0, CLEARTYPE_QUALITY, 0, "Segoe UI");
    big = CreateFontA(-22, 0, 0, 0, FW_SEMIBOLD, 0, 0, 0, DEFAULT_CHARSET, 0, 0, CLEARTYPE_QUALITY, 0, "Segoe UI");

    {
        int have0 = load_shared(0, &f0), have1 = load_shared(1, &f1);
        list_addresses(addrs, sizeof addrs);
        snprintf(info, sizeof info,
                 "While this window is open, friends who start the game get the update offered on its menu.\r\n\r\n"
                 "Sharing:  co-op build %s,  no co-op build %s\r\n"
                 "Port:  %d (TCP)\r\n\r\n"
                 "Your addresses (a friend's game asks the address they last joined for co-op,\r\n"
                 "or [update] server= in their ddraw.ini):\r\n%s",
                 have0 ? f0.date : "(missing)", have1 ? f1.date : "(missing)", port,
                 addrs[0] ? addrs : "    (none found)\r\n");
        free(f0.data); free(f1.data);
    }
    t = CreateWindowA("STATIC", "Sharing the Dracula Fix update", WS_CHILD | WS_VISIBLE, 20, 14, 560, 30, win, NULL, inst, NULL);
    SendMessageA(t, WM_SETFONT, (WPARAM)big, TRUE);
    t = CreateWindowA("STATIC", info, WS_CHILD | WS_VISIBLE, 20, 50, 560, 200, win, NULL, inst, NULL);
    SendMessageA(t, WM_SETFONT, (WPARAM)font, TRUE);
    log_box = CreateWindowExA(WS_EX_CLIENTEDGE, "EDIT", "", WS_CHILD | WS_VISIBLE | WS_VSCROLL | ES_MULTILINE | ES_READONLY | ES_AUTOVSCROLL,
                              20, 256, 548, 210, win, NULL, inst, NULL);
    SendMessageA(log_box, WM_SETFONT, (WPARAM)font, TRUE);
    ShowWindow(win, show);
    say("Waiting for friends' games... (close this window to stop sharing)\r\n");
    CloseHandle(CreateThread(NULL, 0, listen_thread, NULL, 0, NULL));
    while (GetMessageA(&msg, NULL, 0, 0) > 0) { TranslateMessage(&msg); DispatchMessageA(&msg); }
    return 0;
}
