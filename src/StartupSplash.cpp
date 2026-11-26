#include "base/Base.h"
#include "gui/Dpi.h"
#include "Theme.h"
#include "StartupSplash.h"
#include "SumatraLog.h"

constexpr WCHAR kSplashClass[] = L"EduToolStartupSplash";
constexpr int kSplashWidth = 760;
constexpr int kSplashHeight = 420;
constexpr DWORD kSplashTickMs = 16;
constexpr DWORD kSplashFadeMs = 240;
constexpr DWORD kSplashCycleMs = 1400;

struct StartupSplash {
    HANDLE thread = nullptr;
    HANDLE ready = nullptr;
    HANDLE finish = nullptr;
    HANDLE stop = nullptr;
    HWND hwnd = nullptr;
    RECT bounds{};
    WorkspaceColors colors{};
    bool korean = false;
    bool animate = true;
    bool holding = false;
    ULONGLONG started = 0;
    Vec<HWND> frames;
};

static StartupSplash gSplash;

static Gdiplus::Color SplashColor(COLORREF color) {
    return Gdiplus::Color(255, GetRValue(color), GetGValue(color), GetBValue(color));
}

static void SplashRound(Gdiplus::Graphics& g, Gdiplus::RectF r, float radius, COLORREF fill, COLORREF edge) {
    float d = radius * 2;
    Gdiplus::GraphicsPath path;
    path.AddArc(r.X, r.Y, d, d, 180, 90);
    path.AddArc(r.GetRight() - d, r.Y, d, d, 270, 90);
    path.AddArc(r.GetRight() - d, r.GetBottom() - d, d, d, 0, 90);
    path.AddArc(r.X, r.GetBottom() - d, d, d, 90, 90);
    path.CloseFigure();
    Gdiplus::SolidBrush brush(SplashColor(fill));
    Gdiplus::Pen pen(SplashColor(edge));
    g.FillPath(&brush, &path);
    g.DrawPath(&pen, &path);
}

static void SplashText(Gdiplus::Graphics& g, const WCHAR* text, Gdiplus::RectF r, float size, COLORREF color,
                       int style = Gdiplus::FontStyleRegular) {
    Gdiplus::Font font(L"Malgun Gothic", size, style, Gdiplus::UnitPixel);
    Gdiplus::SolidBrush brush(SplashColor(color));
    Gdiplus::StringFormat format;
    format.SetAlignment(Gdiplus::StringAlignmentCenter);
    format.SetFormatFlags(Gdiplus::StringFormatFlagsNoWrap);
    g.DrawString(text, -1, &font, r, &format, &brush);
}

static void DrawSplash(HWND hwnd, HDC dc, StartupSplash* s) {
    RECT r{};
    GetClientRect(hwnd, &r);
    HDC mem = CreateCompatibleDC(dc);
    HBITMAP bitmap = CreateCompatibleBitmap(dc, r.right, r.bottom);
    HGDIOBJ old = SelectObject(mem, bitmap);
    {
        Gdiplus::Graphics g(mem);
        g.SetSmoothingMode(Gdiplus::SmoothingModeAntiAlias);
        g.SetTextRenderingHint(Gdiplus::TextRenderingHintAntiAliasGridFit);
        g.ScaleTransform((float)r.right / kSplashWidth, (float)r.bottom / kSplashHeight);
        auto c = s->colors;
        g.Clear(SplashColor(c.panel));
        SplashRound(g, {342, 62, 76, 76}, 19, c.accent, c.accent);
        Gdiplus::Pen paper(SplashColor(c.onAccent), 4);
        paper.SetLineJoin(Gdiplus::LineJoinRound);
        paper.SetStartCap(Gdiplus::LineCapRound);
        paper.SetEndCap(Gdiplus::LineCapRound);
        Gdiplus::PointF points[] = {{359, 94}, {377, 78}, {402, 82}, {384, 100}, {359, 96}};
        Gdiplus::SolidBrush sheet(SplashColor(c.onAccent));
        g.FillPolygon(&sheet, points, dimofi(points));
        for (int y : {106, 117}) {
            g.DrawLine(&paper, 360.f, (float)y, 383.f, (float)y + 3);
            g.DrawLine(&paper, 383.f, (float)y + 3, 401.f, (float)y - 14);
        }
        SplashText(g, L"edutool", {60, 148, 640, 76}, 56, c.text, Gdiplus::FontStyleBold);
        SplashText(g, s->korean ? L"PDF에서 나만의 문제지까지" : L"From PDF to your own worksheets", {60, 235, 640, 36},
                   24, c.text);
        SplashText(g, s->korean ? L"작업 공간을 준비하고 있습니다" : L"Preparing your workspace", {60, 344, 640, 30},
                   16, c.muted);

        constexpr float trackX = 160;
        constexpr float trackWidth = 440;
        constexpr float segment = 150;
        SplashRound(g, {trackX, 318, trackWidth, 5}, 2, c.soft, c.soft);
        float phase = s->animate ? (float)((GetTickCount64() - s->started) % kSplashCycleMs) / kSplashCycleMs : .5f;
        auto saved = g.Save();
        g.SetClip(Gdiplus::RectF(trackX, 317, trackWidth, 7));
        SplashRound(g, {trackX + phase * (trackWidth + segment) - segment, 318, segment, 5}, 2, c.accent, c.accent);
        g.Restore(saved);
    }
    BitBlt(dc, 0, 0, r.right, r.bottom, mem, 0, 0, SRCCOPY);
    SelectObject(mem, old);
    DeleteObject(bitmap);
    DeleteDC(mem);
}

