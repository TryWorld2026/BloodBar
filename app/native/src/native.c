#include "internal.h"
#include <stdio.h>
#include <string.h>

int g_takeover_active = 0;

static struct {
    int initialized;
    uint32_t flags;
    int guard_only;
    int render_only;
} g;

int32_t bb_abi_version(void) {
    return (int32_t)BB_ABI_VERSION;
}

int32_t bb_console_utf8(void) {
    bb_console_set_utf8();
    return BB_OK;
}

int32_t bb_init(uint32_t flags) {
    if (g.initialized) return BB_OK;
    if (bb_paths_ensure() != 0) return BB_ERR_IO;
    bb_log_init();
    bb_log("INFO", "init flags=%u pid=%lu", (unsigned)flags, (unsigned long)GetCurrentProcessId());
    bb_crash_install();
    if ((flags & BB_INIT_GUARD) != 0) {
        g.initialized = 1;
        g.flags = flags;
        g.guard_only = 1;
        return BB_OK;
    }
    bb_console_set_utf8();
    if ((flags & BB_INIT_RENDER) != 0) {
        g.initialized = 1;
        g.flags = flags;
        g.render_only = 1;
        return BB_OK;
    }
    int mr = bb_mutex_acquire();
    if (mr != BB_OK) {
        bb_log("WARN", "another instance is running");
        return mr;
    }
    if (bb_winmsg_init(GetModuleHandleW(NULL)) != BB_OK) {
        bb_log("ERROR", "window init failed");
        bb_mutex_release();
        return BB_ERR_GENERIC;
    }
    bb_winmsg_install_ctrl_handler();
    g.initialized = 1;
    g.flags = flags;
    g.guard_only = 0;
    return BB_OK;
}

int32_t bb_takeover(void) {
    if (!g.initialized || g.guard_only) return BB_ERR_STATE;
    if ((g.flags & BB_INIT_TRY) != 0) return BB_OK;
    if (g_takeover_active) return BB_OK;
    RECT tray;
    if (!bb_tray_capture_rect(&tray)) {
        bb_log("ERROR", "Shell_TrayWnd not found");
        return BB_ERR_NO_TASKBAR;
    }
    int rc = bb_taskbar_state_write();
    if (rc != BB_OK) return rc;
    rc = bb_tray_hide();
    if (rc != BB_OK) {
        bb_taskbar_state_remove();
        return rc;
    }
    g_takeover_active = 1;
    RECT strip;
    if (bb_strip_from_tray(&tray, &strip)) {
        bb_strip_record(&strip);
    } else {
        bb_log("WARN", "taskbar not horizontal-docked, no strip mapped");
    }
    rc = bb_guard_spawn();
    if (rc != BB_OK) {
        bb_log("ERROR", "guard spawn failed, rolling back takeover");
        g_takeover_active = 0;
        bb_tray_show();
        bb_taskbar_state_remove();
        return rc;
    }
    bb_log("INFO", "takeover active");
    return BB_OK;
}

int32_t bb_pump(uint32_t timeout_ms) {
    if (!g.initialized || g.guard_only || g.render_only) return BB_ERR_STATE;
    return bb_winmsg_pump(timeout_ms);
}

int32_t bb_shutdown(void) {
    if (!g.initialized) return BB_OK;
    int rc = BB_OK;
    if (g.render_only) {
        bb_gfx_cleanup();
        bb_log("INFO", "render shutdown");
        g.initialized = 0;
        g.render_only = 0;
        g.flags = 0;
        return BB_OK;
    }
    if (!g.guard_only) {
        bb_scene_stop();
        if (g_takeover_active) {
            int r = bb_taskbar_restore_once();
            if (r < 0) {
                bb_log("ERROR", "restore on shutdown failed (%d)", r);
                rc = r;
            }
            g_takeover_active = 0;
        }
        bb_winmsg_destroy();
        bb_mutex_release();
    }
    bb_log("INFO", "shutdown rc=%d", rc);
    g.initialized = 0;
    g.guard_only = 0;
    g.flags = 0;
    return rc;
}

int32_t bb_signal_stop(void) {
    return bb_winmsg_signal_stop();
}

