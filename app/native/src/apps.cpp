/*
 * apps.cpp — platform queries for the shell: monitors, local time, pointer
 * event queue, running app windows with icons, foreground tracking.
 */

#include <initguid.h>
extern "C" {
#include "internal.h"
}
#include <dwmapi.h>
#include <shellapi.h>
#include <wincodec.h>
#include <stdio.h>
#include <string.h>

/* ------------------------------------------------------------------------ */
/* Pointer event queue                                                       */

#define Q_MAX 64
static bb_input_event g_q[Q_MAX];
static int g_qh = 0;
static int g_qt = 0;
static int g_qn = 0;

void bb_input_push(int32_t kind, int32_t x, int32_t y, int32_t mon, int32_t extra) {
    if (g_qn >= Q_MAX) return;
    bb_input_event e;
    e.kind = kind;
    e.x = x;
    e.y = y;
    e.mon = mon;
    e.extra = extra;
    g_q[g_qt] = e;
    g_qt = (g_qt + 1) % Q_MAX;
    g_qn++;
}

int32_t bb_next_event(bb_input_event* out) {
    if (out == nullptr || g_qn <= 0) return 0;
    *out = g_q[g_qh];
    g_qh = (g_qh + 1) % Q_MAX;
    g_qn--;
    return 1;
}

/* ------------------------------------------------------------------------ */
/* Time and clock timer                                                      */

int32_t bb_local_time(bb_datetime* out) {
    if (out == nullptr) return BB_ERR_GENERIC;
    SYSTEMTIME st;
    GetLocalTime(&st);
    out->year = st.wYear;
    out->month = st.wMonth;
    out->day = st.wDay;
    out->weekday = st.wDayOfWeek;
    out->hour = st.wHour;
    out->minute = st.wMinute;
    out->second = st.wSecond;
    return BB_OK;
}

int32_t bb_set_clock_timer(uint32_t ms) {
    if (ms < 100) ms = 100;
    if (ms > 65000) ms = 65000;
    bb_winmsg_kill_timer(BB_TIMER_CLOCK);
    return bb_winmsg_set_timer(BB_TIMER_CLOCK, ms);
}

/* ------------------------------------------------------------------------ */
/* Monitors                                                                  */

struct MonEnum { int index; int count; RECT rc; int dpi; int primary; int want; int found; };

static BOOL CALLBACK mon_enum_proc(HMONITOR mon, HDC, LPRECT, LPARAM lp) {
    MonEnum* e = (MonEnum*)lp;
    if (e->want >= 0 && e->index != e->want) {
        e->index++;
        return TRUE;
    }
    MONITORINFOEXW mi;
    memset(&mi, 0, sizeof mi);
    mi.cbSize = sizeof mi;
    if (GetMonitorInfoW(mon, &mi)) {
        int dpi = 96;
        typedef HRESULT(WINAPI* GetDpiForMonitorFn)(HMONITOR, int, UINT*, UINT*);
        HMODULE shcore = GetModuleHandleW(L"shcore.dll");
        if (shcore == nullptr) shcore = LoadLibraryW(L"shcore.dll");
        if (shcore != nullptr) {
            GetDpiForMonitorFn fn = (GetDpiForMonitorFn)GetProcAddress(shcore, "GetDpiForMonitor");
            if (fn != nullptr) {
                UINT dx = 96, dy = 96;
                if (SUCCEEDED(fn(mon, 0, &dx, &dy)) && dx >= 48 && dx <= 480) dpi = (int)dx;
            }
        }
        e->rc = mi.rcMonitor;
        e->dpi = dpi;
        e->primary = (mi.dwFlags & MONITORINFOF_PRIMARY) ? 1 : 0;
        e->found = 1;
    }
    e->index++;
    e->count++;
    return e->want < 0;
}

int32_t bb_monitor_count(void) {
    MonEnum e;
    memset(&e, 0, sizeof e);
    e.want = -1;
    EnumDisplayMonitors(nullptr, nullptr, mon_enum_proc, (LPARAM)&e);
    return e.count;
}

int bb_monitor_rect_at(int index, RECT* out) {
    if (out == nullptr || index < 0) return 0;
    MonEnum e;
    memset(&e, 0, sizeof e);
    e.want = index;
    EnumDisplayMonitors(nullptr, nullptr, mon_enum_proc, (LPARAM)&e);
    if (!e.found) return 0;
    *out = e.rc;
    return 1;
}

int32_t bb_monitor_metrics(int32_t index, bb_metrics* out) {
    if (out == nullptr || index < 0) return BB_ERR_GENERIC;
    MonEnum e;
    memset(&e, 0, sizeof e);
    e.want = index;
    EnumDisplayMonitors(nullptr, nullptr, mon_enum_proc, (LPARAM)&e);
    if (!e.found) return BB_ERR_GENERIC;
    out->width = (int32_t)(e.rc.right - e.rc.left);
    out->height = (int32_t)(e.rc.bottom - e.rc.top);
    out->dpi = e.dpi;
    out->primary = e.primary;
    return BB_OK;
}

