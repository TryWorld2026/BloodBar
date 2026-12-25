#include "internal.h"
#include <shlobj.h>
#include <stdarg.h>
#include <stdio.h>
#include <string.h>

bb_paths g_paths;
static int g_paths_ready = 0;
static HANDLE g_mutex = NULL;
static WCHAR g_log_file[BB_MAX_PATH];
static WCHAR g_crash_file[BB_MAX_PATH];

void bb_wappend(WCHAR* dst, size_t cap, const WCHAR* src) {
    size_t n = wcslen(dst);
    size_t m = wcslen(src);
    if (cap == 0 || n + 1 >= cap) return;
    if (n + m >= cap) m = cap - 1 - n;
    memcpy(dst + n, src, m * sizeof(WCHAR));
    dst[n + m] = L'\0';
}

static void strip_trailing_slash(WCHAR* p) {
    size_t n = wcslen(p);
    while (n > 3 && (p[n - 1] == L'\\' || p[n - 1] == L'/')) {
        p[--n] = L'\0';
    }
}

int bb_paths_ensure(void) {
    if (g_paths_ready) return 0;
    WCHAR v[BB_MAX_PATH];
    DWORD n = GetEnvironmentVariableW(L"BLOODBAR_HOME", v, BB_MAX_PATH);
    if (n > 0 && n < BB_MAX_PATH) {
        wcsncpy(g_paths.home, v, BB_MAX_PATH - 1);
    } else {
        DWORD m = GetEnvironmentVariableW(L"LOCALAPPDATA", v, BB_MAX_PATH);
        if (m == 0 || m >= BB_MAX_PATH) return -1;
        wcsncpy(g_paths.home, v, BB_MAX_PATH - 1);
        bb_wappend(g_paths.home, BB_MAX_PATH, L"\\BloodBar");
    }
    g_paths.home[BB_MAX_PATH - 1] = L'\0';
    strip_trailing_slash(g_paths.home);
    int rc = SHCreateDirectoryExW(NULL, g_paths.home, NULL);
    if (rc != ERROR_SUCCESS && rc != ERROR_ALREADY_EXISTS && rc != ERROR_FILE_EXISTS) return -1;
    wcscpy(g_paths.taskbar_file, g_paths.home);
    bb_wappend(g_paths.taskbar_file, BB_MAX_PATH, L"\\taskbar.txt");
    wcscpy(g_paths.log_file, g_paths.home);
    bb_wappend(g_paths.log_file, BB_MAX_PATH, L"\\bloodbar.log");
    wcscpy(g_paths.crash_file, g_paths.home);
    bb_wappend(g_paths.crash_file, BB_MAX_PATH, L"\\crash.txt");
    g_paths_ready = 1;
    return 0;
}

void bb_log_init(void) {
    if (g_paths_ready) wcscpy(g_log_file, g_paths.log_file);
}

static void log_rotate_if_needed(void) {
    WIN32_FILE_ATTRIBUTE_DATA d;
    if (GetFileAttributesExW(g_log_file, GetFileExInfoStandard, &d) &&
        d.nFileSizeHigh == 0 && d.nFileSizeLow > 512u * 1024u) {
        WCHAR old[BB_MAX_PATH];
        wcscpy(old, g_log_file);
        bb_wappend(old, BB_MAX_PATH, L".old");
        DeleteFileW(old);
        MoveFileExW(g_log_file, old, MOVEFILE_REPLACE_EXISTING);
    }
}

void bb_log(const char* level, const char* fmt, ...) {
    if (g_log_file[0] == L'\0') return;
    SYSTEMTIME st;
    GetLocalTime(&st);
    char msg[1024];
    va_list ap;
    va_start(ap, fmt);
    vsnprintf(msg, sizeof msg, fmt, ap);
    va_end(ap);
    msg[sizeof msg - 1] = '\0';
    char line[1200];
    int n = snprintf(line, sizeof line, "[%04d-%02d-%02d %02d:%02d:%02d] [%s] %s\r\n",
                     st.wYear, st.wMonth, st.wDay, st.wHour, st.wMinute, st.wSecond, level, msg);
    if (n <= 0) return;
    if ((size_t)n >= sizeof line) n = (int)(sizeof line) - 1;
    log_rotate_if_needed();
    FILE* f = NULL;
    if (_wfopen_s(&f, g_log_file, L"ab") != 0 || f == NULL) return;
    fwrite(line, 1, (size_t)n, f);
    fclose(f);
}

static LONG WINAPI crash_filter(EXCEPTION_POINTERS* ep) {
    if (g_crash_file[0] == L'\0') return EXCEPTION_CONTINUE_SEARCH;
    SYSTEMTIME st;
    GetLocalTime(&st);
    FILE* f = NULL;
    if (_wfopen_s(&f, g_crash_file, L"ab") == 0 && f != NULL) {
        DWORD code = 0;
        void* addr = NULL;
        if (ep != NULL && ep->ExceptionRecord != NULL) {
            code = ep->ExceptionRecord->ExceptionCode;
            addr = ep->ExceptionRecord->ExceptionAddress;
        }
        fprintf(f, "[%04d-%02d-%02d %02d:%02d:%02d] pid=%lu exception=0x%08lX address=%p\r\n",
                st.wYear, st.wMonth, st.wDay, st.wHour, st.wMinute, st.wSecond,
                (unsigned long)GetCurrentProcessId(), (unsigned long)code, addr);
        fclose(f);
    }
    return EXCEPTION_EXECUTE_HANDLER;
}

void bb_crash_install(void) {
    if (g_paths_ready) {
        wcscpy(g_crash_file, g_paths.crash_file);
        SetUnhandledExceptionFilter(crash_filter);
    }
}

int bb_mutex_acquire(void) {
    if (g_mutex != NULL) return BB_OK;
    HANDLE h = CreateMutexW(NULL, FALSE, L"Local\\BloodBar.Instance");
    if (h == NULL) return BB_ERR_GENERIC;
    if (GetLastError() == ERROR_ALREADY_EXISTS) {
        CloseHandle(h);
        return BB_ERR_ALREADY_RUNNING;
    }
    g_mutex = h;
    return BB_OK;
}

void bb_mutex_release(void) {
    if (g_mutex != NULL) {
        CloseHandle(g_mutex);
        g_mutex = NULL;
    }
}

int bb_utf8_to_utf16(const char* s, WCHAR* out, int cap) {
    if (s == NULL || out == NULL || cap <= 0) return -1;
    int n = MultiByteToWideChar(CP_UTF8, 0, s, -1, out, cap);
    if (n <= 0) {
        out[0] = L'\0';
        return -1;
    }
    out[cap - 1] = L'\0';
    return n - 1;
}

int bb_utf16_to_utf8(const WCHAR* w, char* out, int cap) {
    if (w == NULL || out == NULL || cap <= 0) return -1;
    int n = WideCharToMultiByte(CP_UTF8, 0, w, -1, out, cap, NULL, NULL);
    if (n <= 0) {
        out[0] = '\0';
        return -1;
    }
    out[cap - 1] = '\0';
    return n - 1;
}

void bb_console_set_utf8(void) {
    SetConsoleOutputCP(CP_UTF8);
    SetConsoleCP(CP_UTF8);
}
