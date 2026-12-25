#include "internal.h"
#include <stdio.h>
#include <string.h>

int bb_guard_spawn(void) {
    WCHAR exe[BB_MAX_PATH];
    DWORD n = GetModuleFileNameW(NULL, exe, BB_MAX_PATH);
    if (n == 0 || n >= BB_MAX_PATH) return BB_ERR_GUARD;
    exe[BB_MAX_PATH - 1] = L'\0';
    WCHAR comspec[BB_MAX_PATH];
    DWORD c = GetEnvironmentVariableW(L"ComSpec", comspec, BB_MAX_PATH);
    if (c == 0 || c >= BB_MAX_PATH) wcscpy(comspec, L"cmd.exe");
    WCHAR cmd[4096];
    int len = swprintf(cmd, 4096, L"\"%ls\" /c start \"\" /b \"%ls\" --guard --wait-pid %lu",
                       comspec, exe, (unsigned long)GetCurrentProcessId());
    if (len <= 0 || len >= 4096) return BB_ERR_GUARD;
    cmd[4095] = L'\0';
    STARTUPINFOW si;
    memset(&si, 0, sizeof si);
    si.cb = sizeof si;
    PROCESS_INFORMATION pi;
    memset(&pi, 0, sizeof pi);
    if (!CreateProcessW(NULL, cmd, NULL, NULL, FALSE, CREATE_NO_WINDOW, NULL, NULL, &si, &pi)) {
        bb_log("ERROR", "guard spawn failed (%lu)", (unsigned long)GetLastError());
        return BB_ERR_GUARD;
    }
    CloseHandle(pi.hThread);
    CloseHandle(pi.hProcess);
    bb_log("INFO", "guard spawned");
    return BB_OK;
}

int bb_guard_wait_and_restore(uint32_t pid) {
    if (bb_paths_ensure() != 0) return BB_ERR_IO;
    bb_log_init();
    bb_crash_install();
    bb_log("INFO", "guard started, watching pid=%u", (unsigned)pid);
    HANDLE h = OpenProcess(SYNCHRONIZE, FALSE, pid);
    if (h != NULL) {
        WaitForSingleObject(h, INFINITE);
        CloseHandle(h);
    }
    bb_log("INFO", "watched process exited, restoring taskbar");
    ULONGLONG start = GetTickCount64();
    for (;;) {
        int r = bb_taskbar_restore_once();
        if (r == BB_OK || r == BB_NOTHING) {
            bb_log("INFO", "guard done");
            return BB_OK;
        }
        if (GetTickCount64() - start > 10ull * 60ull * 1000ull) {
            bb_log("ERROR", "guard gave up restoring taskbar (rc=%d)", r);
            return r;
        }
        Sleep(500);
    }
}