/* ------------------------------------------------------------------------ */
/* Running app windows and icons                                             */

#define APP_MAX 64
#define APP_ICON 32

struct AppEntry {
    uint64_t id;
    IWICBitmapSource* icon;
};

static AppEntry g_apps[APP_MAX];
static int g_app_count = 0;
static uint32_t g_apps_version = 1;
static int g_apps_dirty = 0;
static IWICImagingFactory* g_wic = nullptr;
static HWINEVENTHOOK g_hook_fg = nullptr;
static HWINEVENTHOOK g_hook_obj = nullptr;

static int is_own_class(const WCHAR* cls) {
    return wcscmp(cls, BB_MSG_CLASS_NAME) == 0 || wcscmp(cls, BB_SHOW_CLASS_NAME) == 0 ||
           wcscmp(cls, BB_INPUT_CLASS_NAME) == 0;
}

static int is_app_window(HWND h) {
    if (h == nullptr || !IsWindow(h) || !IsWindowVisible(h)) return 0;
    WCHAR cls[128];
    if (GetClassNameW(h, cls, 128) <= 0) return 0;
    if (is_own_class(cls)) return 0;
    if (wcscmp(cls, L"Progman") == 0 || wcscmp(cls, L"WorkerW") == 0 ||
        wcscmp(cls, L"Shell_TrayWnd") == 0 || wcscmp(cls, L"Shell_SecondaryTrayWnd") == 0 ||
        wcscmp(cls, L"Windows.UI.Core.CoreWindow") == 0 || wcscmp(cls, L"ApplicationFrameWindow") == 0 && GetWindow(h, GW_OWNER) != nullptr)
        return 0;
    LONG_PTR ex = GetWindowLongPtrW(h, GWL_EXSTYLE);
    if ((ex & WS_EX_TOOLWINDOW) != 0 && (ex & WS_EX_APPWINDOW) == 0) return 0;
    HWND owner = GetWindow(h, GW_OWNER);
    if (owner != nullptr && (ex & WS_EX_APPWINDOW) == 0) return 0;
    DWORD cloak = 0;
    if (SUCCEEDED(DwmGetWindowAttribute(h, DWMWA_CLOAKED, &cloak, sizeof cloak)) && cloak != 0) return 0;
    DWORD pid = 0;
    GetWindowThreadProcessId(h, &pid);
    if (pid == 0 || pid == GetCurrentProcessId()) return 0;
    WCHAR title[4];
    if (GetWindowTextW(h, title, 4) <= 0) return 0;
    return 1;
}

static IWICBitmapSource* icon_to_wic(HICON ic, int owned) {
    if (ic == nullptr || g_wic == nullptr) {
        if (owned && ic != nullptr) DestroyIcon(ic);
        return nullptr;
    }
    HDC screen = GetDC(nullptr);
    HDC mem = CreateCompatibleDC(screen);
    BITMAPINFO bmi;
    memset(&bmi, 0, sizeof bmi);
    bmi.bmiHeader.biSize = sizeof(BITMAPINFOHEADER);
    bmi.bmiHeader.biWidth = APP_ICON;
    bmi.bmiHeader.biHeight = -APP_ICON;
    bmi.bmiHeader.biPlanes = 1;
    bmi.bmiHeader.biBitCount = 32;
    bmi.bmiHeader.biCompression = BI_RGB;
    void* bits = nullptr;
    HBITMAP dib = CreateDIBSection(mem, &bmi, DIB_RGB_COLORS, &bits, nullptr, 0);
    IWICBitmapSource* result = nullptr;
    if (dib != nullptr && bits != nullptr) {
        HGDIOBJ old = SelectObject(mem, dib);
        memset(bits, 0, (size_t)APP_ICON * APP_ICON * 4);
        DrawIconEx(mem, 0, 0, ic, APP_ICON, APP_ICON, 0, nullptr, DI_NORMAL);
        SelectObject(mem, old);
        /* Icons without an alpha channel come back with zero alpha; make them opaque. */
        BYTE* px = (BYTE*)bits;
        int any_alpha = 0;
        int any_color = 0;
        for (int i = 0; i < APP_ICON * APP_ICON; i++) {
            if (px[i * 4 + 3] != 0) any_alpha = 1;
            if (px[i * 4] != 0 || px[i * 4 + 1] != 0 || px[i * 4 + 2] != 0) any_color = 1;
        }
        if (any_color && !any_alpha) {
            for (int i = 0; i < APP_ICON * APP_ICON; i++) px[i * 4 + 3] = 0xFF;
        }
        IWICBitmap* wb = nullptr;
        if (SUCCEEDED(g_wic->CreateBitmapFromHBITMAP(dib, nullptr, WICBitmapUseAlpha, &wb)) && wb != nullptr) {
            IWICFormatConverter* conv = nullptr;
            if (SUCCEEDED(g_wic->CreateFormatConverter(&conv)) && conv != nullptr) {
                HRESULT hr = conv->Initialize(wb, GUID_WICPixelFormat32bppPBGRA, WICBitmapDitherTypeNone,
                                              nullptr, 0.0, WICBitmapPaletteTypeCustom);
                if (SUCCEEDED(hr)) {
                    result = conv;
                } else {
                    conv->Release();
                }
            }
            wb->Release();
        }
        DeleteObject(dib);
    }
    DeleteDC(mem);
    ReleaseDC(nullptr, screen);
    if (owned) DestroyIcon(ic);
    return result;
}