int32_t bb_restore(void) {
    if (bb_paths_ensure() != 0) return BB_ERR_IO;
    bb_log_init();
    int had = bb_taskbar_state_exists();
    HWND inst = FindWindowW(BB_MSG_CLASS_NAME, NULL);
    if (inst != NULL) {
        bb_log("INFO", "restore: asking running instance to exit");
        PostMessageW(inst, WM_CLOSE, 0, 0);
        for (int i = 0; i < 50; i++) {
            Sleep(100);
            if (FindWindowW(BB_MSG_CLASS_NAME, NULL) == NULL) break;
        }
    }
    int r = BB_ERR_NO_TASKBAR;
    for (int i = 0; i < 30; i++) {
        r = bb_taskbar_restore_once();
        if (r == BB_OK || r == BB_NOTHING) break;
        Sleep(100);
    }
    if (r == BB_OK) return BB_OK;
    if (r == BB_NOTHING) return had ? BB_OK : BB_NOTHING;
    bb_log("ERROR", "restore failed rc=%d", r);
    return r;
}

int32_t bb_strip(void) {
    return bb_strip_read_print();
}

int32_t bb_probe(void) {
    if (bb_paths_ensure() != 0) return BB_ERR_IO;
    bb_console_set_utf8();
    char u8[BB_MAX_PATH * 3 + 1];
    HWND th = FindWindowW(L"Shell_TrayWnd", NULL);
    RECT tr;
    int has_rect = (th != NULL && GetWindowRect(th, &tr)) ? 1 : 0;
    int vis = (th != NULL && IsWindowVisible(th)) ? 1 : 0;
    int state = bb_taskbar_state_exists() ? 1 : 0;
    int inst = FindWindowW(BB_MSG_CLASS_NAME, NULL) != NULL ? 1 : 0;
    printf("abi=%u\n", (unsigned)BB_ABI_VERSION);
    printf("pid=%lu\n", (unsigned long)GetCurrentProcessId());
    bb_utf16_to_utf8(g_paths.home, u8, (int)sizeof u8);
    printf("home=%s\n", u8);
    WCHAR exe[BB_MAX_PATH];
    DWORD en = GetModuleFileNameW(NULL, exe, BB_MAX_PATH);
    if (en > 0) {
        exe[BB_MAX_PATH - 1] = L'\0';
        bb_utf16_to_utf8(exe, u8, (int)sizeof u8);
        printf("exe=%s\n", u8);
    }
    printf("taskbar_found=%d\n", th != NULL ? 1 : 0);
    printf("taskbar_visible=%d\n", vis);
    if (has_rect) {
        printf("taskbar_rect=%ld,%ld,%ld,%ld\n", tr.left, tr.top, tr.right, tr.bottom);
    } else {
        printf("taskbar_rect=none\n");
    }
    printf("state_file=%d\n", state);
    printf("instance_window=%d\n", inst);
    HWND bar = FindWindowW(BB_SHOW_CLASS_NAME, NULL);
    HWND input = FindWindowW(BB_INPUT_CLASS_NAME, NULL);
    printf("bar_window=%d\n", bar != NULL ? 1 : 0);
    printf("bar_visible=%d\n", (bar != NULL && IsWindowVisible(bar)) ? 1 : 0);
    printf("input_window=%d\n", input != NULL ? 1 : 0);
    printf("input_visible=%d\n", (input != NULL && IsWindowVisible(input)) ? 1 : 0);
    RECT wa;
    if (SystemParametersInfoW(SPI_GETWORKAREA, 0, &wa, 0)) {
        printf("workarea=%ld,%ld,%ld,%ld\n", wa.left, wa.top, wa.right, wa.bottom);
    }
    int32_t r[4] = {0, 0, 0, 0};
    if (bb_strip_probe(NULL, r)) {
        printf("strip=%d %d %d %d\n", (int)r[0], (int)r[1], (int)r[2], (int)r[3]);
    } else {
        printf("strip=none\n");
    }
    fflush(stdout);
    return BB_OK;
}

int32_t bb_guard_main(uint32_t pid) {
    if (pid == 0) return BB_ERR_GENERIC;
    int r = bb_init(BB_INIT_GUARD);
    if (r != BB_OK) return r;
    return bb_guard_wait_and_restore(pid);
}
