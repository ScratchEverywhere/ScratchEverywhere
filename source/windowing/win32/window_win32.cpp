#include "window_win32.hpp"
#include "renderers/d3d9/renderer_d3d9.hpp"
#include <algorithm>
#include <input_win32.hpp>
#include <libdlgmod/libdlgmod.h>
#include <log.hpp>
#include <math.hpp>
#include <os.hpp>
#include <renderer.hpp>
#include <shellapi.h>
#include <string>
#include <utf8.hpp>
#include <utility>

#if defined(RENDERER_OPENGL_CORE)
#include <renderers/opengl_core/renderer_gl_core.hpp>
#endif
#ifdef RENDERER_OPENGL
#include <renderers/opengl/renderer_gl.hpp>
#endif
#if defined(RENDERER_D3D9)
#include <renderers/d3d9/renderer_d3d9.hpp>
#endif

#include "../../../gfx/windows/resource.h"
#include "../win32_titlebar.hpp"

/* this beautiful code is not unicode safe but i am not going to care i am so sorry */

typedef HRESULT(WINAPI *PFNDWMSETWINDOWATTRIBUTE)(HWND hWnd, DWORD dwAttribute, LPCVOID pvAttribute, DWORD cbAttribute);

static PFNDWMSETWINDOWATTRIBUTE _DwmSetWindowAttribute = nullptr;
static HMODULE dwmapi = nullptr;

static std::string ansiToUtf8(const std::string &s) {
    if (s.empty()) return s;
    const int wlen = MultiByteToWideChar(CP_ACP, 0, s.c_str(), (int)s.size(), nullptr, 0);
    if (wlen <= 0) return s;
    std::wstring w(wlen, L'\0');
    MultiByteToWideChar(CP_ACP, 0, s.c_str(), (int)s.size(), w.data(), wlen);
    const int ulen = WideCharToMultiByte(CP_UTF8, 0, w.c_str(), wlen, nullptr, 0, nullptr, nullptr);
    if (ulen <= 0) return s;
    std::string out(ulen, '\0');
    WideCharToMultiByte(CP_UTF8, 0, w.c_str(), wlen, out.data(), ulen, nullptr, nullptr);
    return out;
}

static std::string clipboardText(HWND hWnd) {
    std::string text;
    if (!OpenClipboard(hWnd)) return text;
    if (HANDLE h = GetClipboardData(CF_TEXT)) {
        if (const char *p = static_cast<const char *>(GlobalLock(h))) text = p;
        GlobalUnlock(h);
    }
    CloseClipboard();
    text.erase(std::remove(text.begin(), text.end(), '\r'), text.end());
    text.erase(std::remove(text.begin(), text.end(), '\n'), text.end());
    return ansiToUtf8(text);
}

std::string win32ClipboardText(void *window) {
    return clipboardText(static_cast<HWND>(window));
}

static bool isDarkTheme() {
    DWORD dw;
    DWORD sz = sizeof(dw);
    int err;
    HKEY hkey;
    DWORD type;

    err = RegOpenKeyEx(HKEY_CURRENT_USER, "Software\\Microsoft\\Windows\\CurrentVersion\\Themes\\Personalize", 0, KEY_QUERY_VALUE, &hkey);
    if (err != ERROR_SUCCESS) {
        return false;
    }

    err = RegQueryValueEx(hkey, "AppsUseLightTheme", NULL, &type, (PBYTE)&dw, &sz);
    RegCloseKey(hkey);
    if (err != ERROR_SUCCESS || type != REG_DWORD) {
        return false;
    }

    return !dw;
}

static void setDarkTheme(HWND hWnd, bool dark) {
    BOOL v = dark ? TRUE : FALSE;

    if (_DwmSetWindowAttribute) _DwmSetWindowAttribute(hWnd, 20, &v, sizeof(v));
}

