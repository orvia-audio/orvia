#define WIN32_LEAN_AND_MEAN
#define UNICODE
#define _UNICODE
#include <windows.h>
#include <shellapi.h>
#include <tlhelp32.h>
#include <stdint.h>
#include <wchar.h>

enum { PATH_CAP = 32768 };
// CreateProcess handles are closed immediately on Windows.
void orvia_host_reap(void) {}

uint32_t orvia_host_japanese(void) {
    return PRIMARYLANGID(GetUserDefaultUILanguage()) == LANG_JAPANESE;
}

static BOOL CALLBACK own_window(HWND hwnd, LPARAM user) {
    DWORD id = 0;
    GetWindowThreadProcessId(hwnd, &id);
    if (id != GetCurrentProcessId() || GetWindow(hwnd, GW_OWNER)) return TRUE;
    wchar_t title[128];
    if (GetWindowTextW(hwnd, title, 128) <= 0 || wcsncmp(title, L"Orvia", 5)) return TRUE;
    *(HWND *)user = hwnd;
    return FALSE;
}

uint32_t orvia_host_visible(uint32_t raise) {
    HWND hwnd = NULL;
    EnumThreadWindows(GetCurrentThreadId(), own_window, (LPARAM)&hwnd);
    if (!hwnd) return 1;
    if (raise) {
        ShowWindow(hwnd, IsIconic(hwnd) ? SW_RESTORE : SW_SHOW);
        SetForegroundWindow(hwnd);
    }
    return IsWindowVisible(hwnd) && !IsIconic(hwnd);
}

static int sibling(wchar_t *result, int engine) {
    DWORD n = GetModuleFileNameW(NULL, result, PATH_CAP);
    if (!n || n >= PATH_CAP) return 0;
    wchar_t *base = wcsrchr(result, L'\\');
    if (!base || base - result > PATH_CAP-32) return 0;
    wcscpy(base+1, engine ? L"orvia-engine.exe" : L"orvia.exe");
    return 1;
}

uint32_t orvia_host_launch(uint32_t engine) {
    wchar_t path[PATH_CAP];
    if (!sibling(path, engine)) return 0;
    STARTUPINFOW info = { .cb = sizeof(info) };
    PROCESS_INFORMATION child;
    if (!CreateProcessW(path, NULL, NULL, NULL, FALSE, CREATE_NO_WINDOW,
                        NULL, NULL, &info, &child)) return 0;
    CloseHandle(child.hThread);
    CloseHandle(child.hProcess);
    return 1;
}

uint32_t orvia_host_open(const char *value, size_t n) {
    if (!n || n > 4*PATH_CAP || memchr(value, 0, n)) return 0;
    wchar_t path[PATH_CAP];
    int size = MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, value, (int)n, path, PATH_CAP-1);
    if (!size) return 0;
    path[size] = 0;
    if (wcsncmp(path, L"https://", 8)) {
        for (int i = 0; i < size; ++i) if (path[i] == L'/') path[i] = L'\\';
    }
    return (INT_PTR)ShellExecuteW(NULL, L"open", path, NULL, NULL, SW_SHOWNORMAL) > 32;
}

// Pre-upgrade engines keep the lock but do not publish engine.pid on Windows.
// Send a cooperative request only to a unique sibling in the same session.
uint32_t orvia_host_legacy_engine(void) {
    wchar_t wanted[PATH_CAP], path[PATH_CAP];
    DWORD session, match = 0;
    if (!sibling(wanted, 1) || !ProcessIdToSessionId(GetCurrentProcessId(), &session)) return 0;
    HANDLE snapshot = CreateToolhelp32Snapshot(TH32CS_SNAPPROCESS, 0);
    if (snapshot == INVALID_HANDLE_VALUE) return 0;
    PROCESSENTRY32W entry = { .dwSize = sizeof(entry) };
    for (BOOL ok = Process32FirstW(snapshot, &entry); ok; ok = Process32NextW(snapshot, &entry)) {
        DWORD id;
        if (_wcsicmp(entry.szExeFile, L"orvia-engine.exe") ||
            !ProcessIdToSessionId(entry.th32ProcessID, &id) || id != session) continue;
        HANDLE handle = OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, FALSE, entry.th32ProcessID);
        if (!handle) continue;
        DWORD n = PATH_CAP;
        BOOL same = QueryFullProcessImageNameW(handle, 0, path, &n) && !_wcsicmp(path, wanted);
        CloseHandle(handle);
        if (same) {
            if (match) { match = 0; break; }
            match = entry.th32ProcessID;
        }
    }
    CloseHandle(snapshot);
    return match;
}
