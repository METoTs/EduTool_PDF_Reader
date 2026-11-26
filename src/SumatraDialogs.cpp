/* Copyright 2022 the SumatraPDF project authors (see AUTHORS file).
   License: GPLv3 */

#include "base/Base.h"
#include "base/AutoWin.h"
#include "base/Win.h"
#include "gui/Dpi.h"

#include "Settings.h"
#include "AppSettings.h"

#include "SumatraPDF.h"
#include "resource.h"
#include "Translations.h"
#include "Theme.h"
#include "DarkMode.h"
#include "PdfTools.h"
#include "PageInk.h"
#include "SumatraDialogs.h"

enum class BoardGrip {
    None,
    Move,
    TopLeft,
    TopRight,
    BottomLeft,
    BottomRight
};

static constexpr BoardGrip kBoardCorners[] = {BoardGrip::TopLeft, BoardGrip::TopRight, BoardGrip::BottomLeft,
                                              BoardGrip::BottomRight};
static constexpr int kBoardPickerWidth = 148;
static constexpr int kBoardToolWidth = 64;
static constexpr const WCHAR* kInkColorLabels[] = {L"색상 · 빨강", L"색상 · 파랑", L"색상 · 초록",
                                                   L"색상 · 노랑", L"색상 · 검정", L"색상 · 흰색"};
static constexpr const WCHAR* kInkWidthLabels[] = {L"굵기 · 가늘게", L"굵기 · 보통", L"굵기 · 굵게"};
static_assert(dimof(kInkColorLabels) == dimof(InkStyle::colors));
static_assert(dimof(kInkWidthLabels) == dimof(InkStyle::widths));

Color BoardState::BackgroundColor() const {
    return background == BoardBackground::White ? RGB(255, 255, 255) : RGB(9, 59, 34);
}

struct CaptureBoard {
    Gdiplus::Bitmap* image;
    BoardState page;
    PageInk& ink;
    int tool;
    int index, count;
    bool writing = false;
    Vec<InkPoint> before{};
    DoubleBuffer* buffer = nullptr;
    BoardGrip grip = BoardGrip::None;
    Point down;
    Rect original;
    RECT hint{};
};

static bool LeftGrip(BoardGrip grip) {
    return grip == BoardGrip::TopLeft || grip == BoardGrip::BottomLeft;
}

static bool TopGrip(BoardGrip grip) {
    return grip == BoardGrip::TopLeft || grip == BoardGrip::TopRight;
}

static Rect GripRect(Rect picture, BoardGrip grip) {
    int r = DpiScale(6);
    int x = LeftGrip(grip) ? picture.x : picture.Right();
    int y = TopGrip(grip) ? picture.y : picture.Bottom();
    return {x - r, y - r, 2 * r, 2 * r};
}

static BoardGrip HitBoard(Rect picture, Point pt) {
    if (picture.IsEmpty()) return BoardGrip::None;
    for (BoardGrip grip : kBoardCorners) {
        if (GripRect(picture, grip).Contains(pt)) {
            return grip;
        }
    }
    return picture.Contains(pt) ? BoardGrip::Move : BoardGrip::None;
}

Rect CaptureBoardLimits(Size screen) {
    int margin = DpiScale(14);
    return {margin, margin, std::max(1, screen.dx - 2 * margin), std::max(1, screen.dy - margin - DpiScale(42))};
}

static Rect InitialPicture(const CaptureBoard& board, Rect limits) {
    float fit =
        0.70f * std::min((float)limits.dx / board.image->GetWidth(), (float)limits.dy / board.image->GetHeight());
    int w = std::max(1, (int)roundf(board.image->GetWidth() * fit)),
        h = std::max(1, (int)roundf(board.image->GetHeight() * fit));
    return {limits.x + (limits.dx - w) / 2, limits.y + (limits.dy - h) / 2, w, h};
}

static void UpdateBoardScale(HWND hwnd, const CaptureBoard& board) {
    if (!board.image || board.page.limits.IsEmpty()) return;
    int percent = (int)roundf(100.f * board.page.picture.dx / InitialPicture(board, board.page.limits).dx);
    SetDlgItemTextW(hwnd, IDC_BOARD_SCALE, ToWStrTemp(fmt("%d%%", percent)).s);
}

static void ScaleBoard(HWND hwnd, CaptureBoard& board, int action) {
    if (!board.image) return;
    Rect area = board.page.limits, r = board.page.picture;
    Rect base = InitialPicture(board, area);
    if (action == IDC_BOARD_RESET)
        board.page.picture = base;
    else {
        float maxScale = std::min((float)area.dx / base.dx, (float)area.dy / base.dy);
        float scale = limitValue((float)r.dx / base.dx + (action == IDC_BOARD_LARGER ? 0.1f : -0.1f),
                                 std::min(0.1f, maxScale), maxScale);
        int w = std::max(1, (int)roundf(base.dx * scale)), h = std::max(1, (int)roundf(base.dy * scale));
        board.page.picture = {limitValue(r.x + (r.dx - w) / 2, area.x, area.Right() - w),
                              limitValue(r.y + (r.dy - h) / 2, area.y, area.Bottom() - h), w, h};
    }
    UpdateBoardScale(hwnd, board);
    InvalidateRect(hwnd, nullptr, FALSE);
}