static IWICBitmapSource* extract_icon(HWND h) {
    DWORD_PTR r = 0;
    HICON ic = nullptr;
    if (SendMessageTimeoutW(h, WM_GETICON, ICON_SMALL2, 0, SMTO_ABORTIFHUNG, 120, &r) && r != 0) {
        ic = (HICON)r;
    } else if (SendMessageTimeoutW(h, WM_GETICON, ICON_SMALL, 0, SMTO_ABORTIFHUNG, 120, &r) && r != 0) {
        ic = (HICON)r;
    } else if (SendMessageTimeoutW(h, WM_GETICON, ICON_BIG, 0, SMTO_ABORTIFHUNG, 120, &r) && r != 0) {
        ic = (HICON)r;
    }
    if (ic == nullptr) ic = (HICON)GetClassLongPtrW(h, GCLP_HICONSM);
    if (ic == nullptr) ic = (HICON)GetClassLongPtrW(h, GCLP_HICON);
    if (ic != nullptr) {
        HICON copy = CopyIcon(ic);
        if (copy != nullptr) return icon_to_wic(copy, 1);
    }
    /* Fallback: icon of the executable backing the window. */
    DWORD pid = 0;
    GetWindowThreadProcessId(h, &pid);
    if (pid != 0) {
        HANDLE proc = OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, FALSE, pid);
        if (proc != nullptr) {
            WCHAR path[MAX_PATH * 2];
            DWORD cap = MAX_PATH * 2;
            if (QueryFullProcessImageNameW(proc, 0, path, &cap)) {
                SHFILEINFOW sfi;
                memset(&sfi, 0, sizeof sfi);
                if (SHGetFileInfoW(path, 0, &sfi, sizeof sfi, SHGFI_ICON | SHGFI_SMALLICON) && sfi.hIcon != nullptr) {
                    IWICBitmapSource* src = icon_to_wic(sfi.hIcon, 1);
                    CloseHandle(proc);
                    return src;
                }
            }
            CloseHandle(proc);
        }
    }
    return nullptr;
}

struct FindApps { HWND h[APP_MAX]; int n; };

static BOOL CALLBACK enum_apps_proc(HWND h, LPARAM lp) {
    FindApps* f = (FindApps*)lp;
    if (f->n >= APP_MAX) return FALSE;
    if (is_app_window(h)) f->h[f->n++] = h;
    return TRUE;
}

static void apps_refresh(void) {
    g_apps_dirty = 0;
    FindApps f;
    memset(&f, 0, sizeof f);
    EnumWindows(enum_apps_proc, (LPARAM)&f);
    AppEntry old[APP_MAX];
    int old_n = g_app_count;
    memcpy(old, g_apps, sizeof old);
    int changed = (f.n != old_n);
    int used[APP_MAX];
    memset(used, 0, sizeof used);
    memset(g_apps, 0, sizeof g_apps);
    for (int i = 0; i < f.n; i++) {
        uint64_t id = (uint64_t)(uintptr_t)f.h[i];
        IWICBitmapSource* icon = nullptr;
        for (int j = 0; j < old_n; j++) {
            if (!used[j] && old[j].id == id) {
                icon = old[j].icon;
                used[j] = 1;
                old[j].icon = nullptr;
                break;
            }
        }
        if (icon == nullptr) icon = extract_icon(f.h[i]);
        g_apps[i].id = id;
        g_apps[i].icon = icon;
        if (i >= old_n || old[i].id != id) changed = 1;
    }
    for (int j = 0; j < old_n; j++) {
        if (old[j].icon != nullptr) old[j].icon->Release();
    }
    g_app_count = f.n;
    if (changed) {
        g_apps_version++;
        int icons = 0;
        for (int i = 0; i < g_app_count; i++) {
            if (g_apps[i].icon != nullptr) icons++;
        }
        bb_log("INFO", "apps refreshed count=%d icons=%d wic=%d", g_app_count, icons, g_wic != nullptr ? 1 : 0);
    }
}