static LRESULT CALLBACK wndproc(HWND hWnd, UINT msg, WPARAM wp, LPARAM lp) {
    Input::mouseScrollDelta = 0;
    Input::mouseScrollPrecise = 0.0f;
    WindowWin32 *self = (WindowWin32 *)GetWindowLongPtr(hWnd, GWLP_USERDATA);
    if (self == nullptr) return DefWindowProc(hWnd, msg, wp, lp);

    switch (msg) {
    case WM_PAINT: {
        PAINTSTRUCT ps;
        HDC hDC = BeginPaint(hWnd, &ps);
        RECT r;

        GetClientRect(hWnd, &r);

        if (Render::currentRenderer == Renderers::GDI) {
            BitBlt(hDC, 0, 0, self->getWidth(), self->getHeight(), self->hDC, 0, 0, SRCCOPY);
        }
        EndPaint(hWnd, &ps);
        break;
    }
    case WM_ERASEBKGND: {
        return 1;
    }
    case WM_CLOSE: {
        self->shouldCloseFlag = 1;
        break;
    }
    case WM_QUIT: {
        self->shouldCloseFlag = 1;
        break;
    }
    case WM_WININICHANGE: {
        char *s = (char *)lp;
        if (s != NULL && strcmp(s, "ImmersiveColorSet") == 0) setDarkTheme(hWnd, isDarkTheme());
        break;
    }
    case WM_SIZE: {
        self->resize(LOWORD(lp), HIWORD(lp));
        break;
    }
#ifdef SE_FILE_DROP
    case WM_DROPFILES: {
        HDROP drop = (HDROP)wp;
        const UINT len = DragQueryFileW(drop, 0, nullptr, 0);
        if (len > 0 && OS::pendingOpenFile.empty()) {
            std::wstring wide(len + 1, L'\0');
            DragQueryFileW(drop, 0, wide.data(), len + 1);
            wide.resize(len);
            const int utf8Len = WideCharToMultiByte(CP_UTF8, 0, wide.c_str(), -1, nullptr, 0, nullptr, nullptr);
            if (utf8Len > 1) {
                std::string path(utf8Len - 1, '\0');
                WideCharToMultiByte(CP_UTF8, 0, wide.c_str(), -1, path.data(), utf8Len, nullptr, nullptr);
                OS::pendingOpenFile = std::move(path);
            }
        }
        DragFinish(drop);
        break;
    }
#endif
    case WM_MOUSEWHEEL: {
        const short delta = static_cast<short>(HIWORD(wp));
        Input::mouseScrollDelta += delta / WHEEL_DELTA;
        Input::mouseScrollPrecise += static_cast<float>(delta) / WHEEL_DELTA;
        break;
    }
    case WM_KEYDOWN: {
        if (!Input::textEditorActive || !Input::isTextInputActive()) return DefWindowProc(hWnd, msg, wp, lp);
        TextKey key;
        switch (wp) {
        case VK_LEFT:
            key = TextKey::Left;
            break;
        case VK_RIGHT:
            key = TextKey::Right;
            break;
        case VK_UP:
            key = TextKey::Up;
            break;
        case VK_DOWN:
            key = TextKey::Down;
            break;
        case VK_HOME:
            key = TextKey::Home;
            break;
        case VK_END:
            key = TextKey::End;
            break;
        case VK_DELETE:
            key = TextKey::Delete;
            break;
        default:
            return DefWindowProc(hWnd, msg, wp, lp);
        }
        const bool ctrl = GetKeyState(VK_CONTROL) < 0;
        Input::sendTextKey(key, (GetKeyState(VK_SHIFT) < 0 ? TextMod::Shift : 0) | (ctrl ? TextMod::Word : 0));
        break;
    }
    case WM_CHAR: {
        if (!Input::isTextInputActive()) break;
        if (Input::textEditorActive) {
            const uint8_t shift = GetKeyState(VK_SHIFT) < 0 ? TextMod::Shift : 0;
            switch (wp) {
            case '\b':
                Input::sendTextKey(TextKey::Backspace, shift);
                break;
            case 0x7F:
                Input::sendTextKey(TextKey::Backspace, shift | TextMod::Word);
                break; // Ctrl+Backspace
            case '\r':
                Input::sendTextKey(TextKey::Enter, shift);
                break;
            case '\t':
                Input::sendTextKey(TextKey::Tab, shift);
                break;
            case 27:
                Input::sendTextKey(TextKey::Escape, shift);
                break;
            case 0x01:
                Input::sendTextKey(TextKey::A, TextMod::Shortcut);
                break;
            case 0x03:
                Input::sendTextKey(TextKey::C, TextMod::Shortcut);
                break;
            case 0x16:
                Input::sendTextKey(TextKey::V, TextMod::Shortcut);
                break;
            case 0x18:
                Input::sendTextKey(TextKey::X, TextMod::Shortcut);
                break;
            default:
                if (wp >= 32) Input::sendTypedText(ansiToUtf8(std::string(1, static_cast<char>(wp))));
                break;
            }
            break;
        }
        switch (wp) {
        case '\b':
            utf8::eraseLast(Input::inputText, 1);
            break;
        case '\r':
        case 27: // escape
            Input::endTextInput();
            break;
        case 0x16: // Ctrl+V
            Input::inputText += clipboardText(hWnd);
            break;
        default:
            if (wp >= 32 && wp != 127) Input::inputText += ansiToUtf8(std::string(1, static_cast<char>(wp)));
            break;
        }
        break;
    }
    default: {
        return DefWindowProc(hWnd, msg, wp, lp);
    }
    }
    return 0;
}

