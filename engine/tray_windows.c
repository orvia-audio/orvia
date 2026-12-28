#define WIN32_LEAN_AND_MEAN
#define UNICODE
#define _UNICODE
#include <windows.h>
#include <shellapi.h>
#include <stdint.h>

enum { ICON_MESSAGE = WM_APP+1, OPEN = 1, QUIT = 2 };
static NOTIFYICONDATAW icon;
static UINT taskbar_created, action, japanese;
static ULONGLONG retry;

static void install(void) {
    if (Shell_NotifyIconW(NIM_ADD, &icon)) {
        icon.uVersion = NOTIFYICON_VERSION_4;
        Shell_NotifyIconW(NIM_SETVERSION, &icon);
        retry = 0;
    } else retry = GetTickCount64()+10000;
}

static LRESULT CALLBACK event(HWND window, UINT msg, WPARAM wp, LPARAM lp) {
    if (msg == taskbar_created && taskbar_created) {
        install();
        return 0;
    }
    if (msg == ICON_MESSAGE) {
        switch (LOWORD(lp)) {
        case WM_CONTEXTMENU: case WM_RBUTTONUP: {
            HMENU menu = CreatePopupMenu();
            if (!menu) break;
            AppendMenuW(menu, MF_STRING, OPEN, japanese ? L"Orvia を開く" : L"Open Orvia");
            AppendMenuW(menu, MF_STRING, QUIT, japanese ? L"Orvia を終了" : L"Quit Orvia");
            POINT p;
            GetCursorPos(&p);
            SetForegroundWindow(window);
            action = TrackPopupMenu(menu, TPM_RETURNCMD | TPM_RIGHTBUTTON, p.x, p.y, 0, window, NULL);
            PostMessageW(window, WM_NULL, 0, 0);
            DestroyMenu(menu);
            break;
        }
        case NIN_SELECT: case NIN_KEYSELECT: case WM_LBUTTONDBLCLK:
            action = OPEN;
            break;
        }
        return 0;
    }
    if (msg == WM_ENDSESSION && wp) { action = QUIT; return 0; }
    return DefWindowProcW(window, msg, wp, lp);
}

static void init(void) {
    HINSTANCE instance = GetModuleHandleW(NULL);
    WNDCLASSW wc = { .lpfnWndProc = event, .hInstance = instance, .lpszClassName = L"OrviaMenu" };
    if (!RegisterClassW(&wc) && GetLastError() != ERROR_CLASS_ALREADY_EXISTS) return;
    taskbar_created = RegisterWindowMessageW(L"TaskbarCreated");
    icon.cbSize = sizeof(icon);
    icon.hWnd = CreateWindowExW(WS_EX_TOOLWINDOW, wc.lpszClassName, L"", WS_POPUP,
                               0, 0, 0, 0, NULL, NULL, instance, NULL);
    if (!icon.hWnd) return;
    icon.uID = 1;
    icon.uFlags = NIF_ICON | NIF_MESSAGE | NIF_TIP | NIF_SHOWTIP;
    icon.uCallbackMessage = ICON_MESSAGE;
    icon.hIcon = LoadIconW(instance, MAKEINTRESOURCEW(1));
    if (!icon.hIcon) icon.hIcon = LoadIconW(NULL, IDI_APPLICATION);
    wcscpy(icon.szTip, L"Orvia");
    install();
}

uint32_t orvia_tray_poll(uint32_t ja, uint32_t ms) {
    japanese = ja;
    if (!icon.hWnd) init();
    if (retry && GetTickCount64() >= retry) install();
    MsgWaitForMultipleObjectsEx(0, NULL, ms, QS_ALLINPUT, MWMO_INPUTAVAILABLE);
    MSG msg;
    while (PeekMessageW(&msg, NULL, 0, 0, PM_REMOVE)) {
        if (msg.message == WM_QUIT) action = QUIT;
        TranslateMessage(&msg);
        DispatchMessageW(&msg);
    }
    UINT result = action;
    action = 0;
    return result;
}

void orvia_tray_close(void) {
    if (!icon.hWnd) return;
    Shell_NotifyIconW(NIM_DELETE, &icon);
    DestroyWindow(icon.hWnd);
    icon.hWnd = NULL;
}