uint32_t bb_apps_version(void) {
    if (g_apps_dirty) apps_refresh();
    return g_apps_version;
}

int32_t bb_apps_count(void) {
    if (g_apps_dirty) apps_refresh();
    return g_app_count;
}

int32_t bb_app_id(int32_t index, uint64_t* out_id) {
    if (g_apps_dirty) apps_refresh();
    if (out_id == nullptr || index < 0 || index >= g_app_count) return BB_ERR_GENERIC;
    *out_id = g_apps[index].id;
    return BB_OK;
}

void* bb_app_icon_source(uint64_t id) {
    for (int i = 0; i < g_app_count; i++) {
        if (g_apps[i].id == id) return (void*)g_apps[i].icon;
    }
    return nullptr;
}

int bb_app_is_active(uint64_t id) {
    HWND fg = GetForegroundWindow();
    return fg != nullptr && (uint64_t)(uintptr_t)fg == id;
}

int32_t bb_app_activate(uint64_t id) {
    HWND h = (HWND)(uintptr_t)id;
    if (h == nullptr || !IsWindow(h)) return BB_ERR_GENERIC;
    if (GetForegroundWindow() == h) {
        ShowWindow(h, SW_MINIMIZE);
        return BB_OK;
    }
    if (IsIconic(h)) ShowWindow(h, SW_RESTORE);
    HWND fg = GetForegroundWindow();
    DWORD fg_thread = fg ? GetWindowThreadProcessId(fg, nullptr) : 0;
    DWORD cur = GetCurrentThreadId();
    if (fg_thread != 0 && fg_thread != cur) AttachThreadInput(cur, fg_thread, TRUE);
    if (!SetForegroundWindow(h)) {
        SwitchToThisWindow(h, TRUE);
    }
    if (fg_thread != 0 && fg_thread != cur) AttachThreadInput(cur, fg_thread, FALSE);
    return BB_OK;
}

int32_t bb_app_activate_index(int32_t index) {
    if (g_apps_dirty) apps_refresh();
    if (index < 0 || index >= g_app_count) return BB_ERR_GENERIC;
    return bb_app_activate(g_apps[index].id);
}

/* ------------------------------------------------------------------------ */
/* Foreground / window change notifications                                  */

static void CALLBACK win_event_proc(HWINEVENTHOOK, DWORD event, HWND hwnd, LONG idObject, LONG idChild, DWORD, DWORD) {
    if (idObject != OBJID_WINDOW || idChild != CHILDID_SELF) return;
    if (event == EVENT_SYSTEM_FOREGROUND) {
        if (!g_apps_dirty) {
            g_apps_dirty = 1;
            bb_winmsg_post_apps();
        }
        return;
    }
    if (event == EVENT_OBJECT_DESTROY || event == EVENT_OBJECT_HIDE) {
        if (is_app_window(hwnd) || IsWindow(hwnd)) {
            if (!g_apps_dirty) {
                g_apps_dirty = 1;
                bb_winmsg_post_apps();
            }
        }
        return;
    }
    if (is_app_window(hwnd)) {
        if (!g_apps_dirty) {
            g_apps_dirty = 1;
            bb_winmsg_post_apps();
        }
    }
}

void bb_apps_init(HWND notify) {
    (void)notify;
    if (g_wic == nullptr) {
        HRESULT hr = CoCreateInstance(CLSID_WICImagingFactory, nullptr, CLSCTX_INPROC_SERVER,
                                      __uuidof(IWICImagingFactory), (void**)&g_wic);
        bb_log("INFO", "wic init hr=0x%08lx", (unsigned long)hr);
    }
    g_hook_fg = SetWinEventHook(EVENT_SYSTEM_FOREGROUND, EVENT_SYSTEM_FOREGROUND, nullptr, win_event_proc, 0, 0, WINEVENT_OUTOFCONTEXT);
    g_hook_obj = SetWinEventHook(EVENT_OBJECT_CREATE, EVENT_OBJECT_NAMECHANGE, nullptr, win_event_proc, 0, 0, WINEVENT_OUTOFCONTEXT);
    g_apps_dirty = 1;
    apps_refresh();
}

void bb_apps_shutdown(void) {
    if (g_hook_fg != nullptr) UnhookWinEvent(g_hook_fg);
    if (g_hook_obj != nullptr) UnhookWinEvent(g_hook_obj);
    g_hook_fg = nullptr;
    g_hook_obj = nullptr;
    for (int i = 0; i < g_app_count; i++) {
        if (g_apps[i].icon != nullptr) g_apps[i].icon->Release();
        g_apps[i].icon = nullptr;
    }
    g_app_count = 0;
    if (g_wic != nullptr) {
        g_wic->Release();
        g_wic = nullptr;
    }
    g_apps_dirty = 0;
}
