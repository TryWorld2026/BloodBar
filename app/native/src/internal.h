#pragma once

#ifndef _CRT_SECURE_NO_WARNINGS
#define _CRT_SECURE_NO_WARNINGS
#endif

#define WIN32_LEAN_AND_MEAN
#define UNICODE
#define _UNICODE

#include <windows.h>
#include <stdint.h>

#include "../include/bloodbar_native.h"

#define BB_MAX_PATH 1024
#define BB_MSG_CLASS_NAME L"BloodBar.Message"
#define BB_SHOW_CLASS_NAME L"BloodBar.Show"
#define BB_INPUT_CLASS_NAME L"BloodBar.Input"

typedef struct {
    WCHAR home[BB_MAX_PATH];
    WCHAR taskbar_file[BB_MAX_PATH];
    WCHAR log_file[BB_MAX_PATH];
    WCHAR crash_file[BB_MAX_PATH];
} bb_paths;

/* util.c */
extern bb_paths g_paths;
int bb_paths_ensure(void);
void bb_wappend(WCHAR* dst, size_t cap, const WCHAR* src);
int bb_utf8_to_utf16(const char* s, WCHAR* out, int cap);
int bb_utf16_to_utf8(const WCHAR* w, char* out, int cap);
void bb_log_init(void);
void bb_log(const char* level, const char* fmt, ...);
void bb_crash_install(void);
int bb_mutex_acquire(void);
void bb_mutex_release(void);
void bb_console_set_utf8(void);

/* taskbar.c */
int bb_tray_hide(void);
int bb_tray_show(void);
int bb_tray_any_visible(void);
int bb_tray_capture_rect(RECT* out);
int bb_strip_from_tray(const RECT* tray, RECT* strip);
void bb_strip_record(const RECT* strip);
int bb_taskbar_state_exists(void);
int bb_taskbar_state_write(void);
int bb_taskbar_state_remove(void);
int bb_taskbar_restore_once(void);

int bb_strip_read_print(void);
int bb_strip_probe(int* found, int32_t out[4]);
int bb_strip_current(RECT* out);

/* compose.cpp */
int32_t bb_scene_start(void);
int32_t bb_scene_apply(int32_t backdrop, int32_t blur_px, uint32_t tint,
                       uint32_t rim, int32_t rim_width_px, uint32_t shadow,
                       int32_t shadow_blur_px, int32_t shadow_dy_px,
                       int32_t radius_px, int32_t inset_px);
int32_t bb_scene_label(const char* left_utf8, const char* right_utf8);
int32_t bb_scene_reveal(double reveal);
int32_t bb_scene_stop(void);
int32_t bb_render_view(int32_t view, const char* path_utf8, int32_t layers);
int32_t bb_gfx_cleanup(void);

/* apps.cpp + scene shell hooks */
void bb_input_push(int32_t kind, int32_t x, int32_t y, int32_t mon, int32_t extra);
void bb_apps_init(HWND notify);
void bb_apps_shutdown(void);
void* bb_app_icon_source(uint64_t id);
int bb_app_is_active(uint64_t id);
int bb_monitor_rect_at(int index, RECT* out);
void bb_scene_edge_tick(void);
void bb_scene_rebuild_all(void);

/* winmsg.c */
int bb_winmsg_init(HINSTANCE hinst);
void bb_winmsg_destroy(void);
HWND bb_winmsg_hwnd(void);
int bb_winmsg_pump(uint32_t timeout_ms);
int bb_winmsg_signal_stop(void);
void bb_winmsg_install_ctrl_handler(void);
void bb_winmsg_post_apps(void);
int bb_winmsg_set_timer(UINT_PTR id, uint32_t ms);
void bb_winmsg_kill_timer(UINT_PTR id);

#define BB_TIMER_CLOCK 2
#define BB_TIMER_EDGE 3
int bb_winmsg_set_clock_timer(uint32_t ms);

/* guard.c */
int bb_guard_spawn(void);
int bb_guard_wait_and_restore(uint32_t pid);

/* native.c */
extern int g_takeover_active;