static void LayoutCaptureBoard(HWND hwnd, CaptureBoard& board) {
    Rect client = HwndClientRect(hwnd);
    Rect limits = CaptureBoardLimits(client.Size());
    if (board.buffer && limits == board.page.limits) return;
    delete board.buffer;
    board.buffer = new DoubleBuffer(hwnd, client);
    int toolWidth = std::min(DpiScale(kBoardToolWidth), limits.dx / 21);
    int width = std::min(DpiScale(kBoardPickerWidth), 3 * toolWidth);
    int yTools = limits.Bottom() + DpiScale(5);
    int xTools = limits.x;
    for (int id : {IDC_BOARD_PREV, IDC_BOARD_PAGE, IDC_BOARD_NEXT}) {
        int w = id == IDC_BOARD_PAGE ? 2 * toolWidth : toolWidth;
        MoveWindow(GetDlgItem(hwnd, id), xTools, yTools, w, DpiScale(29), TRUE);
        xTools += w;
    }
    for (int id = IDC_BOARD_MOVE; id <= IDC_BOARD_ERASER; id++) {
        MoveWindow(GetDlgItem(hwnd, id), xTools, yTools, toolWidth, DpiScale(29), TRUE);
        xTools += toolWidth;
    }
    for (int id : {IDC_BOARD_PEN_COLOR, IDC_BOARD_PEN_WIDTH}) {
        MoveWindow(GetDlgItem(hwnd, id), xTools, yTools, 2 * toolWidth, DpiScale(170), TRUE);
        xTools += 2 * toolWidth;
    }
    for (int id : {IDC_BOARD_UNDO, IDC_BOARD_REDO}) {
        MoveWindow(GetDlgItem(hwnd, id), xTools, yTools, toolWidth, DpiScale(29), TRUE);
        xTools += toolWidth;
    }
    for (int id : {IDC_BOARD_SMALLER, IDC_BOARD_SCALE, IDC_BOARD_LARGER, IDC_BOARD_RESET}) {
        HWND control = GetDlgItem(hwnd, id);
        ShowWindow(control, board.image ? SW_SHOWNA : SW_HIDE);
        if (!board.image) continue;
        int w = id == IDC_BOARD_RESET ? toolWidth * 3 / 2 : id == IDC_BOARD_SCALE ? toolWidth : toolWidth / 2;
        MoveWindow(control, xTools, yTools, w, DpiScale(29), TRUE);
        xTools += w;
    }
    UpdateBoardScale(hwnd, board);
    MoveWindow(GetDlgItem(hwnd, IDC_BOARD_BACKGROUND), limits.Right() - width, yTools, width, DpiScale(100), TRUE);
    board.hint = {xTools + DpiScale(4), limits.Bottom(), limits.Right() - width - DpiScale(6), client.dy};
    if (limits == board.page.limits) {
        return;
    }
    if (GetCapture() == hwnd) ReleaseCapture();
    if (!board.image) {
        board.page.limits = limits;
        return;
    }
    // Keep relative placement when the projector resolution changes.
    Rect old = board.page.limits;
    Rect r = board.page.picture;
    float x = old.dx > r.dx ? (float)(r.x - old.x) / (old.dx - r.dx) : 0.5f;
    float y = old.dy > r.dy ? (float)(r.y - old.y) / (old.dy - r.dy) : 0.5f;
    float fraction = old.IsEmpty() ? 0.70f : std::max((float)r.dx / old.dx, (float)r.dy / old.dy);
    float scale =
        fraction * std::min((float)limits.dx / board.image->GetWidth(), (float)limits.dy / board.image->GetHeight());
    int w = std::max(1, (int)roundf(board.image->GetWidth() * scale));
    int h = std::max(1, (int)roundf(board.image->GetHeight() * scale));
    board.page.picture = {limits.x + (int)roundf((limits.dx - w) * x), limits.y + (int)roundf((limits.dy - h) * y), w,
                          h};
    board.page.limits = limits;
    if (old.IsEmpty()) board.page.picture = InitialPicture(board, limits);
    UpdateBoardScale(hwnd, board);
}

static void DragBoardPicture(CaptureBoard& board, Point pt) {
    Rect r = board.original;
    Rect bounds = board.page.limits;
    int dx = pt.x - board.down.x;
    int dy = pt.y - board.down.y;
    if (board.grip == BoardGrip::Move) {
        r.x = limitValue(r.x + dx, bounds.x, bounds.Right() - r.dx);
        r.y = limitValue(r.y + dy, bounds.y, bounds.Bottom() - r.dy);
    } else {
        // Scale along the diagonal and keep the opposite corner fixed.
        bool left = LeftGrip(board.grip), top = TopGrip(board.grip);
        int ax = left ? r.Right() : r.x, ay = top ? r.Bottom() : r.y;
        float w = (float)r.dx, h = (float)r.dy;
        float factor = 1.f + ((left ? -dx : dx) * w + (top ? -dy : dy) * h) / (w * w + h * h);
        float maxScale = std::min((left ? ax - bounds.x : bounds.Right() - ax) / w,
                                  (top ? ay - bounds.y : bounds.Bottom() - ay) / h);
        float minScale = std::min(1.f, DpiScale(20) / std::min(w, h));
        factor = limitValue(factor, minScale, maxScale);
        r.dx = std::max(1, (int)roundf(w * factor));
        r.dy = std::max(1, (int)roundf(h * factor));
        r.x = left ? ax - r.dx : ax;
        r.y = top ? ay - r.dy : ay;
    }
    board.page.picture = r;
}

static void DrawBoardPicture(HDC dc, const CaptureBoard& board) {
    if (!board.image) return;
    Rect r = board.page.picture;
    {
        Gdiplus::Graphics g(dc);
        g.SetInterpolationMode(Gdiplus::InterpolationModeBilinear);
        g.DrawImage(board.image, Gdiplus::Rect(r.x, r.y, r.dx, r.dy), 0, 0, board.image->GetWidth(),
                    board.image->GetHeight(), Gdiplus::UnitPixel);
    }
    if (board.tool != IDC_BOARD_MOVE) return;
    for (BoardGrip grip : kBoardCorners) {
        Rect handle = GripRect(r, grip);
        HdcFillRect(dc, handle, GetStockBrush(BLACK_BRUSH));
        handle.Inflate(-1, -1);
        HdcFillRect(dc, handle, GetStockBrush(WHITE_BRUSH));
    }
}