static LRESULT CALLBACK SplashWndProc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp) {
    auto* s = (StartupSplash*)GetWindowLongPtrW(hwnd, GWLP_USERDATA);
    if (msg == WM_NCCREATE) {
        s = (StartupSplash*)((CREATESTRUCTW*)lp)->lpCreateParams;
        SetWindowLongPtrW(hwnd, GWLP_USERDATA, (LONG_PTR)s);
    }
    switch (msg) {
        case WM_MOUSEACTIVATE:
            return MA_NOACTIVATE;
        case WM_ERASEBKGND:
            return 1;
        case WM_PAINT: {
            PAINTSTRUCT ps{};
            HDC dc = BeginPaint(hwnd, &ps);
            DrawSplash(hwnd, dc, s);
            EndPaint(hwnd, &ps);
            return 0;
        }
        case WM_PRINTCLIENT:
            DrawSplash(hwnd, (HDC)wp, s);
            return 0;
        case WM_CLOSE:
            return 0;
    }
    return DefWindowProcW(hwnd, msg, wp, lp);
}

// A separate UI thread keeps the splash responsive during synchronous document loading.
static DWORD WINAPI SplashThread(void* data) {
    auto* s = (StartupSplash*)data;
    HINSTANCE instance = GetModuleHandleW(nullptr);
    WNDCLASSW wc{};
    wc.style = CS_DROPSHADOW;
    wc.lpfnWndProc = SplashWndProc;
    wc.hInstance = instance;
    wc.hCursor = LoadCursorW(nullptr, IDC_ARROW);
    wc.lpszClassName = kSplashClass;
    if (!RegisterClassW(&wc)) {
        SetEvent(s->ready);
        return 0;
    }
    RECT r = s->bounds;
    int width = r.right - r.left, height = r.bottom - r.top;
    HWND hwnd = CreateWindowExW(WS_EX_TOOLWINDOW | WS_EX_NOACTIVATE | WS_EX_LAYERED, kSplashClass, L"EduTool", WS_POPUP,
                                r.left, r.top, width, height, nullptr, nullptr, instance, s);
    if (hwnd) {
        int radius = MulDiv(32, width, kSplashWidth);
        HRGN region = CreateRoundRectRgn(0, 0, width + 1, height + 1, radius, radius);
        if (!SetWindowRgn(hwnd, region, FALSE)) {
            DeleteObject(region);
        }
        SetLayeredWindowAttributes(hwnd, 0, 255, LWA_ALPHA);
        s->started = GetTickCount64();
        ShowWindow(hwnd, SW_SHOWNOACTIVATE);
        UpdateWindow(hwnd);
    }
    s->hwnd = hwnd;
    SetEvent(s->ready);
    HANDLE events[] = {s->stop, s->finish};
    ULONGLONG fading = 0;
    while (hwnd && IsWindow(hwnd)) {
        DWORD result = MsgWaitForMultipleObjects(dimof(events), events, FALSE, kSplashTickMs, QS_ALLINPUT);
        if (result == WAIT_OBJECT_0 || result == WAIT_FAILED) {
            break;
        }
        if (result == WAIT_OBJECT_0 + 1) {
            ResetEvent(s->finish);
            if (!s->animate) {
                break;
            }
            fading = GetTickCount64();
        }
        if (fading) {
            float t = (float)(GetTickCount64() - fading) / kSplashFadeMs;
            if (t >= 1) {
                break;
            }
            BYTE alpha = (BYTE)(255 * (1 - t * t * (3 - 2 * t)));
            SetLayeredWindowAttributes(hwnd, 0, alpha, LWA_ALPHA);
        }
        if (s->animate) {
            InvalidateRect(hwnd, nullptr, FALSE);
        }
        MSG msg{};
        while (PeekMessageW(&msg, nullptr, 0, 0, PM_REMOVE)) {
            TranslateMessage(&msg);
            DispatchMessageW(&msg);
        }
    }
    if (hwnd) {
        DestroyWindow(hwnd);
    }
    UnregisterClassW(kSplashClass, instance);
    return 0;
}