#if defined(RENDERER_OPENGL) || defined(RENDERER_OPENGL_CORE)
typedef BOOL(APIENTRY *PFNWGLSWAPINTERVALEXT)(int);
#endif

WindowWin32::WindowWin32(int width, int height, const std::string &title) {
    Input::setGlobalInputDevice(new InputDevice_Win32);
    Input::textEventsNative = true;
    WNDCLASSEX wc;
#if defined(RENDERER_OPENGL) || defined(RENDERER_OPENGL_CORE)
    PIXELFORMATDESCRIPTOR pfd;
    int pf;
    PFNWGLSWAPINTERVALEXT swap_interval_ext = NULL;
#endif
#if defined(RENDERER_D3D9)
    HRESULT hr;
    D3DDISPLAYMODE dmode;
#endif

    this->shouldCloseFlag = 0;

    if (dwmapi == nullptr && _DwmSetWindowAttribute == nullptr) {
        dwmapi = LoadLibraryA("dwmapi.dll");

        _DwmSetWindowAttribute = (PFNDWMSETWINDOWATTRIBUTE)GetProcAddress(dwmapi, "DwmSetWindowAttribute");
    }

    memset(&wc, 0, sizeof(wc));
    wc.cbSize = sizeof(WNDCLASSEX);
    wc.style = CS_HREDRAW | CS_VREDRAW;
    wc.lpfnWndProc = wndproc;
    wc.cbClsExtra = 0;
    wc.cbWndExtra = 0;
    wc.hInstance = (HINSTANCE)GetModuleHandle(nullptr);
    wc.lpszClassName = "scratch";
    wc.lpszMenuName = nullptr;
    wc.hCursor = LoadCursor(nullptr, IDC_ARROW);
    wc.hbrBackground = GetSysColorBrush(COLOR_MENU);
    wc.hIcon = LoadIcon(wc.hInstance, MAKEINTRESOURCE(IDI_ICON1));
    wc.hIconSm = nullptr;

    RegisterClassExA(&wc); /* FIXME: technically you should check the value but, what if you wanted multiple windows? */

    this->hWnd = CreateWindowA("scratch", title.c_str(), WS_OVERLAPPEDWINDOW, CW_USEDEFAULT, CW_USEDEFAULT, width, height, nullptr, 0, wc.hInstance, nullptr);

    if (this->hWnd == nullptr) {
        error = "Failed to initialize Win32: Code " + std::to_string(GetLastError());
        return;
    }

    widget_set_owner(std::to_string((unsigned long long)(void *)this->hWnd).c_str());

#ifdef SE_FILE_DROP
    DragAcceptFiles(this->hWnd, TRUE);
#endif

    setDarkTheme(this->hWnd, isDarkTheme());
    applyWindowsTitlebarColor(this->hWnd);

    if (Render::currentRenderer == Renderers::GDI) {
#if defined(RENDERER_GDI)
        this->winDC = GetDC(this->hWnd);
        this->hDC = CreateCompatibleDC(this->winDC);
        this->hBitmap = CreateCompatibleBitmap(this->winDC, width, height);
        SelectObject(this->hDC, this->hBitmap);
#endif
    } else {
        this->winDC = GetDC(this->hWnd);
        this->hDC = this->winDC;
    }

    if (Render::currentRenderer == Renderers::OpenGL || Render::currentRenderer == Renderers::OpenGLCore) {
#if defined(RENDERER_OPENGL) || defined(RENDERER_OPENGL_CORE)
        memset(&pfd, 0, sizeof(pfd));
        pfd.nSize = sizeof(pfd);
        pfd.nVersion = 1;
        pfd.dwFlags = PFD_DRAW_TO_WINDOW | PFD_SUPPORT_OPENGL | PFD_DOUBLEBUFFER;
        pfd.cDepthBits = 32;
        pfd.cColorBits = 32;

        pf = ChoosePixelFormat(this->hDC, &pfd);
        SetPixelFormat(this->hDC, pf, &pfd);

        this->hGLRC = wglCreateContext(this->hDC);
        wglMakeCurrent(this->hDC, this->hGLRC);

        if ((swap_interval_ext =
                 (PFNWGLSWAPINTERVALEXT)wglGetProcAddress("wglSwapIntervalEXT")) != NULL) {
            swap_interval_ext(1);
        }

        if (Render::currentRenderer == Renderers::OpenGLCore) {
#ifdef RENDERER_OPENGL_CORE
            if (!gladLoaderLoadGL()) {
                error = "Failed to initialize GLAD";
                return;
            }
#endif
        }
#endif
    }

    if (Render::currentRenderer == Renderers::D3D9) {
#if defined(RENDERER_D3D9)
        if ((this->pD3D = Direct3DCreate9(D3D_SDK_VERSION)) == nullptr) {
            error = "Failed to create Direct3D 9 context";
            return;
        }

        if (FAILED(IDirect3D9_GetAdapterDisplayMode(this->pD3D, D3DADAPTER_DEFAULT, &dmode))) {
            error = "Failed to create Direct3D 9 display mode";
            return;
        }

        memset(&this->dpp, 0, sizeof(this->dpp));
        this->dpp.BackBufferFormat = dmode.Format;
        this->dpp.BackBufferCount = 1;
        this->dpp.SwapEffect = D3DSWAPEFFECT_DISCARD;
        this->dpp.PresentationInterval = D3DPRESENT_INTERVAL_ONE;
        this->dpp.Windowed = TRUE;
        this->dpp.EnableAutoDepthStencil = TRUE;
        this->dpp.AutoDepthStencilFormat = D3DFMT_D16;
        this->dpp.Flags = D3DPRESENTFLAG_LOCKABLE_BACKBUFFER;

        if (FAILED((hr = IDirect3D9_CreateDevice(this->pD3D, D3DADAPTER_DEFAULT, D3DDEVTYPE_HAL, this->hWnd, D3DCREATE_HARDWARE_VERTEXPROCESSING, &this->dpp, &this->pDev)))) {
            if (FAILED((hr = IDirect3D9_CreateDevice(this->pD3D, D3DADAPTER_DEFAULT, D3DDEVTYPE_HAL, this->hWnd, D3DCREATE_SOFTWARE_VERTEXPROCESSING, &this->dpp, &this->pDev)))) {
                hr = IDirect3D9_CreateDevice(this->pD3D, D3DADAPTER_DEFAULT, D3DDEVTYPE_REF, this->hWnd, D3DCREATE_SOFTWARE_VERTEXPROCESSING, &this->dpp, &this->pDev);
            }
        }

        if (FAILED(hr)) {
            error = "Failed to create Direct3D 9 device";
            return;
        }
#endif
    }

    SetWindowLongPtr(this->hWnd, GWLP_USERDATA, (LPARAM)this);

    this->resize(width, height);

    ShowWindow(this->hWnd, SW_NORMAL);
    UpdateWindow(this->hWnd);
}