void DrawBoardInk(HDC dc, Rect bounds, const PageInk& ink) {
    if (!len(ink.points)) return;
    using namespace Gdiplus;
    Graphics g(dc);
    g.SetClip(Gdiplus::Rect(bounds.x, bounds.y, bounds.dx, bounds.dy));
    g.TranslateTransform((float)bounds.x, (float)bounds.y);
    g.SetSmoothingMode(SmoothingModeAntiAlias);
    g.SetPixelOffsetMode(PixelOffsetModeHalf);
    ::SizeF size{(float)bounds.dx, (float)bounds.dy};
    Vec<Gdiplus::PointF> line;
    for (int start = 0; start < len(ink.points);) {
        int end = ink.StrokeEnd(start);
        InkStyle style = ink.points[start].style;
        float width = style.Width(size);
        Gdiplus::Color color;
        color.SetFromCOLORREF(style.PenColor());
        // GDI+ rounds subpixel pens up to one pixel. Preserve their coverage at thumbnail scale.
        if (width < 1.f) {
            float coverage = end == start + 1 ? width * width : width;
            color = Gdiplus::Color((BYTE)roundf(255 * coverage), color.GetR(), color.GetG(), color.GetB());
            width = 1.f;
        }
        if (end == start + 1) {
            ::PointF p = ink.At(start, size);
            SolidBrush brush(color);
            g.FillEllipse(&brush, p.x - width / 2, p.y - width / 2, width, width);
        } else {
            VecClear(line);
            for (int i = start; i < end; i++) {
                ::PointF p = ink.At(i, size);
                VecAppend(line, {p.x, p.y});
            }
            Pen pen(color, width);
            pen.SetLineCap(LineCapRound, LineCapRound, DashCapRound);
            pen.SetLineJoin(LineJoinRound);
            g.DrawLines(&pen, line.els, len(line));
        }
        start = end;
    }
}

// Sample long mouse moves so rubbing across a line removes just the touched part.
static void WriteBoardInk(CaptureBoard& board, Point pt) {
    Rect r = board.page.limits;
    SizeF size{(float)r.dx, (float)r.dy};
    Vec<InkPoint>& points = board.ink.points;
    Point a{board.down.x - r.x, board.down.y - r.y};
    float dx = (float)(pt.x - board.down.x), dy = (float)(pt.y - board.down.y);
    float lengthSq = dx * dx + dy * dy;
    if (board.tool == IDC_BOARD_PEN) {
        // Each sample keeps its stroke's style when the eraser splits a line.
        InkStyle style = board.writing && len(points) ? points[len(points) - 1].style : board.ink.pen;
        if (!board.writing) {
            VecAppend(points, {{a.x / size.dx, a.y / size.dy}, true, style});
        }
        float spacing = std::max(1.f, style.Width(size) / 2);
        int count = (int)ceilf(sqrtf(lengthSq) / spacing);
        for (int i = 1; i <= count; i++) {
            float t = (float)i / count;
            VecAppend(points, {{(a.x + dx * t) / size.dx, (a.y + dy * t) / size.dy}, false, style});
        }
    } else {
        float radius = (float)DpiScale(13);
        int kept = 0;
        bool start = true;
        for (int i = 0; i < len(points); i++) {
            PointF p = board.ink.At(i, size);
            float x = p.x - a.x, y = p.y - a.y;
            float t = lengthSq ? limitValue((x * dx + y * dy) / lengthSq, 0.f, 1.f) : 0.f;
            x -= t * dx;
            y -= t * dy;
            if (x * x + y * y <= radius * radius) {
                start = true;
                continue;
            }
            InkPoint point = points[i];
            point.startsStroke |= start;
            points[kept++] = point;
            start = false;
        }
        VecResize(points, kept);
    }
    board.down = pt;
}

static void PaintCaptureBoard(HWND hwnd, CaptureBoard& board, HDC dest) {
    LayoutCaptureBoard(hwnd, board);
    HDC dc = board.buffer->GetDC();
    Rect client = HwndClientRect(hwnd);
    HdcFillRect(dc, client, board.page.BackgroundColor());
    DrawBoardPicture(dc, board);
    DrawBoardInk(dc, board.page.limits, board.ink);
    SetBkMode(dc, TRANSPARENT);
    SetTextColor(dc, board.page.background == BoardBackground::White ? RGB(32, 32, 32) : RGB(240, 245, 240));
    HGDIOBJ old = SelectObject(dc, GetStockObject(DEFAULT_GUI_FONT));
    const WCHAR* help = board.tool == IDC_BOARD_PEN ? L"드래그해 필기  ·  Esc로 돌아가기"
                        : board.tool == IDC_BOARD_ERASER
                            ? L"필기 위를 드래그해 지우기  ·  Esc로 돌아가기"
                            : L"문제를 드래그해 이동  ·  모서리를 드래그해 크기 조절  ·  Esc로 돌아가기";
    if (board.hint.left < board.hint.right)
        DrawTextW(dc, help, -1, &board.hint, DT_CENTER | DT_VCENTER | DT_SINGLELINE | DT_NOPREFIX | DT_END_ELLIPSIS);
    SelectObject(dc, old);
    board.buffer->Flush(dest);
}

static void UpdateHistoryTools(HWND hwnd, const PageInk& ink) {
    EnableWindow(GetDlgItem(hwnd, IDC_BOARD_UNDO), ink.cursor > 0);
    EnableWindow(GetDlgItem(hwnd, IDC_BOARD_REDO), ink.cursor < ink.used);
}

static int BoardShortcut(WPARAM key) {
    if (GetKeyState(VK_CONTROL) >= 0) return 0;
    return key == 'Z' ? IDC_BOARD_UNDO : key == 'Y' ? IDC_BOARD_REDO : 0;
}

static LRESULT CALLBACK BoardKeyProc(HWND child, UINT msg, WPARAM wp, LPARAM lp, UINT_PTR, DWORD_PTR) {
    if (msg == WM_KEYDOWN && BoardShortcut(wp)) {
        SendMessageW(GetParent(child), WM_COMMAND, BoardShortcut(wp), 0);
        return 0;
    }
    return DefSubclassProc(child, msg, wp, lp);
}

