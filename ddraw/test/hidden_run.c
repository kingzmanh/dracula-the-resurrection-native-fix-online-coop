/* Runs test programs on a hidden desktop (nothing shows on the user's screen):
 * starts each one (in its own folder, a second apart), waits for a test_done.txt
 * in any of those folders or the time limit, then ends every process running
 * from those folders (also ones they started, like a game restarting itself).
 *   hidden_run <seconds> <exe>[::args] [<exe>[::args] ...] */
#include <windows.h>
#include <tlhelp32.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define MAXP 8
static char dirs[MAXP][MAX_PATH], real_dirs[MAXP][MAX_PATH];   /* as given, and with junctions resolved */
static int ndirs;

/* Windows reports a process's program by its real path, not through a junction
 * (the tests run through a short junction to the project) */
static void real_path(const char *dir, char *out) {
    HANDLE h = CreateFileA(dir, 0, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, NULL, OPEN_EXISTING,
                           FILE_FLAG_BACKUP_SEMANTICS, NULL);
    char buf[MAX_PATH];
    snprintf(out, MAX_PATH, "%s", dir);
    if (h == INVALID_HANDLE_VALUE) return;
    if (GetFinalPathNameByHandleA(h, buf, sizeof buf, FILE_NAME_NORMALIZED) && !strncmp(buf, "\\\\?\\", 4))
        snprintf(out, MAX_PATH, "%s", buf + 4);
    CloseHandle(h);
}

static void start(const char *spec) {
    char exe[MAX_PATH], cmd[MAX_PATH * 2], *args, *p;
    STARTUPINFOA si;
    PROCESS_INFORMATION pi;
    snprintf(exe, sizeof exe, "%s", spec);
    args = strstr(exe, "::");
    if (args) { *args = 0; args += 2; }
    snprintf(dirs[ndirs], MAX_PATH, "%s", exe);
    if ((p = strrchr(dirs[ndirs], '\\'))) *p = 0;
    snprintf(cmd, sizeof cmd, "\"%s\"%s%s", exe, args ? " " : "", args ? args : "");
    memset(&si, 0, sizeof si);
    si.cb = sizeof si;
    si.lpDesktop = "DraculaCoopTest";
    if (!CreateProcessA(exe, cmd, NULL, NULL, FALSE, 0, NULL, dirs[ndirs], &si, &pi)) {
        printf("could not start %s (%lu)\n", exe, GetLastError());
        return;
    }
    CloseHandle(pi.hThread);
    CloseHandle(pi.hProcess);
    printf("started %s (pid %lu)\n", exe, pi.dwProcessId);
    real_path(dirs[ndirs], real_dirs[ndirs]);
    ndirs++;
}

static int done_file(void) {
    int i;
    for (i = 0; i < ndirs; i++) {
        char f[MAX_PATH];
        snprintf(f, sizeof f, "%s\\test_done.txt", dirs[i]);
        if (GetFileAttributesA(f) != INVALID_FILE_ATTRIBUTES) return 1;
    }
    return 0;
}

/* processes whose program is in one of our folders; kill: end them */
static int ours(int kill) {
    HANDLE snap = CreateToolhelp32Snapshot(TH32CS_SNAPPROCESS, 0);
    PROCESSENTRY32 pe;
    int n = 0;
    pe.dwSize = sizeof pe;
    if (snap == INVALID_HANDLE_VALUE) return 0;
    for (BOOL ok = Process32First(snap, &pe); ok; ok = Process32Next(snap, &pe)) {
        HANDLE h = OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION | PROCESS_TERMINATE, FALSE, pe.th32ProcessID);
        char path[MAX_PATH];
        DWORD len = MAX_PATH;
        int i;
        if (!h) continue;
        if (QueryFullProcessImageNameA(h, 0, path, &len))
            for (i = 0; i < ndirs; i++) {
                size_t dl = strlen(dirs[i]), rl = strlen(real_dirs[i]);
                if ((!_strnicmp(path, dirs[i], dl) && path[dl] == '\\') || (!_strnicmp(path, real_dirs[i], rl) && path[rl] == '\\')) {
                    n++;
                    if (kill) TerminateProcess(h, 0);
                    break;
                }
            }
        CloseHandle(h);
    }
    CloseHandle(snap);
    return n;
}

int main(int argc, char **argv) {
    HDESK desk;
    DWORD limit, t0;
    int i;
    if (argc < 3) { printf("hidden_run <seconds> <exe>[::args] ...\n"); return 2; }
    limit = (DWORD)atoi(argv[1]) * 1000;
    desk = CreateDesktopA("DraculaCoopTest", NULL, NULL, 0, GENERIC_ALL, NULL);
    if (!desk) { printf("CreateDesktop failed (%lu)\n", GetLastError()); return 1; }
    for (i = 2; i < argc && ndirs < MAXP; i++) {
        start(argv[i]);
        if (i + 1 < argc) Sleep(1500);
    }
    t0 = GetTickCount();
    while (ndirs) {
        if (done_file()) { printf("test finished\n"); Sleep(2000); break; }
        if (!ours(0)) { printf("all programs ended\n"); break; }
        if (GetTickCount() - t0 >= limit) { printf("time limit reached\n"); break; }
        Sleep(250);
    }
    ours(1);
    Sleep(500);
    CloseDesktop(desk);
    return 0;
}