void WindowWin32::cleanup() {
    if (Render::currentRenderer == Renderers::OpenGL || Render::currentRenderer == Renderers::OpenGLCore) {
#if defined(RENDERER_OPENGL) || defined(RENDERER_OPENGL_CORE)
        wglMakeCurrent(NULL, NULL);
#endif
    } else if (Render::currentRenderer == Renderers::D3D9) {
#if defined(RENDERER_D3D9)
        IDirect3DDevice9_Release(this->pDev);
        IDirect3D9_Release(this->pD3D);
#endif
    }

    if (Render::currentRenderer == Renderers::GDI) {
#if defined(RENDERER_GDI)
        DeleteObject(this->hBitmap);
        DeleteDC(this->hDC);
#endif
    }
    ReleaseDC(this->hWnd, this->winDC);

    if (Render::currentRenderer == Renderers::OpenGL || Render::currentRenderer == Renderers::OpenGLCore) {
#if defined(RENDERER_OPENGL) || defined(RENDERER_OPENGL_CORE)
        wglDeleteContext(this->hGLRC);
#endif
    }

    DestroyWindow(this->hWnd);
    /* we dont unregister class here because it would destroy eveyrthing if there are multiple windows */
    /* we also dont free library for same reason */
}

bool WindowWin32::shouldClose() {
    return this->shouldCloseFlag;
}