static INT_PTR CALLBACK CaptureBoardProc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp) {
    DpiScope dpi(hwnd);
    if (msg == WM_INITDIALOG) {
        SetWindowLongPtrW(hwnd, DWLP_USER, lp);
        SetWindowTextW(hwnd, L"발표 칠판");
    }
    auto* board = (CaptureBoard*)GetWindowLongPtrW(hwnd, DWLP_USER);
    if (!board) {
        return FALSE;
    }
    Point pt{GET_X_LPARAM(lp), GET_Y_LPARAM(lp)};
    switch (msg) {
        case WM_INITDIALOG: {
            SetDlgItemTextW(hwnd, IDC_BOARD_PAGE, ToWStrTemp(fmt("캡처 %d/%d", board->index + 1, board->count)).s);
            EnableWindow(GetDlgItem(hwnd, IDC_BOARD_PREV), board->index > 0);
            EnableWindow(GetDlgItem(hwnd, IDC_BOARD_NEXT), board->index + 1 < board->count);
            CheckRadioButton(hwnd, IDC_BOARD_MOVE, IDC_BOARD_ERASER, board->tool);
            EnableWindow(GetDlgItem(hwnd, IDC_BOARD_MOVE), board->image != nullptr);
            UpdateHistoryTools(hwnd, board->ink);
            for (HWND child = GetWindow(hwnd, GW_CHILD); child; child = GetWindow(child, GW_HWNDNEXT))
                SetWindowSubclass(child, BoardKeyProc, 1, 0);
            HWND color = GetDlgItem(hwnd, IDC_BOARD_PEN_COLOR);
            for (auto label : kInkColorLabels) ComboBox_AddString(color, label);
            ComboBox_SetCurSel(color, board->ink.pen.colorIndex);
            HWND width = GetDlgItem(hwnd, IDC_BOARD_PEN_WIDTH);
            for (auto label : kInkWidthLabels) ComboBox_AddString(width, label);
            ComboBox_SetCurSel(width, board->ink.pen.widthIndex);
            HWND picker = GetDlgItem(hwnd, IDC_BOARD_BACKGROUND);
            ComboBox_AddString(picker, L"배경 · 청칠판");
            ComboBox_AddString(picker, L"배경 · 화이트보드");
            ComboBox_SetCurSel(picker, (int)board->page.background);
            [[fallthrough]];
        }
        case WM_DISPLAYCHANGE:
        case WM_DPICHANGED: {
            Rect monitor = HwndGetFullscreenRect(GetWindow(hwnd, GW_OWNER));
            SetWindowPos(hwnd, HWND_TOP, monitor.x, monitor.y, monitor.dx, monitor.dy, SWP_NOACTIVATE);
            if (msg == WM_INITDIALOG) {
                SetFocus(hwnd);
                return FALSE;
            }
            return TRUE;
        }
        case WM_SIZE:
            LayoutCaptureBoard(hwnd, *board);
            InvalidateRect(hwnd, nullptr, FALSE);
            return TRUE;
        case WM_ERASEBKGND:
            return TRUE;
        case WM_PAINT: {
            PAINTSTRUCT ps;
            HDC dc = BeginPaint(hwnd, &ps);
            PaintCaptureBoard(hwnd, *board, dc);
            EndPaint(hwnd, &ps);
            return TRUE;
        }
        case WM_PRINTCLIENT:
            PaintCaptureBoard(hwnd, *board, (HDC)wp);
            return TRUE;
        case WM_SETCURSOR: {
            if ((HWND)wp != hwnd) return FALSE;
            if (board->tool != IDC_BOARD_MOVE && board->page.limits.Contains(HwndGetCursorPos(hwnd))) {
                SetCursorCached(IDC_CROSS);
                return TRUE;
            }
            BoardGrip grip =
                board->grip != BoardGrip::None ? board->grip : HitBoard(board->page.picture, HwndGetCursorPos(hwnd));
            LPWSTR cursor = grip == BoardGrip::None           ? IDC_ARROW
                            : grip == BoardGrip::Move         ? IDC_SIZEALL
                            : LeftGrip(grip) == TopGrip(grip) ? IDC_SIZENWSE
                                                              : IDC_SIZENESW;
            SetCursorCached(cursor);
            return TRUE;
        }
        case WM_LBUTTONDOWN:
            if (board->tool != IDC_BOARD_MOVE) {
                if (!board->page.limits.Contains(pt)) return TRUE;
                SetFocus(hwnd);
                board->before = board->ink.points;
                board->down = pt;
                WriteBoardInk(*board, pt);
                board->writing = true;
                SetCapture(hwnd);
                InvalidateRect(hwnd, nullptr, FALSE);
                return TRUE;
            }
            board->grip = HitBoard(board->page.picture, pt);
            if (board->grip != BoardGrip::None) {
                board->down = pt;
                board->original = board->page.picture;
                SetCapture(hwnd);
            }
            return TRUE;
        case WM_MOUSEMOVE:
        case WM_LBUTTONUP:
            if (!board->writing && board->grip == BoardGrip::None) return TRUE;
            if (msg == WM_MOUSEMOVE && !(wp & MK_LBUTTON)) return TRUE;
            if (board->writing) {
                WriteBoardInk(*board, pt);
            } else {
                DragBoardPicture(*board, pt);
                UpdateBoardScale(hwnd, *board);
            }
            InvalidateRect(hwnd, nullptr, FALSE);
            if (msg == WM_LBUTTONUP) ReleaseCapture();
            return TRUE;
        case WM_CAPTURECHANGED:
            if (board->writing && len(board->ink.points) != len(board->before)) {
                board->ink.Remember(board->before);
                UpdateHistoryTools(hwnd, board->ink);
            }
            VecReset(board->before);
            board->writing = false;
            board->grip = BoardGrip::None;
            return TRUE;
        case WM_KEYDOWN:
            if (!BoardShortcut(wp)) return FALSE;
            SendMessageW(hwnd, WM_COMMAND, BoardShortcut(wp), 0);
            return TRUE;
        case WM_COMMAND:
            if (LOWORD(wp) == IDC_BOARD_RESET || LOWORD(wp) == IDC_BOARD_LARGER || LOWORD(wp) == IDC_BOARD_SMALLER) {
                ScaleBoard(hwnd, *board, LOWORD(wp));
                return TRUE;
            }
            if (LOWORD(wp) == IDC_BOARD_UNDO || LOWORD(wp) == IDC_BOARD_REDO) {
                if (GetCapture() == hwnd) ReleaseCapture();
                if (LOWORD(wp) == IDC_BOARD_UNDO)
                    board->ink.Undo();
                else
                    board->ink.Redo();
                UpdateHistoryTools(hwnd, board->ink);
                InvalidateRect(hwnd, nullptr, FALSE);
                return TRUE;
            }
            if ((LOWORD(wp) == IDC_BOARD_PREV && board->index > 0) ||
                (LOWORD(wp) == IDC_BOARD_NEXT && board->index + 1 < board->count)) {
                if (GetCapture() == hwnd) ReleaseCapture();
                EndDialog(hwnd, LOWORD(wp));
                return TRUE;
            }
            if (LOWORD(wp) >= IDC_BOARD_MOVE && LOWORD(wp) <= IDC_BOARD_ERASER && HIWORD(wp) == BN_CLICKED) {
                if (GetCapture() == hwnd) ReleaseCapture();
                board->tool = LOWORD(wp);
                InvalidateRect(hwnd, nullptr, FALSE);
                return TRUE;
            }
            if (LOWORD(wp) == IDC_BOARD_BACKGROUND || LOWORD(wp) == IDC_BOARD_PEN_COLOR ||
                LOWORD(wp) == IDC_BOARD_PEN_WIDTH) {
                HWND picker = (HWND)lp;
                int event = HIWORD(wp);
                if (event == CBN_SELENDOK || (event == CBN_SELCHANGE && !ComboBox_GetDroppedState(picker))) {
                    int index = ComboBox_GetCurSel(picker);
                    if (index == CB_ERR) return TRUE;
                    if (LOWORD(wp) == IDC_BOARD_PEN_COLOR) {
                        board->ink.pen.colorIndex = (u8)index;
                    } else if (LOWORD(wp) == IDC_BOARD_PEN_WIDTH) {
                        board->ink.pen.widthIndex = (u8)index;
                    } else {
                        board->page.background = (BoardBackground)index;
                        InvalidateRect(hwnd, nullptr, FALSE);
                    }
                }
                return TRUE;
            }
            if (LOWORD(wp) != IDCANCEL) {
                return FALSE;
            }
            [[fallthrough]];
        case WM_CLOSE:
            if (GetCapture() == hwnd) ReleaseCapture();
            EndDialog(hwnd, IDCANCEL);
            return TRUE;
        case WM_DESTROY:
            delete board->buffer;
            board->buffer = nullptr;
            return TRUE;
    }
    return FALSE;
}