void StartStartupSplash(Rect preferredWindow, Str language) {
    auto& s = gSplash;
    POINT pt{};
    GetCursorPos(&pt);
    if (!preferredWindow.IsEmpty()) {
        pt = {preferredWindow.x + preferredWindow.dx / 2, preferredWindow.y + preferredWindow.dy / 2};
    }
    MONITORINFO mi{sizeof(mi)};
    if (!GetMonitorInfoW(MonitorFromPoint(pt, MONITOR_DEFAULTTONEAREST), &mi)) {
        return;
    }
    RECT work = mi.rcWork;
    int dpi = DpiGetForPoint((work.left + work.right) / 2, (work.top + work.bottom) / 2);
    int width = MulDiv(kSplashWidth, dpi, 96);
    int availableWidth = work.right - work.left - 32;
    int availableHeight = work.bottom - work.top - 32;
    width = std::min(width, std::min(availableWidth, availableHeight * kSplashWidth / kSplashHeight));
    if (width <= 0) {
        return;
    }
    int height = MulDiv(width, kSplashHeight, kSplashWidth);
    int x = work.left + (work.right - work.left - width) / 2;
    int y = work.top + (work.bottom - work.top - height) / 2;
    s.bounds = {x, y, x + width, y + height};
    s.colors = ThemeWorkspaceColors();
    if (ThemeUsesHighContrastColors()) {
        s.colors.soft = s.colors.panel;
    }
    s.korean = str::Eq(language, StrL("kr"));
    BOOL animations = TRUE;
    SystemParametersInfoW(SPI_GETCLIENTAREAANIMATION, 0, &animations, 0);
    s.animate = animations != FALSE;
    s.ready = CreateEventW(nullptr, TRUE, FALSE, nullptr);
    s.finish = CreateEventW(nullptr, TRUE, FALSE, nullptr);
    s.stop = CreateEventW(nullptr, TRUE, FALSE, nullptr);
    if (s.ready && s.finish && s.stop) {
        s.thread = CreateThread(nullptr, 0, SplashThread, &s, 0, nullptr);
    }
    if (!s.thread || WaitForSingleObject(s.ready, 1500) != WAIT_OBJECT_0 || !s.hwnd) {
        StopStartupSplash();
        return;
    }
    s.holding = true;
    logf("StartupSplash: shown rect=%d,%d,%d,%d dpi=%d animate=%d\n", x, y, width, height, dpi, (int)s.animate);
}

// Keep normal startup layout/maximize behavior while hiding unfinished frames.
void PrepareStartupFrame(HWND hwnd) {
    if (!gSplash.holding) {
        return;
    }
    LONG_PTR style = GetWindowLongPtrW(hwnd, GWL_EXSTYLE);
    if (style & WS_EX_LAYERED) {
        return;
    }
    SetWindowLongPtrW(hwnd, GWL_EXSTYLE, style | WS_EX_LAYERED);
    if (!SetLayeredWindowAttributes(hwnd, 0, 0, LWA_ALPHA)) {
        SetWindowLongPtrW(hwnd, GWL_EXSTYLE, style);
        return;
    }
    VecAppend(gSplash.frames, hwnd);
}

void FinishStartupSplash() {
    auto& s = gSplash;
    if (!s.holding) {
        return;
    }
    s.holding = false;
    SetWindowPos(s.hwnd, HWND_TOP, 0, 0, 0, 0, SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE);
    for (HWND hwnd : s.frames) {
        if (!IsWindow(hwnd)) {
            continue;
        }
        LONG_PTR style = GetWindowLongPtrW(hwnd, GWL_EXSTYLE);
        SetWindowLongPtrW(hwnd, GWL_EXSTYLE, style & ~WS_EX_LAYERED);
        RedrawWindow(hwnd, nullptr, nullptr, RDW_INVALIDATE | RDW_FRAME | RDW_ALLCHILDREN | RDW_UPDATENOW);
    }
    VecReset(s.frames);
    logf("StartupSplash: ready, fading\n");
    SetEvent(s.finish);
}

void StopStartupSplash() {
    auto& s = gSplash;
    FinishStartupSplash();
    if (s.thread) {
        SetEvent(s.stop);
        WaitForSingleObject(s.thread, INFINITE);
        CloseHandle(s.thread);
        s.thread = nullptr;
    }
    for (HANDLE handle : {s.ready, s.finish, s.stop}) {
        if (handle) {
            CloseHandle(handle);
        }
    }
    s.ready = s.finish = s.stop = nullptr;
    s.hwnd = nullptr;
}
