#include "internal.h"
#include <shellapi.h>
#include <stdio.h>
#include <string.h>

#define TRAY_MAX 32
#define STRIP_MAP_NAME L"Local\\BloodBar.Strip"

typedef struct {
    HWND w[TRAY_MAX];
    int n;
} tray_list;

static HANDLE g_strip_map = NULL;
static volatile int32_t* g_strip_view = NULL;
static RECT g_strip_cur;
static int g_strip_cur_ok = 0;

static BOOL CALLBACK enum_trays(HWND h, LPARAM lp) {
    WCHAR cls[64];
    if (GetClassNameW(h, cls, 64) <= 0) return TRUE;
    if (wcscmp(cls, L"Shell_TrayWnd") != 0 && wcscmp(cls, L"Shell_SecondaryTrayWnd") != 0) return TRUE;
    tray_list* t = (tray_list*)lp;
    if (t->n < TRAY_MAX) t->w[t->n++] = h;
    return TRUE;
}

static void find_trays(tray_list* t) {
    t->n = 0;
    EnumWindows(enum_trays, (LPARAM)t);
}

int bb_tray_hide(void) {
    tray_list t;
    find_trays(&t);
    if (t.n == 0) return BB_ERR_NO_TASKBAR;
    int hidden = 0;
    for (int i = 0; i < t.n; i++) {
        if (IsWindowVisible(t.w[i])) {
            ShowWindow(t.w[i], SW_HIDE);
            hidden++;
        }
    }
    if (hidden > 0) bb_log("INFO", "taskbar hidden (%d windows)", hidden);
    return BB_OK;
}

int bb_tray_show(void) {
    tray_list t;
    find_trays(&t);
    if (t.n == 0) return BB_ERR_NO_TASKBAR;
    int shown = 0;
    for (int i = 0; i < t.n; i++) {
        if (!IsWindowVisible(t.w[i])) ShowWindow(t.w[i], SW_SHOW);
        if (IsIconic(t.w[i])) ShowWindow(t.w[i], SW_RESTORE);
        if (IsWindowVisible(t.w[i])) shown++;
    }
    if (shown == 0) return BB_ERR_NO_TASKBAR;
    bb_log("INFO", "taskbar shown (%d windows)", shown);
    return BB_OK;
}

int bb_tray_any_visible(void) {
    tray_list t;
    find_trays(&t);
    for (int i = 0; i < t.n; i++) {
        if (IsWindowVisible(t.w[i])) return 1;
    }
    return 0;
}

int bb_tray_capture_rect(RECT* out) {
    if (out == NULL) return 0;
    HWND h = FindWindowW(L"Shell_TrayWnd", NULL);
    if (h == NULL) return 0;
    return GetWindowRect(h, out) ? 1 : 0;
}

/* The strip band the old taskbar occupied. No AppBar of our own: the hidden
   tray keeps its own appbar reservation, and ABM_SETPOS clamps a second
   appbar on the same edge to zero height. */
int bb_strip_from_tray(const RECT* tray, RECT* strip) {
    if (tray == NULL || strip == NULL) return 0;
    HWND th = FindWindowW(L"Shell_TrayWnd", NULL);
    if (th == NULL) return 0;
    HMONITOR mon = MonitorFromWindow(th, MONITOR_DEFAULTTOPRIMARY);
    MONITORINFO mi;
    mi.cbSize = sizeof mi;
    if (!GetMonitorInfoW(mon, &mi)) return 0;
    int height = (int)(tray->bottom - tray->top);
    int width = (int)(tray->right - tray->left);
    if (height <= 0 || height > 400) return 0;
    if (width < (mi.rcMonitor.right - mi.rcMonitor.left) / 2) return 0; /* horizontal taskbar only */
    if (tray->top <= mi.rcMonitor.top + 4) {
        strip->left = mi.rcMonitor.left;
        strip->right = mi.rcMonitor.right;
        strip->top = mi.rcMonitor.top;
        strip->bottom = mi.rcMonitor.top + height;
        return 1;
    }
    if (tray->bottom >= mi.rcMonitor.bottom - 4) {
        strip->left = mi.rcMonitor.left;
        strip->right = mi.rcMonitor.right;
        strip->bottom = mi.rcMonitor.bottom;
        strip->top = mi.rcMonitor.bottom - height;
        return 1;
    }
    return 0;
}

int bb_taskbar_state_exists(void) {
    return GetFileAttributesW(g_paths.taskbar_file) != INVALID_FILE_ATTRIBUTES;
}