void WindowWin32::pollEvents() {
    MSG msg;
    while (PeekMessage(&msg, this->hWnd, 0, 0, PM_REMOVE)) {
        TranslateMessage(&msg);
        DispatchMessage(&msg);
    }
}

void WindowWin32::swapBuffers() {
    if (Render::currentRenderer == Renderers::D3D9) {
#if defined(RENDERER_D3D9)
        IDirect3DDevice9_Present(this->pDev, nullptr, nullptr, nullptr, nullptr);
#endif
    } else {
        if (Render::currentRenderer == Renderers::GDI) {
            InvalidateRect(this->hWnd, nullptr, FALSE);
            this->pollEvents(); /* this is to pump WM_PAINT */
        } else {
            SwapBuffers(this->hDC);
        }
    }
}

void WindowWin32::resize(int width, int height) {
    RECT rc;
    RECT wrc;

    this->width = width;
    this->height = height;

    rc.left = 0;
    rc.top = 0;
    rc.right = width;
    rc.bottom = height;
    AdjustWindowRect(&rc, GetWindowLongPtr(this->hWnd, GWL_STYLE), FALSE);

    if (Render::currentRenderer == Renderers::GDI) {
#if defined(RENDERER_GDI)
        DeleteObject(this->hBitmap);
        this->hBitmap = CreateCompatibleBitmap(this->winDC, width, height);
        SelectObject(this->hDC, this->hBitmap);
#endif
    }

    this->resized = true;

    GetWindowRect(this->hWnd, &wrc);
    if ((wrc.right - wrc.left) != (rc.right - rc.left) || (wrc.bottom - wrc.top) != (rc.bottom - rc.top)) {
        SetWindowPos(this->hWnd, nullptr, rc.left, rc.top, rc.right - rc.left, rc.bottom - rc.top, SWP_NOMOVE | SWP_NOZORDER);
    }

    Render::setRenderScale();
    Render::resizeSVGs();
}

int WindowWin32::getWidth() const {
    return this->width;
}

int WindowWin32::getHeight() const {
    return this->height;
}

int WindowWin32::getScreenWidth() const {
    MONITORINFO info{};
    info.cbSize = sizeof(info);
    const HMONITOR monitor = MonitorFromWindow(this->hWnd, MONITOR_DEFAULTTONEAREST);
    if (monitor && GetMonitorInfo(monitor, &info))
        return info.rcMonitor.right - info.rcMonitor.left;
    return GetSystemMetrics(SM_CXSCREEN);
}

int WindowWin32::getScreenHeight() const {
    MONITORINFO info{};
    info.cbSize = sizeof(info);
    const HMONITOR monitor = MonitorFromWindow(this->hWnd, MONITOR_DEFAULTTONEAREST);
    if (monitor && GetMonitorInfo(monitor, &info))
        return info.rcMonitor.bottom - info.rcMonitor.top;
    return GetSystemMetrics(SM_CYSCREEN);
}

void WindowWin32::setTitle(const std::string &title) {
    if (this->hWnd) SetWindowTextA(this->hWnd, title.c_str());
}

float WindowWin32::getPixelDensity() const {
    return 1.0;
}

void *WindowWin32::getHandle() {
    return this->hWnd;
}

void WindowWin32::setVsync(bool enable) {}
bool WindowWin32::getVsync() const { return false; }

bool WindowWin32::canOpenURL() const {
    return genericCanOpenURL();
}

bool WindowWin32::openURL(const std::string &url) {
    return genericOpenURL(url);
}
