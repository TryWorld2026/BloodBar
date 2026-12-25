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
#define BB_INIT_TRY 1u   /* never touch the taskbar */
#define BB_INIT_GUARD 2u /* guard mode: paths + logging + crash handler only */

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
 * Normal mode only: write taskbar.txt, hide the taskbar, reserve the strip as
 * an AppBar, spawn the guard process and start the takeover. No-op in --try.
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

#ifdef __cplusplus
}
#endif
