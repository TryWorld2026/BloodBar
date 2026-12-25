#pragma once

/*
 * BloodBar native C ABI.
 *
 * Everything that touches Win32 / COM / DirectComposition lives behind these
 * functions. Blood holds all business state and decides what to do; this layer
 * only executes. All functions are called from the Blood main thread unless
 * noted otherwise.
 */

#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

#define BB_ABI_VERSION 1u

/* bb_init flags */
#define BB_INIT_TRY 1u    /* never touch the taskbar */
#define BB_INIT_GUARD 2u  /* guard mode: paths + logging + crash handler only */
#define BB_INIT_RENDER 4u /* offscreen render mode: no mutex, no window, no instance */

/* Glass backdrop sources (bb_scene_apply) */
#define BB_BACKDROP_SOLID 0
#define BB_BACKDROP_WALLPAPER 1
#define BB_BACKDROP_LIVE 2

/* Frame views (bb_render_view) */
#define BB_VIEW_BAR 1

/* Return codes */
#define BB_OK 0
#define BB_RESTORED 0
#define BB_NOTHING 1
#define BB_ERR_GENERIC (-1)
#define BB_ERR_ALREADY_RUNNING (-2)
#define BB_ERR_NO_TASKBAR (-3)
#define BB_ERR_IO (-4)
#define BB_ERR_STATE (-5)
#define BB_ERR_NO_INSTANCE (-6)
#define BB_ERR_GUARD (-7)

/* Events returned by bb_pump */
#define BB_EVENT_NONE 0
#define BB_EVENT_TASKBAR_CREATED 1
#define BB_EVENT_QUIT 2
#define BB_EVENT_SESSION_END 3
#define BB_EVENT_TIMER 4
#define BB_EVENT_APPS 5

/* Monitor metrics (bb_monitor_metrics) */
typedef struct bb_metrics {
    int32_t width;
    int32_t height;
    int32_t dpi;
    int32_t primary;
} bb_metrics;

/* Local wall-clock time (bb_local_time) */
typedef struct bb_datetime {
    int32_t year;
    int32_t month;
    int32_t day;
    int32_t weekday;
    int32_t hour;
    int32_t minute;
    int32_t second;
} bb_datetime;

/* Pointer event from the bar input windows (bb_next_event).
   kind: 1 move, 2 left down, 3 left up, 4 leave, 5 right down. */
typedef struct bb_input_event {
    int32_t kind;
    int32_t x;
    int32_t y;
    int32_t mon;
    int32_t extra;
} bb_input_event;

/* Bar layout computed by Blood for one monitor; mirrored by core.BarLayout. */
typedef struct bb_layout {
    int32_t apps_x;
    int32_t apps_y;
    int32_t apps_w;
    int32_t apps_h;
    int32_t clock_x;
    int32_t clock_y;
    int32_t clock_w;
    int32_t clock_h;
    int32_t item_x0;
    int32_t item_step;
    int32_t item_size;
    int32_t shown;
    int32_t hovered;
    int32_t pressed;
    double hover_t;
    int32_t hop_item;
    double hop_t;
} bb_layout;

/* Version of the C ABI linked into this binary. */
int32_t bb_abi_version(void);

/* Ensure UTF-8 console output (best effort, no-op without a console). */
int32_t bb_console_utf8(void);

/*
 * Initialise the process: resolves the home directory
 * (%BLOODBAR_HOME% or %LOCALAPPDATA%\BloodBar), creates it, installs the crash
 * handler and logging. For normal and --try modes also acquires the single
 * instance mutex and creates the hidden message window.
 *
 * Returns BB_OK, BB_ERR_ALREADY_RUNNING, BB_ERR_IO or BB_ERR_GENERIC.
 */
int32_t bb_init(uint32_t flags);

/*
 * Normal mode only: write taskbar.txt, hide the taskbar, map the strip band
 * the old taskbar occupied (the hidden tray keeps its AppBar reservation),
 * spawn the guard process and start the takeover. No-op in --try.
 */
int32_t bb_takeover(void);

/*
 * Wait for the next event (message loop). timeout_ms = 0xFFFFFFFF blocks until
 * a message arrives. Returns BB_EVENT_* or a negative error.
 */
int32_t bb_pump(uint32_t timeout_ms);

