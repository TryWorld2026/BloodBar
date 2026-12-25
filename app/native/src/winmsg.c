#include "internal.h"
#include <string.h>

#define EVENT_MAX 16
#define TIMER_REHIDE 1
#define TIMER_CLOCK 2
#define TIMER_EDGE 3

static HWND g_hwnd = NULL;
static UINT g_msg_taskbar_created = 0;
static int g_events[EVENT_MAX];
static int g_ev_head = 0;
static int g_ev_count = 0;
static int g_rehide_tries = 0;

static void event_push(int ev) {
    if (g_ev_count >= EVENT_MAX) return;
    g_events[(g_ev_head + g_ev_count) % EVENT_MAX] = ev;
    g_ev_count++;
}

static int event_pop(void) {
    if (g_ev_count <= 0) return BB_EVENT_NONE;
    int ev = g_events[g_ev_head];
    g_ev_head = (g_ev_head + 1) % EVENT_MAX;
    g_ev_count--;
    return ev;
}

static void rehide_tick(void) {
    if (!g_takeover_active) {
        if (g_hwnd != NULL) KillTimer(g_hwnd, TIMER_REHIDE);
        g_rehide_tries = 0;
        return;
    }
    if (bb_tray_hide() == BB_OK) {
        bb_log("INFO", "taskbar re-hidden after TaskbarCreated");
        if (g_hwnd != NULL) KillTimer(g_hwnd, TIMER_REHIDE);
        g_rehide_tries = 0;
        return;
    }
    g_rehide_tries++;
    if (g_rehide_tries > 100) {
        bb_log("ERROR", "gave up re-hiding taskbar");
        if (g_hwnd != NULL) KillTimer(g_hwnd, TIMER_REHIDE);
        g_rehide_tries = 0;
    }
}

static void rehide_start(void) {
    g_rehide_tries = 0;
    if (bb_tray_hide() == BB_OK) return;
    if (g_hwnd != NULL) SetTimer(g_hwnd, TIMER_REHIDE, 100, NULL);
}

static LRESULT CALLBACK wnd_proc(HWND h, UINT msg, WPARAM w, LPARAM l) {
    if (g_msg_taskbar_created != 0 && msg == g_msg_taskbar_created) {
        bb_log("INFO", "TaskbarCreated received (takeover=%d)", g_takeover_active);
        if (g_takeover_active) rehide_start();
        event_push(BB_EVENT_TASKBAR_CREATED);
        return 0;
    }
    switch (msg) {
    case WM_CLOSE:
        event_push(BB_EVENT_QUIT);
        return 0;
    case WM_APP + 1:
        event_push(BB_EVENT_APPS);
        return 0;
    case WM_QUERYENDSESSION:
        return TRUE;
    case WM_ENDSESSION:
        if (w != 0) {
            bb_log("INFO", "session ending, restoring taskbar");
            bb_taskbar_restore_once();
            event_push(BB_EVENT_SESSION_END);
        }
        return 0;
    case WM_TIMER:
        if (w == TIMER_REHIDE) {
            rehide_tick();
        } else if (w == TIMER_CLOCK) {
            if (g_hwnd != NULL) KillTimer(g_hwnd, TIMER_CLOCK);
            event_push(BB_EVENT_TIMER);
        } else if (w == TIMER_EDGE) {
            bb_scene_edge_tick();
        }
        return 0;
    default:
        break;
    }
    return DefWindowProcW(h, msg, w, l);
}

int bb_winmsg_init(HINSTANCE hinst) {
    if (g_hwnd != NULL) return BB_OK;
    WNDCLASSW wc;
    memset(&wc, 0, sizeof wc);
    wc.lpfnWndProc = wnd_proc;
    wc.hInstance = hinst;
    wc.lpszClassName = BB_MSG_CLASS_NAME;
    if (!RegisterClassW(&wc)) {
        DWORD e = GetLastError();
        if (e != ERROR_CLASS_ALREADY_EXISTS) return BB_ERR_GENERIC;
    }
    g_msg_taskbar_created = RegisterWindowMessageW(L"TaskbarCreated");
    g_hwnd = CreateWindowExW(0, BB_MSG_CLASS_NAME, L"BloodBar", WS_POPUP, 0, 0, 0, 0, NULL, NULL, hinst, NULL);
    if (g_hwnd == NULL) return BB_ERR_GENERIC;
    g_ev_head = 0;
    g_ev_count = 0;
    g_rehide_tries = 0;
    return BB_OK;
}

void bb_winmsg_destroy(void) {
    if (g_hwnd != NULL) {
        if (g_takeover_active) KillTimer(g_hwnd, TIMER_REHIDE);
        KillTimer(g_hwnd, TIMER_CLOCK);
        KillTimer(g_hwnd, TIMER_EDGE);
        DestroyWindow(g_hwnd);
        g_hwnd = NULL;
    }
    g_ev_head = 0;
    g_ev_count = 0;
}

HWND bb_winmsg_hwnd(void) {
    return g_hwnd;
}

int bb_winmsg_pump(uint32_t timeout_ms) {
    int ev = event_pop();
    if (ev != BB_EVENT_NONE) return ev;
    if (g_hwnd == NULL) return BB_ERR_STATE;
    DWORD wait = (timeout_ms == 0xFFFFFFFFu) ? INFINITE : (DWORD)timeout_ms;
    DWORD w = MsgWaitForMultipleObjectsEx(0, NULL, wait, QS_ALLINPUT, MWMO_INPUTAVAILABLE);
    if (w == WAIT_FAILED) return BB_ERR_GENERIC;
    MSG msg;
    while (PeekMessageW(&msg, NULL, 0, 0, PM_REMOVE)) {
        if (msg.message == WM_QUIT) {
            event_push(BB_EVENT_QUIT);
            break;
        }
        TranslateMessage(&msg);
        DispatchMessageW(&msg);
    }
    ev = event_pop();
    if (ev != BB_EVENT_NONE) return ev;
    return BB_EVENT_NONE;
}

void bb_winmsg_post_apps(void) {
    if (g_hwnd != NULL) PostMessageW(g_hwnd, WM_APP + 1, 0, 0);
}

int bb_winmsg_set_timer(UINT_PTR id, uint32_t ms) {
    if (g_hwnd == NULL) return 0;
    return SetTimer(g_hwnd, id, ms, NULL) != 0 ? 1 : 0;
}

void bb_winmsg_kill_timer(UINT_PTR id) {
    if (g_hwnd != NULL) KillTimer(g_hwnd, id);
}

int bb_winmsg_signal_stop(void) {
    HWND h = FindWindowW(BB_MSG_CLASS_NAME, NULL);
    if (h == NULL) return BB_ERR_NO_INSTANCE;
    if (!PostMessageW(h, WM_CLOSE, 0, 0)) return BB_ERR_GENERIC;
    return BB_OK;
}

static BOOL WINAPI ctrl_handler(DWORD kind) {
    switch (kind) {
    case CTRL_C_EVENT:
    case CTRL_BREAK_EVENT:
        if (g_hwnd != NULL) PostMessageW(g_hwnd, WM_CLOSE, 0, 0);
        return TRUE;
    case CTRL_CLOSE_EVENT:
    case CTRL_LOGOFF_EVENT:
    case CTRL_SHUTDOWN_EVENT:
        bb_log("INFO", "console control %lu: restoring taskbar", (unsigned long)kind);
        bb_taskbar_restore_once();
        return TRUE;
    default:
        break;
    }
    return FALSE;
}

void bb_winmsg_install_ctrl_handler(void) {
    SetConsoleCtrlHandler(ctrl_handler, TRUE);
}