BoardExit ShowCaptureBoard(HWND owner, Gdiplus::Bitmap* image, BoardState& state, PageInk& ink, int index, int count) {
    CaptureBoard board{image, state, ink, image ? IDC_BOARD_MOVE : IDC_BOARD_PEN, index, count};
    INT_PTR result =
        DialogBoxParamW(nullptr, MAKEINTRESOURCEW(IDD_CAPTURE_BOARD), owner, CaptureBoardProc, (LPARAM)&board);
    if (result == -1) {
        MessageBoxW(owner, L"칠판을 열지 못했습니다.", L"EduTool", MB_OK);
        return BoardExit::Failed;
    }
    state = board.page;
    return result == IDC_BOARD_PREV   ? BoardExit::Previous
           : result == IDC_BOARD_NEXT ? BoardExit::Next
                                      : BoardExit::Back;
}

struct CapturePagePicker {
    const WCHAR* title;
    const StrVec& labels;
    Vec<int>& pages;
};

static void UpdateCapturePages(HWND hwnd, CapturePagePicker& picker) {
    int total = len(picker.labels);
    bool range = IsDlgButtonChecked(hwnd, IDC_CAPTURE_RANGE) == BST_CHECKED;
    bool direct = IsDlgButtonChecked(hwnd, IDC_CAPTURE_PICK) == BST_CHECKED;
    HWND edit = GetDlgItem(hwnd, IDC_CAPTURE_SPEC);
    HWND items = GetDlgItem(hwnd, IDC_CAPTURE_ITEMS);
    EnableWindow(edit, range);
    EnableWindow(items, direct);
    VecClear(picker.pages);
    if (range) {
        Str spec = str::ReplaceTemp(HwndGetTextTemp(edit), StrL("~"), StrL("-"));
        if (!ParsePdfPageSelection(spec, total, picker.pages)) VecClear(picker.pages);
    } else {
        for (int i = 0; i < total; i++) {
            if (!direct || ListView_GetCheckState(items, i)) VecAppend(picker.pages, i + 1);
        }
    }
    int count = len(picker.pages);
    Str status = count   ? fmt("전체 %d페이지 중 %d페이지 저장", total, count)
                 : range ? fmt("1부터 %d 사이의 페이지 번호나 범위를 입력하세요.", total)
                         : StrL("저장할 페이지를 체크하세요.");
    SetDlgItemTextW(hwnd, IDC_CAPTURE_COUNT, ToWStrTemp(status).s);
    EnableWindow(GetDlgItem(hwnd, IDOK), count > 0);
}