int bb_taskbar_state_write(void) {
    WCHAR tmp[BB_MAX_PATH];
    wcscpy(tmp, g_paths.taskbar_file);
    bb_wappend(tmp, BB_MAX_PATH, L".tmp");
    SYSTEMTIME st;
    GetLocalTime(&st);
    FILE* f = NULL;
    if (_wfopen_s(&f, tmp, L"wb") != 0 || f == NULL) return BB_ERR_IO;
    fprintf(f, "version=1\nstate=hidden\npid=%lu\nhidden_at=%04d-%02d-%02dT%02d:%02d:%02d\n",
            (unsigned long)GetCurrentProcessId(), st.wYear, st.wMonth, st.wDay, st.wHour, st.wMinute, st.wSecond);
    fflush(f);
    int werr = ferror(f);
    fclose(f);
    if (werr) {
        DeleteFileW(tmp);
        return BB_ERR_IO;
    }
    if (!MoveFileExW(tmp, g_paths.taskbar_file, MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH)) {
        DeleteFileW(tmp);
        return BB_ERR_IO;
    }
    bb_log("INFO", "taskbar state written");
    return BB_OK;
}

int bb_taskbar_state_remove(void) {
    if (!DeleteFileW(g_paths.taskbar_file)) {
        if (GetLastError() == ERROR_FILE_NOT_FOUND) return BB_OK;
        return BB_ERR_IO;
    }
    return BB_OK;
}

int bb_taskbar_restore_once(void) {
    if (!bb_taskbar_state_exists()) return BB_NOTHING;
    int rc = bb_tray_show();
    if (rc != BB_OK) return rc;
    int drc = bb_taskbar_state_remove();
    if (drc != BB_OK) bb_log("WARN", "could not delete taskbar.txt");
    return BB_OK;
}

static void strip_map_open(void) {
    if (g_strip_map != NULL) return;
    HANDLE h = CreateFileMappingW(INVALID_HANDLE_VALUE, NULL, PAGE_READWRITE, 0, 16, STRIP_MAP_NAME);
    if (h == NULL) return;
    void* v = MapViewOfFile(h, FILE_MAP_ALL_ACCESS, 0, 0, 16);
    if (v == NULL) {
        CloseHandle(h);
        return;
    }
    g_strip_map = h;
    g_strip_view = (volatile int32_t*)v;
    g_strip_view[0] = 0;
    g_strip_view[1] = 0;
    g_strip_view[2] = 0;
    g_strip_view[3] = 0;
}

static void strip_map_write(const RECT* r) {
    if (g_strip_view == NULL) return;
    if (r != NULL) {
        g_strip_view[0] = r->left;
        g_strip_view[1] = r->top;
        g_strip_view[2] = r->right;
        g_strip_view[3] = r->bottom;
    } else {
        g_strip_view[0] = 0;
        g_strip_view[1] = 0;
        g_strip_view[2] = 0;
        g_strip_view[3] = 0;
    }
}

void bb_strip_record(const RECT* strip) {
    strip_map_open();
    strip_map_write(strip);
    if (strip != NULL) {
        g_strip_cur = *strip;
        g_strip_cur_ok = 1;
        bb_log("INFO", "strip band=%ld,%ld,%ld,%ld", strip->left, strip->top, strip->right, strip->bottom);
    } else {
        g_strip_cur_ok = 0;
    }
}

int bb_strip_current(RECT* out) {
    if (!g_strip_cur_ok) return 0;
    if (out != NULL) *out = g_strip_cur;
    return 1;
}

int bb_strip_probe(int* found, int32_t out[4]) {
    if (found != NULL) *found = 0;
    HANDLE m = OpenFileMappingW(FILE_MAP_READ, FALSE, STRIP_MAP_NAME);
    if (m == NULL) return 0;
    void* v = MapViewOfFile(m, FILE_MAP_READ, 0, 0, 16);
    if (v == NULL) {
        CloseHandle(m);
        return 0;
    }
    const int32_t* r = (const int32_t*)v;
    int ok = !(r[0] == 0 && r[1] == 0 && r[2] == 0 && r[3] == 0);
    if (ok) {
        if (out != NULL) {
            out[0] = r[0];
            out[1] = r[1];
            out[2] = r[2];
            out[3] = r[3];
        }
        if (found != NULL) *found = 1;
    }
    UnmapViewOfFile(v);
    CloseHandle(m);
    return ok;
}

int bb_strip_read_print(void) {
    int32_t r[4] = {0, 0, 0, 0};
    if (bb_strip_probe(NULL, r)) {
        printf("%d %d %d %d\n", (int)r[0], (int)r[1], (int)r[2], (int)r[3]);
        return BB_OK;
    }
    printf("none\n");
    return BB_NOTHING;
}