/* Restore the taskbar if taken over, remove the AppBar, clean up. */
int32_t bb_shutdown(void);

/*
 * Standalone recovery used by `--restore`: if another instance is running it
 * is asked to exit first, then taskbar.txt is applied. Returns BB_RESTORED (0),
 * BB_NOTHING (1) or a negative error.
 */
int32_t bb_restore(void);

/* Ask a running instance to exit gracefully. BB_OK or BB_ERR_NO_INSTANCE. */
int32_t bb_signal_stop(void);

/* Guard process body: wait for pid to end, then restore the taskbar. */
int32_t bb_guard_main(uint32_t pid);

/* Print the reserved strip ("left top right bottom" or "none"). */
int32_t bb_strip(void);

/* Print platform diagnostics as key=value lines (for bug reports / e2e). */
int32_t bb_probe(void);

/*
 * Scene: the composed glass bar on the mapped strip.
 * bb_scene_start creates the showing/input window pair and the
 * DirectComposition + Direct2D (WARP) + DirectWrite pipeline. Returns BB_OK,
 * BB_NOTHING when no strip is mapped, or a negative error. Initial bar opacity
 * is 0 until bb_scene_reveal drives it (fade-in by the caller's spring).
 */
int32_t bb_scene_start(void);

/*
 * Push the glass property set. May be called before bb_scene_start (render
 * mode) or while the scene is running (repaints immediately). Colors are
 * 0xAARRGGBB. backdrop must be BB_BACKDROP_*; sizes are pixels.
 */
int32_t bb_scene_apply(int32_t backdrop, int32_t blur_px, uint32_t tint,
                       uint32_t rim, int32_t rim_width_px, uint32_t shadow,
                       int32_t shadow_blur_px, int32_t shadow_dy_px,
                       int32_t radius_px, int32_t inset_px);

/* Bar label texts, UTF-8 (defaults: "血栏" / "BloodBar"). */
int32_t bb_scene_label(const char* left_utf8, const char* right_utf8);

/* Root opacity of the bar, 0.0..1.0, applied without redrawing geometry. */
int32_t bb_scene_reveal(double reveal);

/* Destroy the scene windows and graphics. Safe to call when not started. */
int32_t bb_scene_stop(void);

/*
 * Offscreen render of a view to a PNG. view is BB_VIEW_BAR. layers is a bit
 * mask (1 shadow, 2 backdrop, 4 tint, 8 rim, 16 text, 31 all); selected layers
 * are saved separately under <out without .png>.layers/. The main PNG is
 * always the full composite. Prints key=value diagnostics on success.
 */
int32_t bb_render_view(int32_t view, const char* path_utf8, int32_t layers);

/* Release every graphics/compose resource (used by bb_shutdown). */
int32_t bb_gfx_cleanup(void);

/*
 * Bar configuration: align (0 start, 1 center), position (0 follow taskbar
 * edge, 1 top, 2 bottom), auto_hide (0/1), all_monitors (0/1). Calling while
 * the scene is running rebuilds the scenes at their new geometry.
 */
int32_t bb_scene_config(int32_t align, int32_t position, int32_t auto_hide, int32_t all_monitors);

/* Per-monitor layout, slot hover progress (0..1 per slot) and app id order. */
int32_t bb_scene_bar(int32_t mon, const bb_layout* layout,
                     const double* hover, size_t hover_count,
                     const uint64_t* order, size_t order_count);

/* Clock island text for every scene ("09:05", "12月25日 周五"), UTF-8. */
int32_t bb_scene_clock(const char* time_utf8, const char* date_utf8);

/* Monitors, time, pointer events, app list. */
int32_t bb_monitor_count(void);
int32_t bb_monitor_metrics(int32_t index, bb_metrics* out);
int32_t bb_local_time(bb_datetime* out);
int32_t bb_next_event(bb_input_event* out);
uint32_t bb_apps_version(void);
int32_t bb_apps_count(void);
int32_t bb_app_id(int32_t index, uint64_t* out_id);
int32_t bb_app_activate(uint64_t id);
int32_t bb_app_activate_index(int32_t index);
int32_t bb_monitor_bar_h(int32_t index);
int32_t bb_set_clock_timer(uint32_t ms);

#ifdef __cplusplus
}
#endif