static INT_PTR CALLBACK CapturePagesProc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp) {
    if (msg == WM_INITDIALOG) {
        auto* picker = (CapturePagePicker*)lp;
        SetWindowTextW(hwnd, picker->title);
        HWND items = GetDlgItem(hwnd, IDC_CAPTURE_ITEMS);
        ListView_SetExtendedListViewStyle(items, LVS_EX_CHECKBOXES | LVS_EX_FULLROWSELECT | LVS_EX_DOUBLEBUFFER);
        LVCOLUMNW col{LVCF_WIDTH};
        col.cx = HwndClientRect(items).dx - GetSystemMetrics(SM_CXVSCROLL);
        ListView_InsertColumn(items, 0, &col);
        for (int i = 0; i < len(picker->labels); i++) {
            LVITEMW row{LVIF_TEXT};
            row.iItem = i;
            row.pszText = ToWStrTemp(picker->labels[i]).s;
            ListView_InsertItem(items, &row);
        }
        CheckRadioButton(hwnd, IDC_CAPTURE_ALL, IDC_CAPTURE_PICK, IDC_CAPTURE_ALL);
        CheckRadioButton(hwnd, IDC_CAPTURE_COMBINED, IDC_CAPTURE_SEPARATE, IDC_CAPTURE_COMBINED);
        SetWindowLongPtrW(hwnd, DWLP_USER, lp);
        UpdateCapturePages(hwnd, *picker);
        HwndCenterDialog(hwnd, GetWindow(hwnd, GW_OWNER));
        return TRUE;
    }
    auto* picker = (CapturePagePicker*)GetWindowLongPtrW(hwnd, DWLP_USER);
    if (!picker) return FALSE;
    if (msg == WM_NOTIFY) {
        auto* change = (NMLISTVIEW*)lp;
        if (change->hdr.idFrom == IDC_CAPTURE_ITEMS && change->hdr.code == LVN_ITEMCHANGED &&
            ((change->uNewState ^ change->uOldState) & LVIS_STATEIMAGEMASK)) {
            UpdateCapturePages(hwnd, *picker);
        }
    } else if (msg == WM_COMMAND) {
        int id = LOWORD(wp);
        if ((id >= IDC_CAPTURE_ALL && id <= IDC_CAPTURE_PICK && HIWORD(wp) == BN_CLICKED) ||
            (id == IDC_CAPTURE_SPEC && HIWORD(wp) == EN_CHANGE)) {
            UpdateCapturePages(hwnd, *picker);
            return TRUE;
        }
        if (id == IDOK && len(picker->pages)) {
            EndDialog(hwnd, IsDlgButtonChecked(hwnd, IDC_CAPTURE_SEPARATE) == BST_CHECKED ? IDC_CAPTURE_SEPARATE
                                                                                          : IDC_CAPTURE_COMBINED);
            return TRUE;
        }
        if (id == IDCANCEL) {
            EndDialog(hwnd, IDCANCEL);
            return TRUE;
        }
    }
    return FALSE;
}

CapturePdfOutput ChooseCapturePages(HWND owner, const StrVec& labels, Vec<int>& pages, const WCHAR* title) {
    CapturePagePicker picker{title, labels, pages};
    INT_PTR result =
        DialogBoxParamW(nullptr, MAKEINTRESOURCEW(IDD_CAPTURE_PAGES), owner, CapturePagesProc, (LPARAM)&picker);
    if (result == IDC_CAPTURE_SEPARATE) return CapturePdfOutput::Separate;
    return result == IDC_CAPTURE_COMBINED ? CapturePdfOutput::Combined : CapturePdfOutput::Cancel;
}

TempStr ChooseCaptureFolder(HWND owner, const WCHAR* title) {
    AutoReleaseComPtr<IFileOpenDialog> dlg;
    if (FAILED(CoCreateInstance(CLSID_FileOpenDialog, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&dlg)))) return {};
    DWORD opts = 0;
    if (FAILED(dlg->GetOptions(&opts)) ||
        FAILED(dlg->SetOptions(opts | FOS_PICKFOLDERS | FOS_FORCEFILESYSTEM | FOS_PATHMUSTEXIST | FOS_NOCHANGEDIR)))
        return {};
    dlg->SetTitle(title);
    dlg->SetOkButtonLabel(L"이 폴더에 저장");
    if (FAILED(dlg->Show(owner))) return {};
    AutoReleaseComPtr<IShellItem> item;
    PWSTR path = nullptr;
    if (FAILED(dlg->GetResult(&item)) || FAILED(item->GetDisplayName(SIGDN_FILESYSPATH, &path))) return {};
    TempStr folder = ToUtf8Temp(WStr(path));
    CoTaskMemFree(path);
    return folder;
}

// http://msdn.microsoft.com/en-us/library/ms645398(v=VS.85).aspx
#pragma pack(push, 1)
struct DLGTEMPLATEEX {
    WORD dlgVer;    // 0x0001
    WORD signature; // 0xFFFF
    DWORD helpID;
    DWORD exStyle;
    DWORD style;
    WORD cDlgItems;
    short x, y, cx, cy;
    /*
    sz_Or_Ord menu;
    sz_Or_Ord windowClass;
    WCHAR     title[titleLen];
    WORD      pointsize;
    WORD      weight;
    BYTE      italic;
    BYTE      charset;
    WCHAR     typeface[stringLen];
    */
};
#pragma pack(pop)

// allocated in arena, or with malloc() if arena is nullptr
static DLGTEMPLATE* DupTemplate(int dlgId, Arena* arena = nullptr) {
    HRSRC dialogRC = FindResourceW(nullptr, MAKEINTRESOURCE(dlgId), RT_DIALOG);
    ReportIf(!dialogRC);
    HGLOBAL dlgTemplate = LoadResource(nullptr, dialogRC);
    ReportIf(!dlgTemplate);
    void* orig = LockResource(dlgTemplate);
    int size = (int)SizeofResource(nullptr, dialogRC);
    ReportIf(size <= 0);
    DLGTEMPLATE* ret = (DLGTEMPLATE*)MemDup(arena, orig, (size_t)size);
    UnlockResource(orig);
    return ret;
}

/*
Type: sz_Or_Ord

A variable-length array of 16-bit elements that identifies a menu resource for the dialog box. If the first element of
this array is 0x0000, the dialog box has no menu and the array has no other elements. If the first element is 0xFFFF,
the array has one additional element that specifies the ordinal value of a menu resource in an executable file. If the
first element has any other value, the system treats the array as a null-terminated Unicode string that specifies the
name of a menu resource in an executable file.
*/
static u8* SkipSzOrOrd(u8* d) {
    WORD* pw = (WORD*)d;
    WORD w = *pw++;
    if (w == 0x0000) {
        // no menu
    } else if (w == 0xffff) {
        // menu id followed by another WORD item
        pw++;
    } else {
        // anything else: zero-terminated WCHAR*
        WCHAR* s = (WCHAR*)pw;
        while (*s) {
            s++;
        }
        s++;
        pw = (WORD*)s;
    }
    return (u8*)pw;
}

static u8* SkipSz(u8* d) {
    WCHAR* s = (WCHAR*)d;
    while (*s) {
        s++;
    }
    s++;
    return (u8*)s;
}

