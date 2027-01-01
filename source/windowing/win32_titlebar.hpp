#pragma once
#ifdef _WIN32
#include <windows.h>

static inline void applyWindowsTitlebarColor(HWND hWnd) {
    typedef HRESULT(WINAPI * PFN)(HWND, DWORD, LPCVOID, DWORD);
    static PFN fn = nullptr;
    static bool loaded = false;
    if (!loaded) {
        loaded = true;
        HMODULE m = LoadLibraryA("dwmapi.dll");
        if (m) fn = (PFN)GetProcAddress(m, "DwmSetWindowAttribute");
    }
    if (!fn) return;

    const COLORREF caption = RGB(92, 60, 90);
    const COLORREF text = RGB(255, 255, 255);
    fn(hWnd, 34 /* DWMWA_BORDER_COLOR */, &caption, sizeof(caption));
    fn(hWnd, 35 /* DWMWA_CAPTION_COLOR */, &caption, sizeof(caption));
    fn(hWnd, 36 /* DWMWA_TEXT_COLOR */, &text, sizeof(text));
}
#endif