static bool IsDlgTemplateEx(DLGTEMPLATE* tpl) {
    return tpl->style == MAKELONG(0x0001, 0xFFFF);
}

static bool HasDlgTemplateExFont(DLGTEMPLATEEX* tpl) {
    DWORD style = tpl->style & (DS_SETFONT | DS_FIXEDSYS);
    return style != 0;
}

// gets a dialog template from the resources and sets the RTL flag
// cf. http://www.ureader.com/msg/1484387.aspx
static void SetDlgTemplateRtl(DLGTEMPLATE* tpl) {
    if (IsDlgTemplateEx(tpl)) {
        ((DLGTEMPLATEEX*)tpl)->exStyle |= WS_EX_LAYOUTRTL;
    } else {
        tpl->dwExtendedStyle |= WS_EX_LAYOUTRTL;
    }
}

static int ToFontPointSize(int fontSize) {
    int res = (fontSize * 72) / 96;
    return res;
}

// https://stackoverflow.com/questions/14370238/can-i-dynamically-change-the-font-size-of-a-dialog-window-created-with-c-in-vi
// TODO: if changing font name would have do more complicated dance of replacing
// variable string in the middle of the struct
static void SetDlgTemplateExFont(DLGTEMPLATE* tmp, bool isRtl, int fontSize) {
    ReportIf(!IsDlgTemplateEx(tmp));
    if (isRtl) {
        SetDlgTemplateRtl(tmp);
    }
    DLGTEMPLATEEX* tpl = (DLGTEMPLATEEX*)tmp;
    ReportIf(!HasDlgTemplateExFont(tpl));
    u8* d = (u8*)tpl;
    d += sizeof(DLGTEMPLATEEX);
    // sz_Or_Ord menu
    d = SkipSzOrOrd(d);
    // sz_Or_Ord windowClass;
    d = SkipSzOrOrd(d);
    // WCHAR[] title
    d = SkipSz(d);
    // WCHAR pointSize;
    WORD* wd = (WORD*)d;
    fontSize = ToFontPointSize(fontSize);
    *wd = (WORD)fontSize;
}

static DLGTEMPLATE* GetRtLDlgTemplateTemp(int dlgId) {
    DLGTEMPLATE* tpl = DupTemplate(dlgId, GetTempArena());
    SetDlgTemplateRtl(tpl);
    return tpl;
}

// creates a dialog box that dynamically gets a right-to-left layout if needed
[[maybe_unused]] static INT_PTR CreateDialogBox(int dlgId, HWND parent, DLGPROC DlgProc, LPARAM data) {
    bool isRtl = IsUIRtl();
    bool isDefaultFont = IsAppFontSizeDefault();
    if (!isRtl && isDefaultFont) {
        return DialogBoxParam(nullptr, MAKEINTRESOURCE(dlgId), parent, DlgProc, data);
    }

    DLGTEMPLATE* tpl = DupTemplate(dlgId);
    int fntSize = GetAppFontSize();
    if (isDefaultFont) {
        SetDlgTemplateRtl(tpl);
    } else {
        SetDlgTemplateExFont(tpl, isRtl, fntSize);
    }

    INT_PTR res = DialogBoxIndirectParamW(nullptr, tpl, parent, DlgProc, data);
    free(tpl);
    return res;
}

#ifndef ID_APPLY_NOW
constexpr int ID_APPLY_NOW = 0x3021;
#endif

static INT_PTR CALLBACK Sheet_Print_Advanced_Proc(HWND hDlg, UINT msg, WPARAM wp, LPARAM lp) {
    Print_Advanced_Data* data;

    switch (msg) {
        //[ ACCESSKEY_GROUP Advanced Print Tab
        case WM_INITDIALOG:
            data = (Print_Advanced_Data*)((PROPSHEETPAGE*)lp)->lParam;
            SetWindowLongPtr(hDlg, GWLP_USERDATA, (LONG_PTR)data);
            DarkModeApplyToWindow(hDlg);
            HwndSetDlgItemText(hDlg, IDC_SECTION_PRINT_RANGE, Tr("Print range"));
            HwndSetDlgItemText(hDlg, IDC_PRINT_RANGE_ALL, Tr("&All selected pages"));
            HwndSetDlgItemText(hDlg, IDC_PRINT_RANGE_EVEN, Tr("&Even pages only"));
            HwndSetDlgItemText(hDlg, IDC_PRINT_RANGE_ODD, Tr("&Odd pages only"));
            HwndSetDlgItemText(hDlg, IDC_SECTION_PRINT_SCALE, Tr("Page scaling"));
            HwndSetDlgItemText(hDlg, IDC_PRINT_SCALE_SHRINK, Tr("&Shrink pages to printable area"));
            HwndSetDlgItemText(hDlg, IDC_PRINT_SCALE_FIT, Tr("&Fit pages to printable area"));
            HwndSetDlgItemText(hDlg, IDC_PRINT_SCALE_STRETCH, Tr("S&tretch pages to fill paper"));
            HwndSetDlgItemText(hDlg, IDC_PRINT_SCALE_NONE, Tr("A&ctual size (1:1)"));
            HwndSetDlgItemText(hDlg, IDC_PRINT_CENTER_HORIZONTALLY, Tr("Center page hori&zontally on the paper"));
            HwndSetDlgItemText(hDlg, IDC_PRINT_PAPER_SOURCE_BY_SIZE, Tr("Choose &paper source by document page size"));
            HwndSetDlgItemText(hDlg, IDC_PRINT_PER_PAGE_PAPER_SIZE,
                               Tr("Print each page at its &document page size (mixed sizes)"));
            HwndSetDlgItemText(hDlg, IDC_PRINT_ROTATE_LABEL, Tr("&Rotate printout:"));
            {
                HWND hwndCb = GetDlgItem(hDlg, IDC_PRINT_ROTATE);
                CbAddString(hwndCb, Tr("None"));
                CbAddString(hwndCb, StrL("90°"));
                CbAddString(hwndCb, StrL("180°"));
                CbAddString(hwndCb, StrL("270°"));
                int rotIdx = (data->extraRotation / 90) % 4;
                CbSetCurrentSelection(hwndCb, rotIdx);
            }
            HwndSetDlgItemText(hDlg, IDC_SECTION_PRINT_COMPATIBILITY, Tr("Compatibility"));

            {
                int rangeId = IDC_PRINT_RANGE_ALL;
                if (data->range == PrintRangeAdv::Even) {
                    rangeId = IDC_PRINT_RANGE_EVEN;
                } else if (data->range == PrintRangeAdv::Odd) {
                    rangeId = IDC_PRINT_RANGE_ODD;
                }
                CheckRadioButton(hDlg, IDC_PRINT_RANGE_ALL, IDC_PRINT_RANGE_ODD, rangeId);
            }
            {
                int scaleId = IDC_PRINT_SCALE_NONE;
                if (data->scale == PrintScaleAdv::Fit) {
                    scaleId = IDC_PRINT_SCALE_FIT;
                } else if (data->scale == PrintScaleAdv::Stretch) {
                    scaleId = IDC_PRINT_SCALE_STRETCH;
                } else if (data->scale == PrintScaleAdv::Shrink) {
                    scaleId = IDC_PRINT_SCALE_SHRINK;
                }
                CheckRadioButton(hDlg, IDC_PRINT_SCALE_SHRINK, IDC_PRINT_SCALE_STRETCH, scaleId);
            }

            CheckDlgButton(hDlg, IDC_PRINT_CENTER_HORIZONTALLY, data->centerHorizontally ? BST_CHECKED : BST_UNCHECKED);
            CheckDlgButton(hDlg, IDC_PRINT_PAPER_SOURCE_BY_SIZE,
                           data->paperSourceByPageSize ? BST_CHECKED : BST_UNCHECKED);
            CheckDlgButton(hDlg, IDC_PRINT_PER_PAGE_PAPER_SIZE, data->perPagePaperSize ? BST_CHECKED : BST_UNCHECKED);

            return FALSE;
            //] ACCESSKEY_GROUP Advanced Print Tab

        case WM_NOTIFY:
            if (((LPNMHDR)lp)->code == PSN_APPLY) {
                data = (Print_Advanced_Data*)GetWindowLongPtr(hDlg, GWLP_USERDATA);
                if (IsDlgButtonChecked(hDlg, IDC_PRINT_RANGE_EVEN)) {
                    data->range = PrintRangeAdv::Even;
                } else if (IsDlgButtonChecked(hDlg, IDC_PRINT_RANGE_ODD)) {
                    data->range = PrintRangeAdv::Odd;
                } else {
                    data->range = PrintRangeAdv::All;
                }
                if (IsDlgButtonChecked(hDlg, IDC_PRINT_SCALE_FIT)) {
                    data->scale = PrintScaleAdv::Fit;
                } else if (IsDlgButtonChecked(hDlg, IDC_PRINT_SCALE_STRETCH)) {
                    data->scale = PrintScaleAdv::Stretch;
                } else if (IsDlgButtonChecked(hDlg, IDC_PRINT_SCALE_SHRINK)) {
                    data->scale = PrintScaleAdv::Shrink;
                } else {
                    data->scale = PrintScaleAdv::None;
                }
                data->centerHorizontally = IsDlgButtonChecked(hDlg, IDC_PRINT_CENTER_HORIZONTALLY) != 0;
                data->paperSourceByPageSize = IsDlgButtonChecked(hDlg, IDC_PRINT_PAPER_SOURCE_BY_SIZE) != 0;
                data->perPagePaperSize = IsDlgButtonChecked(hDlg, IDC_PRINT_PER_PAGE_PAPER_SIZE) != 0;
                int rotIdx = (int)SendDlgItemMessage(hDlg, IDC_PRINT_ROTATE, CB_GETCURSEL, 0, 0);
                data->extraRotation = rotIdx > 0 ? rotIdx * 90 : 0;
                return TRUE;
            }
            break;

        case WM_COMMAND:
            switch (LOWORD(wp)) {
                case IDC_PRINT_RANGE_ALL:
                case IDC_PRINT_RANGE_EVEN:
                case IDC_PRINT_RANGE_ODD:
                case IDC_PRINT_SCALE_SHRINK:
                case IDC_PRINT_SCALE_FIT:
                case IDC_PRINT_SCALE_STRETCH:
                case IDC_PRINT_SCALE_NONE:
                case IDC_PRINT_CENTER_HORIZONTALLY:
                case IDC_PRINT_PAPER_SOURCE_BY_SIZE:
                case IDC_PRINT_PER_PAGE_PAPER_SIZE: {
                    HWND hApplyButton = GetDlgItem(GetParent(hDlg), ID_APPLY_NOW);
                    EnableWindow(hApplyButton, TRUE);
                } break;
                case IDC_PRINT_ROTATE:
                    if (HIWORD(wp) == CBN_SELCHANGE) {
                        EnableWindow(GetDlgItem(GetParent(hDlg), ID_APPLY_NOW), TRUE);
                    }
                    break;
            }
    }
    return FALSE;
}

// the RTL dialog template is allocated in the temp arena so the returned page
// must be used before the temp arena is reset (e.g. inside PrintDlgEx())
HPROPSHEETPAGE CreatePrintAdvancedPropSheet(Print_Advanced_Data* data) {
    PROPSHEETPAGE psp{};

    psp.dwSize = sizeof(PROPSHEETPAGE);
    psp.dwFlags = PSP_USETITLE | PSP_PREMATURE;
    psp.pszTemplate = MAKEINTRESOURCE(IDD_PROPSHEET_PRINT_ADVANCED);
    psp.pfnDlgProc = Sheet_Print_Advanced_Proc;
    psp.lParam = (LPARAM)data;
    auto s = Tr("Advanced");
    psp.pszTitle = CWStrTemp(s);

    if (IsUIRtl()) {
        psp.pResource = GetRtLDlgTemplateTemp(IDD_PROPSHEET_PRINT_ADVANCED);
        psp.dwFlags |= PSP_DLGINDIRECT;
    }

    return CreatePropertySheetPage(&psp);
}
