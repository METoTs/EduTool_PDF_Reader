/* Copyright 2026 the SumatraPDF project authors (see AUTHORS file).
   License: GPLv3 */

#include "base/Base.h"
#include "base/ByteReaderWriter.h"
#include "base/File.h"
#include "base/Pixmap.h"
#include "base/GdiPlusUtil.h"
#include "base/Win.h"
#include "base/GuessFileType.h"
#include "gui/Dpi.h"
#include "gui/UIModels.h"
#include "Settings.h"
#include "AppSettings.h"
#include "DisplayMode.h"
#include "DocController.h"
#include "EngineBase.h"
#include "EngineAll.h"
#include "DisplayModel.h"
#include "SumatraPDF.h"
#include "MainWindow.h"
#include "WindowTab.h"
#include "SumatraConfig.h"
#include "DocProperties.h"
#include "PdfCreator.h"
#include "ImageReader.h"
#include "PngOptimizer.h"
#include "Version.h"
#include "Commands.h"
#include "Theme.h"
#include "Toolbar.h"
#include "ProblemSheet.h"

constexpr float kPointsPerInch = 72.f;
constexpr float kMmPerInch = 25.4f;
constexpr float kSheetWidth = 210.f * kPointsPerInch / kMmPerInch;
constexpr float kSheetHeight = 297.f * kPointsPerInch / kMmPerInch;
constexpr float kSheetMargin = 18.f;
constexpr float kSheetGap = 12.f;
constexpr float kCaptureDpi = 200.f;
constexpr i64 kMaxCapturePixels = 24000000;
constexpr i64 kMaxSheetBytes = 256LL * 1024 * 1024;
constexpr int kMaxSheetPages = 200;
constexpr int kMinCaptureSize = 6;
constexpr int kSheetBottom = 62;
constexpr WCHAR kSheetClass[] = L"EduToolProblemSheet";
constexpr WCHAR kCaptureClass[] = L"EduToolProblemCapture";
constexpr WCHAR kWorkspaceClass[] = L"EduToolPaperWorkspace";
constexpr int kWorkspaceGap = 18;
constexpr int kWorkspaceRail = 58;
constexpr int kWorkspaceHeader = 138;
constexpr int kWorkspaceFooter = 36;
constexpr Str kSheetProjectMagic = StrL("EduToolSheet");
constexpr u32 kSheetProjectVersion = 1;
constexpr i64 kMaxProjectFileBytes = kMaxSheetBytes * 2;
constexpr int kProjectClipHeader = 24;
constexpr float kSheetCoordTolerance = 0.01f;

enum SheetButton {
    SheetReturn = 100,
    SheetSave,
    SheetVertical,
    SheetHorizontal,
    SheetSelectAll,
    SheetSmaller,
    SheetLarger,
    SheetDelete,
    SheetPrevious,
    SheetNext,
    SheetAddPage,
    SheetConfirm,
    SheetReposition,
    SheetProjectSave,
    SheetProjectOpen,
    SheetCapture,
    WorkspaceReader,
    WorkspaceStudio,
    WorkspaceOpen,
    WorkspaceMore,
    WorkspacePrevious,
    WorkspaceNext,
    WorkspaceZoomOut,
    WorkspaceZoomIn,
    WorkspaceFit,
    WorkspacePage,
};

enum class PlacementMode {
    Ready,
    Dragging,
    Confirm
};
enum class SheetAxis {
    Horizontal,
    Vertical
};

struct SheetClip {
    Gdiplus::Bitmap* bitmap = nullptr;
    RectF rect;
    int page = 0;
    bool selected = false;
    i64 bytes = 0;
    Gdiplus::Bitmap* preview = nullptr;
};

struct ProblemSheet {
    MainWindow* win = nullptr;
    HWND hwnd = nullptr;
    HWND workspace = nullptr;
    bool studio = false;
    bool workspaceActive = false;
    Rect sourceRect;
    Rect sheetRect;
    Rect documentRect;
    int paperTop = 142;
    HWND capture = nullptr;
    HWND confirm = nullptr;
    HWND reposition = nullptr;
    HFONT font = nullptr;
    HFONT titleFont = nullptr;
    int fontDpi = 0;
    Str fontName;
    HBITMAP backdrop = nullptr;
    HDC paintDC = nullptr;
    HBITMAP paintBitmap = nullptr;
    HGDIOBJ paintPrevious = nullptr;
    Size paintSize;
    WindowTab* sourceTab = nullptr;
    EngineBase* sourceEngine = nullptr;
    Rect canvasRect;
    Rect sourceViewport;
    Rect pageRect;
    Point start;
    Point end;
    int sourcePage = 0;
    int sourceRotation = 0;
    float sourceZoom = 0;
    bool capturing = false;
    Vec<SheetClip> clips;
    Vec<RectF> dragRects;
    PointF dragStart;
    int page = 0;
    int pages = 1;
    int pending = -1;
    int resizing = -1;
    PlacementMode mode = PlacementMode::Ready;
    bool dirty = false;
    i64 bytes = 0;
    Str projectPath;
};

static LRESULT CALLBACK SheetWndProc(HWND, UINT, WPARAM, LPARAM);
static LRESULT CALLBACK CaptureWndProc(HWND, UINT, WPARAM, LPARAM);
static void CloseCapture(ProblemSheet*);
static LRESULT CALLBACK WorkspaceWndProc(HWND, UINT, WPARAM, LPARAM);
static void LayoutWorkspace(ProblemSheet*);

struct WorkspaceColors {
    COLORREF background, panel, canvas, text, muted, edge, accent, soft;
};

static WorkspaceColors PaperColors() {
    if (ThemeUsesHighContrastColors()) {
        return {SysWindowBgColor(),   SysWindowBgColor(),   SysWindowBgColor(),    SysWindowTextColor(),
                SysWindowTextColor(), SysWindowTextColor(), SysHighlightBgColor(), SysHighlightBgColor()};
    }
    if (IsLightColor(ThemeWindowBackgroundColor())) {
        return {RGB(246, 247, 250), RGB(252, 252, 253), RGB(237, 240, 245), RGB(41, 44, 55),
                RGB(102, 109, 125), RGB(225, 228, 237), RGB(105, 88, 222),  RGB(238, 235, 254)};
    }
    return {RGB(21, 23, 30),    RGB(28, 30, 39), RGB(36, 40, 50),   RGB(235, 237, 245),
            RGB(167, 174, 192), RGB(48, 52, 64), RGB(105, 88, 222), RGB(48, 42, 74)};
}

Color PaperWorkspaceCanvasColor() {
    return PaperColors().canvas;
}

static Gdiplus::Color PaperColor(COLORREF color) {
    return Gdiplus::Color(255, GetRValue(color), GetGValue(color), GetBValue(color));
}

static void PaperRoundRect(HDC dc, Rect r, COLORREF fill, COLORREF edge, int radius) {
    if (r.IsEmpty()) {
        return;
    }
    Gdiplus::Graphics g(dc);
    g.SetSmoothingMode(Gdiplus::SmoothingModeAntiAlias);
    float d = (float)std::min(DpiScale(radius * 2), std::min(r.dx, r.dy));
    Gdiplus::GraphicsPath path;
    path.AddArc((float)r.x, (float)r.y, d, d, 180, 90);
    path.AddArc(r.Right() - d - 1, (float)r.y, d, d, 270, 90);
    path.AddArc(r.Right() - d - 1, r.Bottom() - d - 1, d, d, 0, 90);
    path.AddArc((float)r.x, r.Bottom() - d - 1, d, d, 90, 90);
    path.CloseFigure();
    Gdiplus::SolidBrush brush(PaperColor(fill));
    Gdiplus::Pen pen(PaperColor(edge));
    g.FillPath(&brush, &path);
    g.DrawPath(&pen, &path);
}

static void PaperText(HDC dc, HFONT font, Str text, Rect r, COLORREF color, UINT align = DT_LEFT) {
    HGDIOBJ old = SelectObject(dc, font);
    SetBkMode(dc, TRANSPARENT);
    SetTextColor(dc, color);
    RECT rect = ToRECT(r);
    DrawTextW(dc, ToWStrTemp(text).s, -1, &rect, align | DT_SINGLELINE | DT_VCENTER | DT_END_ELLIPSIS | DT_NOPREFIX);
    SelectObject(dc, old);
}

static void PaintPaperButton(ProblemSheet* s, DRAWITEMSTRUCT* item) {
    WorkspaceColors c = PaperColors();
    bool primary = item->CtlID == SheetSave || item->CtlID == SheetConfirm || item->CtlID == SheetCapture;
    bool selected = (item->CtlID == WorkspaceReader && !s->studio) || (item->CtlID == WorkspaceStudio && s->studio);
    bool hot = GetPropW(item->hwndItem, L"EduToolHot") != nullptr || (item->itemState & ODS_SELECTED);
    COLORREF fill = primary ? c.accent : selected || hot ? c.soft : c.panel;
    COLORREF text = primary ? RGB(255, 255, 255) : c.text;
    if (item->itemState & ODS_DISABLED) {
        fill = c.panel;
        text = c.muted;
    }
    Rect r = ToRect(item->rcItem);
    HdcFillRect(item->hDC, r, c.panel);
    PaperRoundRect(item->hDC, r, fill, fill, 8);
    WCHAR label[80];
    GetWindowTextW(item->hwndItem, label, dimof(label));
    PaperText(item->hDC, s->font, ToUtf8Temp(label), r, text, DT_CENTER);
    if (item->itemState & ODS_FOCUS) {
        RECT focus = item->rcItem;
        InflateRect(&focus, -3, -3);
        DrawFocusRect(item->hDC, &focus);
    }
}

static LRESULT CALLBACK PaperButtonProc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp, UINT_PTR, DWORD_PTR) {
    if (msg == WM_MOUSEMOVE && !GetPropW(hwnd, L"EduToolHot")) {
        SetPropW(hwnd, L"EduToolHot", (HANDLE)1);
        TRACKMOUSEEVENT track{sizeof(track), TME_LEAVE, hwnd, 0};
        TrackMouseEvent(&track);
        InvalidateRect(hwnd, nullptr, FALSE);
    } else if (msg == WM_MOUSELEAVE || msg == WM_NCDESTROY) {
        RemovePropW(hwnd, L"EduToolHot");
        InvalidateRect(hwnd, nullptr, FALSE);
    }
    return DefSubclassProc(hwnd, msg, wp, lp);
}

static HWND PaperButton(ProblemSheet* s, HWND parent, int id, const WCHAR* label) {
    HWND button = CreateWindowExW(0, L"BUTTON", label, WS_CHILD | WS_VISIBLE | WS_TABSTOP | BS_OWNERDRAW, 0, 0, 0, 0,
                                  parent, (HMENU)(INT_PTR)id, GetModuleHandleW(nullptr), nullptr);
    SendMessageW(button, WM_SETFONT, (WPARAM)s->font, TRUE);
    SetWindowSubclass(button, PaperButtonProc, 1, 0);
    return button;
}

static void ClearSheetClips(ProblemSheet* s) {
    for (SheetClip& clip : s->clips) {
        delete clip.bitmap;
        delete clip.preview;
    }
    VecReset(s->clips);
    s->bytes = 0;
}

static void WriteSheetFloat(ByteWriterLE& out, float value) {
    u32 bits;
    memcpy(&bits, &value, sizeof(bits));
    out.Write32(bits);
}

static float ReadSheetFloat(ByteReader& in) {
    u32 bits = in.UInt32LE();
    float value;
    memcpy(&value, &bits, sizeof(value));
    return value;
}

// Embed lossless captures so projects remain editable without the source PDF.
static bool WriteSheetProject(ProblemSheet* s, Str path) {
    ByteWriterLE out;
    out.d.Append(kSheetProjectMagic);
    out.Write32(kSheetProjectVersion);
    out.Write32(s->pages);
    out.Write32(s->page);
    out.Write32(len(s->clips));
    for (const SheetClip& clip : s->clips) {
        Pixmap* px = PixmapFromGdiplus(clip.bitmap);
        Str png = EncodePngFromPixmap(px);
        FreePixmap(px);
        if (len(png) == 0 || (i64)out.Size() + kProjectClipHeader + len(png) > kMaxProjectFileBytes) {
            str::Free(png);
            return false;
        }
        out.Write32(clip.page);
        WriteSheetFloat(out, clip.rect.x);
        WriteSheetFloat(out, clip.rect.y);
        WriteSheetFloat(out, clip.rect.dx);
        WriteSheetFloat(out, clip.rect.dy);
        out.Write32(len(png));
        out.d.Append(png);
        str::Free(png);
    }
    TempStr temp = fmt("%s.edutool-project-%d.tmp", path, (int)GetCurrentProcessId());
    bool ok = file::WriteFile(temp, out.AsByteSlice());
    if (ok) {
        ok = MoveFileExW(ToWStrTemp(temp).s, ToWStrTemp(path).s, MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH) !=
             0;
    }
    if (!ok) {
        file::Delete(temp);
    }
    return ok;
}

static bool ParseSheetProject(ProblemSheet* s, Str data) {
    if (!str::StartsWith(data, kSheetProjectMagic)) {
        return false;
    }
    ByteReader in(data);
    in.Skip(len(kSheetProjectMagic));
    u32 version = in.UInt32LE();
    u32 pages = in.UInt32LE();
    u32 page = in.UInt32LE();
    u32 count = in.UInt32LE();
    if (!in.IsOk() || version != kSheetProjectVersion || pages == 0 || pages > kMaxSheetPages || page >= pages ||
        count > (u32)(len(data) - in.Offset()) / kProjectClipHeader) {
        return false;
    }
    s->pages = (int)pages;
    s->page = (int)page;
    for (u32 i = 0; i < count; i++) {
        u32 clipPage = in.UInt32LE();
        RectF r;
        r.x = ReadSheetFloat(in);
        r.y = ReadSheetFloat(in);
        r.dx = ReadSheetFloat(in);
        r.dy = ReadSheetFloat(in);
        u32 size = in.UInt32LE();
        if (!in.IsOk() || clipPage >= pages || !isfinite(r.x) || !isfinite(r.y) || !isfinite(r.dx) || !isfinite(r.dy) ||
            r.x < 0 || r.y < 0 || r.dx <= 0 || r.dy <= 0 || r.dx > kSheetWidth || r.dy > kSheetHeight ||
            r.x > kSheetWidth || r.y > kSheetHeight || r.x + r.dx > kSheetWidth + kSheetCoordTolerance ||
            r.y + r.dy > kSheetHeight + kSheetCoordTolerance || size == 0 || size > (u32)(len(data) - in.Offset())) {
            return false;
        }
        Str png(data.s + in.Offset(), (int)size);
        FileTypeInfo info = GuessFileInfoFromData(png);
        i64 pixels = (i64)info.imageDx * info.imageDy;
        bool valid = info.ft == FileType::Png && info.hasImageSize && info.imageDx > 0 && info.imageDy > 0 &&
                     pixels <= kMaxCapturePixels && s->bytes + pixels * 4 <= kMaxSheetBytes;
        FreeFileTypeInfo(&info);
        if (!valid) {
            return false;
        }
        Pixmap* px = PixmapFromData(png);
        if (!px || px->width != info.imageDx || px->height != info.imageDy) {
            FreePixmap(px);
            return false;
        }
        Gdiplus::Bitmap* bitmap = NewGdiplusBitmapFromPixmap(px);
        if (!bitmap) {
            return false;
        }
        VecAppend(s->clips, {bitmap, r, (int)clipPage, false, pixels * 4});
        s->bytes += pixels * 4;
        in.Skip((int)size);
    }
    return in.IsOk() && in.Offset() == len(data);
}

static bool ReadSheetProject(ProblemSheet* s, Str path) {
    file::Mapping mapping;
    if (!file::MemoryMap(path, &mapping)) {
        return false;
    }
    bool ok = mapping.size > 0 && mapping.size <= kMaxProjectFileBytes &&
              ParseSheetProject(s, Str((char*)mapping.data, (int)mapping.size));
    file::MemoryUnmap(&mapping);
    return ok;
}

static void SheetMessage(ProblemSheet* s, const WCHAR* text) {
    MessageBoxW(s->win->hwndFrame, text, L"EduTool_PDF", MB_OK);
}

static RectF SheetPaper(ProblemSheet* s) {
    Rect client = HwndClientRect(s->hwnd);
    float availableW = (float)std::max(1, client.dx - DpiScale(32));
    float availableH = (float)std::max(1, client.dy - s->paperTop - DpiScale(kSheetBottom));
    float scale = std::min(availableW / kSheetWidth, availableH / kSheetHeight);
    return {(client.dx - kSheetWidth * scale) / 2.f, (float)s->paperTop, kSheetWidth * scale, kSheetHeight * scale};
}

static RectF SheetToClient(ProblemSheet* s, RectF r) {
    RectF paper = SheetPaper(s);
    float scale = paper.dx / kSheetWidth;
    return {paper.x + r.x * scale, paper.y + r.y * scale, r.dx * scale, r.dy * scale};
}

static PointF SheetPoint(ProblemSheet* s, Point p) {
    RectF paper = SheetPaper(s);
    float scale = paper.dx / kSheetWidth;
    return {(p.x - paper.x) / scale, (p.y - paper.y) / scale};
}

static void ClampClip(RectF& r) {
    r.x = std::clamp(r.x, 0.f, kSheetWidth - r.dx);
    r.y = std::clamp(r.y, 0.f, kSheetHeight - r.dy);
}

static void SheetChanged(ProblemSheet* s) {
    if (!s->hwnd) {
        return;
    }
    TempStr title = fmt("A4 문제 배치 — %d / %d 페이지 · 캡처 %d%s", s->page + 1, s->pages, len(s->clips),
                        s->dirty ? StrL(" *") : StrL(""));
    SetWindowTextW(s->hwnd, ToWStrTemp(title).s);
    bool confirming = s->pending >= 0 && s->mode == PlacementMode::Confirm;
    if (confirming) {
        RectF r = SheetToClient(s, s->clips[s->pending].rect);
        Rect client = HwndClientRect(s->hwnd);
        int width = DpiScale(100);
        int height = DpiScale(30);
        int x = std::clamp((int)r.x, 0, std::max(0, client.dx - width * 2));
        int y = std::max(DpiScale(68), (int)r.y - height);
        MoveWindow(s->confirm, x, y, width, height, TRUE);
        MoveWindow(s->reposition, x + width, y, width, height, TRUE);
    }
    ShowWindow(s->confirm, confirming ? SW_SHOW : SW_HIDE);
    ShowWindow(s->reposition, confirming ? SW_SHOW : SW_HIDE);
    EnableWindow(GetDlgItem(s->hwnd, SheetPrevious), s->page > 0);
    EnableWindow(GetDlgItem(s->hwnd, SheetNext), s->page + 1 < s->pages);
    EnableWindow(GetDlgItem(s->workspace, SheetSave), len(s->clips) > 0 && s->pending < 0);
    EnableWindow(GetDlgItem(s->workspace, SheetProjectSave), s->pending < 0);
    InvalidateRect(s->hwnd, nullptr, FALSE);
    RefreshPaperWorkspace(s->win);
}

static void HideSheet(ProblemSheet* s) {
    s->mode = PlacementMode::Ready;
    s->resizing = -1;
    if (GetCapture() == s->hwnd) {
        ReleaseCapture();
    }
    CloseCapture(s);
    s->studio = false;
    ShowWindow(s->hwnd, SW_HIDE);
    ToolbarUpdateStateForWindow(s->win, true);
    ScheduleUiUpdate(s->win, kUiForceRelayout);
    SetForegroundWindow(s->win->hwndFrame);
    SetFocus(s->win->hwndCanvas);
}

static void SelectPage(ProblemSheet* s) {
    for (SheetClip& clip : s->clips) {
        clip.selected = clip.page == s->page;
    }
}

static void DeleteSelected(ProblemSheet* s) {
    s->resizing = -1;
    for (int i = len(s->clips) - 1; i >= 0; i--) {
        SheetClip& clip = s->clips[i];
        if (clip.page != s->page || !clip.selected) {
            continue;
        }
        s->bytes -= clip.bytes;
        delete clip.bitmap;
        delete clip.preview;
        VecRemoveAt(s->clips, i);
        if (s->pending == i) {
            s->pending = -1;
        } else if (s->pending > i) {
            s->pending--;
        }
        s->dirty = true;
    }
    s->mode = PlacementMode::Ready;
    if (GetCapture() == s->hwnd) {
        ReleaseCapture();
    }
    SheetChanged(s);
}

static void AlignClips(ProblemSheet* s, SheetAxis axis) {
    int count = 0;
    for (const SheetClip& clip : s->clips) {
        count += clip.page == s->page && clip.selected;
    }
    if (count < 2) {
        SelectPage(s);
    }
    Vec<int> indices;
    float total = 0;
    float cross = 0;
    for (int i = 0; i < len(s->clips); i++) {
        const SheetClip& clip = s->clips[i];
        if (clip.page != s->page || !clip.selected) {
            continue;
        }
        VecAppend(indices, i);
        total += axis == SheetAxis::Horizontal ? clip.rect.dx : clip.rect.dy;
        cross = std::max(cross, axis == SheetAxis::Horizontal ? clip.rect.dy : clip.rect.dx);
    }
    if (len(indices) < 2) {
        return;
    }
    total += (len(indices) - 1) * kSheetGap;
    float limit = axis == SheetAxis::Horizontal ? kSheetWidth : kSheetHeight;
    float crossLimit = axis == SheetAxis::Horizontal ? kSheetHeight : kSheetWidth;
    if (total > limit - 2 * kSheetMargin || cross > crossLimit - 2 * kSheetMargin) {
        SheetMessage(s, L"배치할 공간이 부족합니다. 캡처를 줄이거나 새 페이지에 배치해 주세요.");
        return;
    }
    float cursor = kSheetMargin;
    for (int index : indices) {
        RectF& r = s->clips[index].rect;
        r.x = axis == SheetAxis::Horizontal ? cursor : kSheetMargin;
        r.y = axis == SheetAxis::Vertical ? cursor : kSheetMargin;
        cursor += (axis == SheetAxis::Horizontal ? r.dx : r.dy) + kSheetGap;
    }
    s->dirty = true;
    if (s->pending >= 0) {
        s->mode = PlacementMode::Confirm;
    }
    SheetChanged(s);
}

static void ScaleClips(ProblemSheet* s, float factor) {
    for (const SheetClip& clip : s->clips) {
        if (clip.page != s->page || !clip.selected) {
            continue;
        }
        if (clip.rect.dx * factor > kSheetWidth || clip.rect.dy * factor > kSheetHeight ||
            std::min(clip.rect.dx, clip.rect.dy) * factor < 6.f) {
            SheetMessage(s, L"선택한 캡처의 크기를 더 이상 변경할 수 없습니다.");
            return;
        }
    }
    for (SheetClip& clip : s->clips) {
        if (clip.page == s->page && clip.selected) {
            clip.rect.dx *= factor;
            clip.rect.dy *= factor;
            ClampClip(clip.rect);
            s->dirty = true;
        }
    }
    SheetChanged(s);
}

static bool SaveSheet(ProblemSheet* s) {
    if (!CanAccessDisk() || len(s->clips) == 0) {
        return false;
    }
    if (s->pending >= 0) {
        SheetMessage(s, L"배치 중인 캡처의 위치를 ‘배치 확정’으로 먼저 확정해 주세요.");
        return false;
    }
    WCHAR path[MAX_PATH] = L"EduTool_문제지.pdf";
    OPENFILENAMEW ofn{};
    ofn.lStructSize = sizeof(ofn);
    ofn.hwndOwner = s->win->hwndFrame;
    ofn.lpstrFile = path;
    ofn.nMaxFile = dimof(path);
    ofn.lpstrFilter = L"PDF 파일 (*.pdf)\0*.pdf\0\0";
    ofn.lpstrDefExt = L"pdf";
    ofn.lpstrTitle = L"A4 문제지 PDF 저장";
    ofn.Flags = OFN_OVERWRITEPROMPT | OFN_PATHMUSTEXIST | OFN_NOCHANGEDIR;
    if (!GetSaveFileNameW(&ofn)) {
        return false;
    }
    TempStr dest = ToUtf8Temp(path);
    for (MainWindow* win : gWindows) {
        for (WindowTab* tab : win->Tabs()) {
            if (path::IsSame(tab->filePath, dest)) {
                SheetMessage(s, L"열려 있는 원본 PDF와 다른 이름으로 저장해 주세요.");
                return false;
            }
        }
    }
    // Write beside the destination first so a failed export preserves the existing file.
    TempStr temp = fmt("%s.edutool-%d.tmp", dest, (int)GetCurrentProcessId());
    PdfCreator creator;
    bool ok = true;
    for (int page = 0; page < s->pages && ok; page++) {
        Vec<PdfPageImage> images;
        for (const SheetClip& clip : s->clips) {
            if (clip.page == page) {
                VecAppend(images, {clip.bitmap, clip.rect});
            }
        }
        ok = creator.AddPageFromImages({kSheetWidth, kSheetHeight}, images);
    }
    creator.SetProperty(DocProp::CreatorApp, StrL(kAppName));
    ok = ok && creator.SaveToFile(temp);
    if (ok) {
        ok = MoveFileExW(ToWStrTemp(temp).s, path, MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH) != 0;
    }
    if (!ok) {
        DeleteFileW(ToWStrTemp(temp).s);
        SheetMessage(s, L"PDF를 저장하지 못했습니다. 저장 경로와 파일 사용 여부를 확인해 주세요.");
        return false;
    }
    SheetChanged(s);
    return true;
}

static bool SaveSheetProject(ProblemSheet* s) {
    if (!CanAccessDisk()) {
        return false;
    }
    if (s->pending >= 0) {
        SheetMessage(s, L"배치 중인 캡처의 위치를 ‘배치 확정’으로 먼저 확정해 주세요.");
        return false;
    }
    WCHAR path[MAX_PATH] = L"EduTool_문제지.edusheet";
    if (len(s->projectPath) > 0) {
        wcscpy_s(path, ToWStrTemp(s->projectPath).s);
    }
    OPENFILENAMEW ofn{};
    ofn.lStructSize = sizeof(ofn);
    ofn.hwndOwner = s->win->hwndFrame;
    ofn.lpstrFile = path;
    ofn.nMaxFile = dimof(path);
    ofn.lpstrFilter = L"EduTool 문제지 프로젝트 (*.edusheet)\0*.edusheet\0\0";
    ofn.lpstrDefExt = L"edusheet";
    ofn.lpstrTitle = L"문제지 프로젝트 저장";
    ofn.Flags = OFN_OVERWRITEPROMPT | OFN_PATHMUSTEXIST | OFN_NOCHANGEDIR;
    if (!GetSaveFileNameW(&ofn)) {
        return false;
    }
    TempStr dest = ToUtf8Temp(path);
    if (!str::EqI(path::GetExtTemp(dest), StrL(".edusheet"))) {
        SheetMessage(s, L"프로젝트는 .edusheet 확장자로 저장해 주세요.");
        return false;
    }
    for (MainWindow* win : gWindows) {
        for (WindowTab* tab : win->Tabs()) {
            if (path::IsSame(tab->filePath, dest)) {
                SheetMessage(s, L"열려 있는 문서와 다른 이름으로 저장해 주세요.");
                return false;
            }
        }
    }
    if (!WriteSheetProject(s, dest)) {
        SheetMessage(s, L"프로젝트를 저장하지 못했습니다. 저장 경로와 파일 사용 여부를 확인해 주세요.");
        return false;
    }
    str::ReplaceWithCopy(&s->projectPath, dest);
    s->dirty = false;
    SheetChanged(s);
    return true;
}

static bool MaybeSaveSheetProject(ProblemSheet* s) {
    if (!s->dirty) {
        return true;
    }
    HWND owner = s->win->hwndFrame;
    int answer =
        MessageBoxW(owner, L"변경한 문제지 프로젝트를 저장할까요?\nPDF 출력만으로는 배치를 다시 편집할 수 없습니다.",
                    L"EduTool_PDF", MB_YESNOCANCEL | MB_ICONQUESTION);
    return answer == IDNO || (answer == IDYES && SaveSheetProject(s));
}

static void OpenSheetProject(ProblemSheet* s) {
    if (!CanAccessDisk()) {
        return;
    }
    WCHAR path[MAX_PATH] = {};
    OPENFILENAMEW ofn{};
    ofn.lStructSize = sizeof(ofn);
    ofn.hwndOwner = s->win->hwndFrame;
    ofn.lpstrFile = path;
    ofn.nMaxFile = dimof(path);
    ofn.lpstrFilter = L"EduTool 문제지 프로젝트 (*.edusheet)\0*.edusheet\0\0";
    ofn.lpstrTitle = L"문제지 프로젝트 열기";
    ofn.Flags = OFN_FILEMUSTEXIST | OFN_PATHMUSTEXIST | OFN_NOCHANGEDIR;
    if (!GetOpenFileNameW(&ofn)) {
        return;
    }
    // Replace the current layout only after the entire project has been validated.
    ProblemSheet loaded;
    if (!ReadSheetProject(&loaded, ToUtf8Temp(path))) {
        ClearSheetClips(&loaded);
        SheetMessage(s, L"프로젝트를 열지 못했습니다. 파일이 손상되었거나 지원하지 않는 형식 또는 크기입니다.");
        return;
    }
    if (!MaybeSaveSheetProject(s)) {
        ClearSheetClips(&loaded);
        return;
    }
    ClearSheetClips(s);
    s->clips = loaded.clips;
    str::ReplaceWithCopy(&s->projectPath, ToUtf8Temp(path));
    s->bytes = loaded.bytes;
    s->pages = loaded.pages;
    s->page = loaded.page;
    s->pending = -1;
    s->resizing = -1;
    s->mode = PlacementMode::Ready;
    VecReset(s->dragRects);
    s->dirty = false;
    SheetChanged(s);
}

static void SetSheetPage(ProblemSheet* s, int page) {
    s->page = std::clamp(page, 0, s->pages - 1);
    for (SheetClip& clip : s->clips) {
        clip.selected = false;
    }
    if (s->pending >= 0) {
        SheetClip& clip = s->clips[s->pending];
        clip.page = s->page;
        clip.selected = true;
        s->mode = PlacementMode::Ready;
    }
    SheetChanged(s);
}

static void SheetCommand(ProblemSheet* s, int command) {
    switch (command) {
        case SheetReturn:
            HideSheet(s);
            break;
        case SheetSave:
            SaveSheet(s);
            break;
        case SheetProjectSave:
            SaveSheetProject(s);
            break;
        case SheetProjectOpen:
            OpenSheetProject(s);
            break;
        case SheetVertical:
            AlignClips(s, SheetAxis::Vertical);
            break;
        case SheetHorizontal:
            AlignClips(s, SheetAxis::Horizontal);
            break;
        case SheetSelectAll:
            SelectPage(s);
            SheetChanged(s);
            break;
        case SheetSmaller:
            ScaleClips(s, 0.9f);
            break;
        case SheetLarger:
            ScaleClips(s, 1.1f);
            break;
        case SheetDelete:
            DeleteSelected(s);
            break;
        case SheetPrevious:
            SetSheetPage(s, s->page - 1);
            break;
        case SheetNext:
            SetSheetPage(s, s->page + 1);
            break;
        case SheetAddPage:
            if (s->pages >= kMaxSheetPages) {
                SheetMessage(s, L"문제지는 최대 200페이지까지 만들 수 있습니다.");
                break;
            }
            s->pages++;
            s->dirty = true;
            SetSheetPage(s, s->pages - 1);
            break;
        case SheetConfirm:
            if (s->pending >= 0 && s->mode == PlacementMode::Confirm) {
                s->pending = -1;
                s->dirty = true;
                SheetChanged(s);
                SetFocus(s->win->hwndCanvas);
            }
            break;
        case SheetReposition:
            s->mode = PlacementMode::Ready;
            SheetChanged(s);
            SetFocus(s->hwnd);
            break;
    }
}

static HWND SheetButtonCreate(ProblemSheet* s, int id, const WCHAR* label) {
    return PaperButton(s, s->hwnd, id, label);
}

static void RefreshSheetFont(ProblemSheet* s) {
    int dpi = DpiGetForHwnd(s->win->hwndFrame);
    if (s->font && s->fontDpi == dpi && str::Eq(s->fontName, gSettings->uIFontName)) {
        return;
    }
    s->fontDpi = dpi;
    str::ReplaceWithCopy(&s->fontName, gSettings->uIFontName);
    HFONT old = s->font;
    const WCHAR* face =
        str::EqI(gSettings->uIFontName, StrL("automatic")) ? L"맑은 고딕" : ToWStrTemp(gSettings->uIFontName).s;
    s->font = CreateFontW(-DpiScale(14), 0, 0, 0, FW_NORMAL, FALSE, FALSE, FALSE, DEFAULT_CHARSET, OUT_DEFAULT_PRECIS,
                          CLIP_DEFAULT_PRECIS, CLEARTYPE_QUALITY, DEFAULT_PITCH, face);
    DeleteObject(s->titleFont);
    s->titleFont = CreateFontW(-DpiScale(24), 0, 0, 0, FW_SEMIBOLD, FALSE, FALSE, FALSE, DEFAULT_CHARSET,
                               OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS, CLEARTYPE_QUALITY, DEFAULT_PITCH, face);
    for (int id = SheetReturn; id <= WorkspacePage; id++) {
        SendMessageW(GetDlgItem(s->hwnd, id), WM_SETFONT, (WPARAM)s->font, TRUE);
        SendMessageW(GetDlgItem(s->workspace, id), WM_SETFONT, (WPARAM)s->font, TRUE);
    }
    DeleteObject(old);
}

static void LayoutSheet(ProblemSheet* s) {
    Rect client = HwndClientRect(s->hwnd);
    constexpr int ids[] = {SheetVertical, SheetHorizontal, SheetSelectAll, SheetSmaller, SheetLarger, SheetDelete};
    constexpr int widths[] = {78, 78, 78, 62, 62, 50};
    int x = DpiScale(12);
    int y = DpiScale(58);
    int height = DpiScale(32);
    for (int i = 0; i < dimofi(widths); i++) {
        int width = DpiScale(widths[i]);
        if (x + width > client.dx - DpiScale(12)) {
            x = DpiScale(12);
            y += DpiScale(36);
        }
        MoveWindow(GetDlgItem(s->hwnd, ids[i]), x, y, width, height, TRUE);
        x += width + DpiScale(4);
    }
    s->paperTop = y + DpiScale(52);
    y = client.dy - DpiScale(42);
    MoveWindow(GetDlgItem(s->hwnd, SheetPrevious), DpiScale(12), y, DpiScale(44), height, TRUE);
    MoveWindow(GetDlgItem(s->hwnd, SheetNext), DpiScale(60), y, DpiScale(44), height, TRUE);
    MoveWindow(GetDlgItem(s->hwnd, SheetAddPage), client.dx - DpiScale(115), y, DpiScale(103), height, TRUE);
    SheetChanged(s);
}

static void FreeSheetBuffer(ProblemSheet* s) {
    if (!s->paintDC) {
        return;
    }
    SelectObject(s->paintDC, s->paintPrevious);
    DeleteObject(s->paintBitmap);
    DeleteDC(s->paintDC);
    s->paintDC = nullptr;
}

static Gdiplus::Bitmap* SheetPreview(SheetClip& clip, RectF r, PlacementMode mode) {
    int width = std::max(1, (int)ceilf(r.dx));
    int height = std::max(1, (int)ceilf(r.dy));
    if (clip.preview && (mode == PlacementMode::Dragging ||
                         ((int)clip.preview->GetWidth() == width && (int)clip.preview->GetHeight() == height))) {
        return clip.preview;
    }
    delete clip.preview;
    clip.preview = new Gdiplus::Bitmap(width, height, PixelFormat32bppPARGB);
    Gdiplus::Graphics g(clip.preview);
    g.Clear(Gdiplus::Color(0, 0, 0, 0));
    g.SetInterpolationMode(Gdiplus::InterpolationModeHighQualityBicubic);
    g.DrawImage(clip.bitmap, 0, 0, width, height);
    return clip.preview;
}

static void PaintSheet(ProblemSheet* s, HDC dc) {
    Rect client = HwndClientRect(s->hwnd);
    if (client.dx <= 0 || client.dy <= 0) {
        return;
    }
    if (!s->paintDC || s->paintSize != client.Size()) {
        FreeSheetBuffer(s);
        s->paintDC = CreateCompatibleDC(dc);
        s->paintBitmap = CreateCompatibleBitmap(dc, client.dx, client.dy);
        s->paintPrevious = SelectObject(s->paintDC, s->paintBitmap);
        s->paintSize = client.Size();
    }
    HDC mem = s->paintDC;
    WorkspaceColors colors = PaperColors();
    HdcFillRect(mem, client, colors.background);
    PaperRoundRect(mem, client, colors.panel, colors.edge, 14);
    {
        Gdiplus::Graphics g(mem);
        Gdiplus::SolidBrush canvas(PaperColor(colors.canvas));
        g.FillRectangle(&canvas, DpiScale(1), s->paperTop - DpiScale(16), client.dx - DpiScale(2),
                        std::max(1, client.dy - s->paperTop - DpiScale(30)));
        g.SetInterpolationMode(Gdiplus::InterpolationModeBilinear);
        RectF paper = SheetPaper(s);
        Gdiplus::SolidBrush white(Gdiplus::Color(255, 255, 255));
        Gdiplus::SolidBrush shadow(Gdiplus::Color(18, 32, 37, 60));
        g.FillRectangle(&shadow, paper.x + 3, paper.y + 3, paper.dx, paper.dy);
        g.FillRectangle(&white, paper.x, paper.y, paper.dx, paper.dy);
        g.SetClip(Gdiplus::RectF(paper.x, paper.y, paper.dx, paper.dy));
        for (int i = 0; i < len(s->clips); i++) {
            SheetClip& clip = s->clips[i];
            if (clip.page != s->page) {
                continue;
            }
            RectF r = SheetToClient(s, clip.rect);
            Gdiplus::Bitmap* preview = SheetPreview(clip, r, s->mode);
            Gdiplus::ColorMatrix matrix = {{{1, 0, 0, 0, 0},
                                            {0, 1, 0, 0, 0},
                                            {0, 0, 1, 0, 0},
                                            {0, 0, 0, i == s->pending ? 0.5f : 1.f, 0},
                                            {0, 0, 0, 0, 1}}};
            Gdiplus::ImageAttributes attributes;
            attributes.SetColorMatrix(&matrix);
            g.DrawImage(preview, Gdiplus::RectF(r.x, r.y, r.dx, r.dy), 0.f, 0.f, (float)preview->GetWidth(),
                        (float)preview->GetHeight(), Gdiplus::UnitPixel, &attributes);
            if (clip.selected || i == s->pending) {
                Gdiplus::Pen pen(PaperColor(colors.accent), 1.5f);
                g.DrawRectangle(&pen, r.x, r.y, r.dx, r.dy);
                Gdiplus::SolidBrush handle(PaperColor(colors.accent));
                float size = (float)DpiScale(10);
                g.FillRectangle(&handle, r.Right() - size, r.Bottom() - size, size, size);
            }
        }
    }
    HGDIOBJ oldFont = SelectObject(mem, s->font);
    SetBkMode(mem, TRANSPARENT);
    SetTextColor(mem, colors.muted);
    PaperText(mem, s->font, StrL("문제지 · A4 세로"),
              {DpiScale(18), DpiScale(10), client.dx - DpiScale(36), DpiScale(28)}, colors.text);
    TempStr count = fmt("%d문제 · %s", len(s->clips), s->dirty ? StrL("저장하지 않은 변경") : StrL("저장됨"));
    PaperText(mem, s->font, count, {DpiScale(18), DpiScale(34), client.dx - DpiScale(36), DpiScale(22)}, colors.muted);
    TempStr pageText = fmt("%d / %d", s->page + 1, s->pages);
    RECT footer = {DpiScale(110), client.dy - DpiScale(42), client.dx - DpiScale(115), client.dy - DpiScale(12)};
    DrawTextW(mem, ToWStrTemp(pageText).s, -1, &footer, DT_SINGLELINE | DT_VCENTER | DT_CENTER);
    BitBlt(dc, 0, 0, client.dx, client.dy, mem, 0, 0, SRCCOPY);
    SelectObject(mem, oldFont);
}

static int SheetResizeHit(ProblemSheet* s, Point point) {
    float size = (float)DpiScale(14);
    for (int i = len(s->clips) - 1; i >= 0; i--) {
        const SheetClip& clip = s->clips[i];
        if (clip.page != s->page || !clip.selected) {
            continue;
        }
        RectF r = SheetToClient(s, clip.rect);
        if (RectF(r.Right() - size, r.Bottom() - size, size, size).Contains({(float)point.x, (float)point.y})) {
            return i;
        }
    }
    return -1;
}

static void BeginSheetDrag(ProblemSheet* s, Point point, WPARAM keys) {
    PointF p = SheetPoint(s, point);
    s->resizing = SheetResizeHit(s, point);
    int hit = -1;
    for (int i = len(s->clips) - 1; i >= 0; i--) {
        if (s->clips[i].page == s->page && s->clips[i].rect.Contains(p)) {
            hit = i;
            break;
        }
    }
    if (s->pending >= 0) {
        hit = s->pending;
        if (!RectF(0, 0, kSheetWidth, kSheetHeight).Contains(p)) {
            return;
        }
    }
    if ((keys & MK_CONTROL) && s->pending < 0 && hit >= 0) {
        s->clips[hit].selected = !s->clips[hit].selected;
        SheetChanged(s);
        return;
    }
    if (hit < 0 || !s->clips[hit].selected || s->pending >= 0) {
        for (int i = 0; i < len(s->clips); i++) {
            s->clips[i].selected = i == hit;
        }
    }
    if (hit < 0) {
        SheetChanged(s);
        return;
    }
    RectF& r = s->clips[hit].rect;
    if (s->pending >= 0 && !r.Contains(p)) {
        r.x = p.x - r.dx / 2;
        r.y = p.y - r.dy / 2;
        ClampClip(r);
    }
    VecReset(s->dragRects);
    for (const SheetClip& clip : s->clips) {
        VecAppend(s->dragRects, clip.rect);
    }
    s->dragStart = p;
    s->mode = PlacementMode::Dragging;
    SetCapture(s->hwnd);
    SheetChanged(s);
}

static void MoveSheetDrag(ProblemSheet* s, Point point) {
    PointF p = SheetPoint(s, point);
    float dx = p.x - s->dragStart.x;
    float dy = p.y - s->dragStart.y;
    if (s->resizing >= 0) {
        RectF r = s->dragRects[s->resizing];
        float scale = 1.f + (dx * r.dx + dy * r.dy) / (r.dx * r.dx + r.dy * r.dy);
        float maxScale = std::min((kSheetWidth - r.x) / r.dx, (kSheetHeight - r.y) / r.dy);
        scale = std::clamp(scale, 6.f / std::min(r.dx, r.dy), maxScale);
        s->clips[s->resizing].rect = {r.x, r.y, r.dx * scale, r.dy * scale};
        s->dirty = true;
        InvalidateRect(s->hwnd, nullptr, FALSE);
        return;
    }
    for (int i = 0; i < len(s->clips); i++) {
        if (!s->clips[i].selected || s->clips[i].page != s->page) {
            continue;
        }
        RectF r = s->dragRects[i];
        dx = std::clamp(dx, -r.x, kSheetWidth - r.Right());
        dy = std::clamp(dy, -r.y, kSheetHeight - r.Bottom());
    }
    for (int i = 0; i < len(s->clips); i++) {
        if (s->clips[i].selected && s->clips[i].page == s->page) {
            s->clips[i].rect = s->dragRects[i];
            s->clips[i].rect.Offset(dx, dy);
        }
    }
    s->dirty = true;
    InvalidateRect(s->hwnd, nullptr, FALSE);
}

static LRESULT CALLBACK SheetWndProc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp) {
    DpiScope dpi(hwnd);
    auto* s = (ProblemSheet*)GetWindowLongPtrW(hwnd, GWLP_USERDATA);
    if (msg == WM_NCCREATE) {
        s = (ProblemSheet*)((CREATESTRUCTW*)lp)->lpCreateParams;
        s->hwnd = hwnd;
        SetWindowLongPtrW(hwnd, GWLP_USERDATA, (LONG_PTR)s);
    }
    if (!s) {
        return DefWindowProcW(hwnd, msg, wp, lp);
    }
    Point p{(short)LOWORD(lp), (short)HIWORD(lp)};
    switch (msg) {
        case WM_CREATE: {
            RefreshSheetFont(s);
            const WCHAR* labels[] = {L"원본 PDF로", L"PDF 저장", L"세로 정렬", L"가로 정렬", L"모두 선택",    L"작게 −",
                                     L"크게 +",     L"삭제",     L"이전",      L"다음",      L"+ 페이지 추가"};
            for (int i = 0; i < dimofi(labels); i++) {
                SheetButtonCreate(s, SheetReturn + i, labels[i]);
            }
            s->confirm = SheetButtonCreate(s, SheetConfirm, L"배치 확정");
            s->reposition = SheetButtonCreate(s, SheetReposition, L"다시 배치");
            SheetButtonCreate(s, SheetProjectSave, L"프로젝트 저장");
            SheetButtonCreate(s, SheetProjectOpen, L"프로젝트 열기");
            const int hidden[] = {SheetReturn, SheetSave, SheetProjectSave, SheetProjectOpen};
            for (int id : hidden) {
                ShowWindow(GetDlgItem(hwnd, id), SW_HIDE);
            }
            LayoutSheet(s);
            return 0;
        }
        case WM_SIZE:
            LayoutSheet(s);
            return 0;
        case WM_GETMINMAXINFO:
            ((MINMAXINFO*)lp)->ptMinTrackSize = {DpiScale(620), DpiScale(480)};
            return 0;
        case WM_DPICHANGED: {
            RECT r = *(RECT*)lp;
            SetWindowPos(hwnd, nullptr, r.left, r.top, r.right - r.left, r.bottom - r.top, SWP_NOZORDER);
            return 0;
        }
        case WM_COMMAND:
            SheetCommand(s, LOWORD(wp));
            return 0;
        case WM_DRAWITEM:
            PaintPaperButton(s, (DRAWITEMSTRUCT*)lp);
            return TRUE;
        case WM_PAINT: {
            PAINTSTRUCT ps;
            HDC dc = BeginPaint(hwnd, &ps);
            PaintSheet(s, dc);
            EndPaint(hwnd, &ps);
            return 0;
        }
        case WM_ERASEBKGND:
            return 1;
        case WM_LBUTTONDOWN:
            SetFocus(hwnd);
            BeginSheetDrag(s, p, wp);
            return 0;
        case WM_MOUSEMOVE:
            SetCursor(LoadCursorW(nullptr, s->resizing >= 0 || SheetResizeHit(s, p) >= 0 ? IDC_SIZENWSE : IDC_ARROW));
            if (s->mode == PlacementMode::Dragging) {
                MoveSheetDrag(s, p);
            }
            return 0;
        case WM_LBUTTONUP:
            if (s->mode == PlacementMode::Dragging) {
                MoveSheetDrag(s, p);
                s->mode = s->pending >= 0 ? PlacementMode::Confirm : PlacementMode::Ready;
                ReleaseCapture();
                s->resizing = -1;
                SheetChanged(s);
            }
            return 0;
        case WM_CAPTURECHANGED:
            if (s->mode == PlacementMode::Dragging) {
                s->mode = PlacementMode::Ready;
                s->resizing = -1;
                SheetChanged(s);
            }
            return 0;
        case WM_KEYDOWN:
            if (wp == VK_ESCAPE) {
                HideSheet(s);
            } else if (wp == VK_DELETE) {
                DeleteSelected(s);
            } else if (wp == 'A' && (GetKeyState(VK_CONTROL) & 0x8000)) {
                SelectPage(s);
                SheetChanged(s);
            }
            return 0;
        case WM_CLOSE:
            HideSheet(s);
            return 0;
        case WM_NCDESTROY:
            FreeSheetBuffer(s);
            s->hwnd = nullptr;
            SetWindowLongPtrW(hwnd, GWLP_USERDATA, 0);
            break;
    }
    return DefWindowProcW(hwnd, msg, wp, lp);
}

static void RegisterSheetWindows() {
    WNDCLASSEXW cls{};
    cls.cbSize = sizeof(cls);
    cls.hInstance = GetModuleHandleW(nullptr);
    cls.hIcon = LoadIconW(cls.hInstance, MAKEINTRESOURCEW(GetAppIconID()));
    cls.hCursor = LoadCursorW(nullptr, IDC_ARROW);
    cls.lpszClassName = kSheetClass;
    cls.lpfnWndProc = SheetWndProc;
    RegisterClassExW(&cls);
    cls.lpszClassName = kCaptureClass;
    cls.lpfnWndProc = CaptureWndProc;
    cls.hCursor = LoadCursorW(nullptr, IDC_CROSS);
    RegisterClassExW(&cls);
    cls.lpszClassName = kWorkspaceClass;
    cls.lpfnWndProc = WorkspaceWndProc;
    cls.hCursor = LoadCursorW(nullptr, IDC_ARROW);
    RegisterClassExW(&cls);
}

static ProblemSheet* GetSheet(MainWindow* win) {
    if (!win->problemSheet) {
        RegisterSheetWindows();
        win->problemSheet = new ProblemSheet();
        win->problemSheet->win = win;
    }
    return win->problemSheet;
}

bool UsePaperWorkspace(MainWindow* win) {
    if (win->presentation || win->isFullScreen || win->isQuickLook ||
        (win->CurrentTab() && win->CurrentTab()->IsFavoritesTab())) {
        return false;
    }
    DisplayModel* dm = win->AsFixed();
    return (dm && EngineMupdfIsPdf(dm->GetEngine())) || (win->problemSheet && win->problemSheet->studio);
}

HWND GetPaperWorkspace(MainWindow* win) {
    bool active = UsePaperWorkspace(win);
    ProblemSheet* s = active ? GetSheet(win) : win->problemSheet;
    if (!s) {
        return nullptr;
    }
    s->workspaceActive = active;
    if (active && !s->workspace) {
        RefreshSheetFont(s);
        CreateWindowExW(WS_EX_CONTROLPARENT, kWorkspaceClass, L"EduTool 워크스페이스",
                        WS_CHILD | WS_CLIPCHILDREN | WS_CLIPSIBLINGS, 0, 0, 0, 0, win->hwndFrame, nullptr,
                        GetModuleHandleW(nullptr), s);
    }
    if (s->workspace) {
        ShowWindow(s->workspace, active ? SW_SHOWNA : SW_HIDE);
    }
    if (!active) {
        CloseCapture(s);
    }
    return active ? s->workspace : nullptr;
}

static void MovePaperButton(ProblemSheet* s, int id, int x, int y, int width, int height = 34) {
    MoveWindow(GetDlgItem(s->workspace, id), x, y, DpiScale(width), DpiScale(height), TRUE);
}

static Str PaperProjectTitle(ProblemSheet* s) {
    return len(s->projectPath) > 0 ? path::GetBaseNameTemp(s->projectPath) : StrL("새 문제지");
}

static Str PaperSourceTitle(ProblemSheet* s) {
    WindowTab* tab = s->win->CurrentTab();
    return tab && len(tab->filePath) > 0 ? path::GetBaseNameTemp(tab->filePath) : StrL("PDF를 열어 문제를 담으세요");
}

void RefreshPaperWorkspace(MainWindow* win) {
    ProblemSheet* s = win->problemSheet;
    if (!s || !s->workspace) {
        return;
    }
    DisplayModel* dm = win->AsFixed();
    bool pdf = dm && EngineMupdfIsPdf(dm->GetEngine());
    EnableWindow(GetDlgItem(s->workspace, SheetCapture),
                 pdf && HasPermission(Perm::CopySelection) && dm->GetEngine()->AllowsCopyingText() && s->pending < 0);
    EnableWindow(GetDlgItem(s->workspace, WorkspacePrevious), win->ctrl && win->ctrl->CurrentPageNo() > 1);
    EnableWindow(GetDlgItem(s->workspace, WorkspaceNext),
                 win->ctrl && win->ctrl->CurrentPageNo() < win->ctrl->PageCount());
    for (int id : {WorkspacePage, WorkspaceFit, WorkspaceZoomIn, WorkspaceZoomOut}) {
        EnableWindow(GetDlgItem(s->workspace, id), win->IsDocLoaded());
    }
    TempStr page = win->ctrl ? fmt("%d / %d", win->ctrl->CurrentPageNo(), win->ctrl->PageCount()) : StrL("0 / 0");
    SetWindowTextW(GetDlgItem(s->workspace, WorkspacePage), ToWStrTemp(page).s);
    InvalidateRect(s->workspace, nullptr, FALSE);
    for (int id : {WorkspaceReader, WorkspaceStudio}) {
        InvalidateRect(GetDlgItem(s->workspace, id), nullptr, FALSE);
    }
}

// Keep the existing PDF canvas as a frame sibling so its input and controller stay unchanged.
static void LayoutWorkspace(ProblemSheet* s) {
    if (!s->workspaceActive || !s->workspace) {
        return;
    }
    DpiScope dpi(s->workspace);
    RefreshSheetFont(s);
    Rect r = HwndClientRect(s->workspace);
    int gap = DpiScale(kWorkspaceGap);
    int left = DpiScale(kWorkspaceRail) + gap;
    int width = std::max(1, r.dx - left - gap);
    bool compact = r.dx < DpiScale(900);
    int top = DpiScale(kWorkspaceHeader + (compact && s->studio ? 44 : 0));
    int height = std::max(1, r.dy - top - DpiScale(kWorkspaceFooter));
    int sourceWidth = s->studio ? std::max(1, (width - gap) / 2) : width;
    s->sourceRect = {left, top, sourceWidth, height};
    s->sheetRect = {left + sourceWidth + gap, top, std::max(1, width - sourceWidth - gap), height};
    s->documentRect = {left + DpiScale(14), top + DpiScale(90), std::max(1, sourceWidth - DpiScale(28)),
                       std::max(1, height - DpiScale(140))};

    int modesX = std::max(DpiScale(150), (r.dx - DpiScale(266)) / 2);
    MovePaperButton(s, WorkspaceReader, modesX, DpiScale(14), 112);
    MovePaperButton(s, WorkspaceStudio, modesX + DpiScale(118), DpiScale(14), 140);
    MovePaperButton(s, WorkspaceOpen, DpiScale(8), DpiScale(82), 42, 38);
    MovePaperButton(s, WorkspaceMore, DpiScale(8), DpiScale(130), 42, 38);
    int actionX = compact ? left : r.dx - gap - DpiScale(338);
    int actionY = DpiScale(compact ? 132 : 79);
    MovePaperButton(s, SheetProjectOpen, actionX, actionY, 90);
    MovePaperButton(s, SheetProjectSave, actionX + DpiScale(96), actionY, 104);
    MovePaperButton(s, SheetSave, actionX + DpiScale(206), actionY, 132);
    for (int id : {SheetProjectOpen, SheetProjectSave, SheetSave, SheetCapture}) {
        ShowWindow(GetDlgItem(s->workspace, id), s->studio ? SW_SHOWNA : SW_HIDE);
    }
    int controlsY = top + DpiScale(48);
    MovePaperButton(s, WorkspacePrevious, left + DpiScale(12), controlsY, 30, 30);
    MovePaperButton(s, WorkspacePage, left + DpiScale(46), controlsY, 70, 30);
    MovePaperButton(s, WorkspaceNext, left + DpiScale(120), controlsY, 30, 30);
    MovePaperButton(s, SheetCapture, left + sourceWidth - DpiScale(108), controlsY, 96, 30);
    int zoomX = left + (sourceWidth - DpiScale(186)) / 2;
    int zoomY = r.dy - DpiScale(kWorkspaceFooter + 42);
    MovePaperButton(s, WorkspaceZoomOut, zoomX, zoomY, 32, 30);
    MovePaperButton(s, WorkspaceFit, zoomX + DpiScale(36), zoomY, 110, 30);
    MovePaperButton(s, WorkspaceZoomIn, zoomX + DpiScale(150), zoomY, 32, 30);

    RECT canvas = ToRECT(s->documentRect);
    MapWindowPoints(s->workspace, s->win->hwndFrame, (POINT*)&canvas, 2);
    Rect bounds = ToRect(canvas);
    if (ChildPosWithinParent(s->win->hwndCanvas) != bounds) {
        CloseCapture(s);
        SetWindowPos(s->win->hwndCanvas, HWND_TOP, bounds.x, bounds.y, bounds.dx, bounds.dy, SWP_NOACTIVATE);
    }
    // No-document projects still show the sheet; keep the home page out of the source pane.
    ShowWindow(s->win->hwndCanvas, s->win->IsDocLoaded() ? SW_SHOWNA : SW_HIDE);
    if (s->hwnd) {
        MoveWindow(s->hwnd, s->sheetRect.x, s->sheetRect.y, s->sheetRect.dx, s->sheetRect.dy, TRUE);
        ShowWindow(s->hwnd, s->studio ? SW_SHOWNA : SW_HIDE);
        LayoutSheet(s);
    }
    RefreshPaperWorkspace(s->win);
}

void LayoutPaperWorkspace(MainWindow* win) {
    if (win->problemSheet) {
        LayoutWorkspace(win->problemSheet);
    }
}

static void PaintWorkspace(ProblemSheet* s, HDC dc) {
    WorkspaceColors c = PaperColors();
    Rect r = HwndClientRect(s->workspace);
    HdcFillRect(dc, r, c.background);
    HdcFillRect(dc, {0, 0, r.dx, DpiScale(62)}, c.panel);
    HdcFillRect(dc, {0, DpiScale(62), DpiScale(kWorkspaceRail), r.dy - DpiScale(62)}, c.panel);
    PaperText(dc, s->titleFont, StrL("edutool"), {DpiScale(20), DpiScale(12), DpiScale(125), DpiScale(36)}, c.text);
    int titleWidth = s->sourceRect.dx + (s->studio && r.dx < DpiScale(900) ? s->sheetRect.dx : 0);
    if (s->studio && r.dx >= DpiScale(900)) {
        titleWidth = r.dx - s->sourceRect.x - DpiScale(380);
    }
    PaperText(dc, s->titleFont, s->studio ? PaperProjectTitle(s) : PaperSourceTitle(s),
              {s->sourceRect.x, DpiScale(76), std::max(1, titleWidth), DpiScale(32)}, c.text);
    Str subtitle = s->studio ? (s->dirty ? StrL("저장하지 않은 변경 · .edusheet") : StrL("문제지 프로젝트 · .edusheet"))
                             : StrL("PDF 보기 · 페이퍼 워크스페이스");
    PaperText(dc, s->font, subtitle, {s->sourceRect.x, DpiScale(108), titleWidth, DpiScale(22)}, c.muted);
    PaperRoundRect(dc, s->sourceRect, c.panel, c.edge, 14);
    Rect canvas = s->documentRect;
    canvas.Inflate(DpiScale(10), DpiScale(10));
    HdcFillRect(dc, canvas, c.canvas);
    PaperText(
        dc, s->font, PaperSourceTitle(s),
        {s->sourceRect.x + DpiScale(18), s->sourceRect.y + DpiScale(9), s->sourceRect.dx - DpiScale(36), DpiScale(30)},
        c.text);
    if (!s->win->IsDocLoaded()) {
        PaperText(dc, s->font, StrL("왼쪽 ‘열기’에서 PDF를 선택하세요"), s->documentRect, c.muted, DT_CENTER);
    }
    Str hint = s->studio ? StrL("원본에서 문제 담기 → 오른쪽에 배치 · 프로젝트 저장으로 이어서 편집")
                         : StrL("문제지 만들기에서 원본과 문제지를 나란히 볼 수 있습니다");
    PaperText(dc, s->font, hint,
              {s->sourceRect.x, r.dy - DpiScale(32), r.dx - s->sourceRect.x - DpiScale(16), DpiScale(28)}, c.muted);
}

static void WorkspaceMenu(ProblemSheet* s) {
    HMENU menu = CreatePopupMenu();
    AppendMenuW(menu, MF_STRING, CmdFindFirst, L"문서 검색\tCtrl+F");
    AppendMenuW(menu, MF_STRING, CmdToggleBookmarks, L"목차");
    AppendMenuW(menu, MF_STRING, CmdPrint, L"인쇄\tCtrl+P");
    AppendMenuW(menu, MF_SEPARATOR, 0, nullptr);
    AppendMenuW(menu, MF_STRING | (gSettings->originalDocumentColors ? MF_CHECKED : 0), CmdOriginalDocumentColors,
                L"원본 색상");
    AppendMenuW(menu, MF_STRING, CmdTogglePretendard, L"글꼴 전환");
    AppendMenuW(menu, MF_STRING, CmdCommandPalette, L"모든 명령");
    RECT rect;
    GetWindowRect(GetDlgItem(s->workspace, WorkspaceMore), &rect);
    int cmd = TrackPopupMenu(menu, TPM_RETURNCMD | TPM_NONOTIFY, rect.right, rect.top, 0, s->win->hwndFrame, nullptr);
    DestroyMenu(menu);
    if (cmd) {
        PostMessageW(s->win->hwndFrame, WM_COMMAND, cmd, 0);
    }
}

static LRESULT CALLBACK WorkspaceWndProc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp) {
    DpiScope dpi(hwnd);
    auto* s = (ProblemSheet*)GetWindowLongPtrW(hwnd, GWLP_USERDATA);
    if (msg == WM_NCCREATE) {
        s = (ProblemSheet*)((CREATESTRUCTW*)lp)->lpCreateParams;
        s->workspace = hwnd;
        SetWindowLongPtrW(hwnd, GWLP_USERDATA, (LONG_PTR)s);
    }
    if (!s) {
        return DefWindowProcW(hwnd, msg, wp, lp);
    }
    switch (msg) {
        case WM_CREATE: {
            const int ids[] = {WorkspaceReader,  WorkspaceStudio, WorkspaceOpen,     WorkspaceMore, SheetProjectOpen,
                               SheetProjectSave, SheetSave,       WorkspacePrevious, WorkspaceNext, WorkspacePage,
                               WorkspaceZoomOut, WorkspaceZoomIn, WorkspaceFit,      SheetCapture};
            const WCHAR* labels[] = {L"PDF 보기",
                                     L"문제지 만들기",
                                     L"열기",
                                     L"더보기",
                                     L"불러오기",
                                     L"프로젝트 저장",
                                     L"PDF 내보내기",
                                     L"‹",
                                     L"›",
                                     L"0 / 0",
                                     L"−",
                                     L"+",
                                     L"페이지 맞춤",
                                     L"문제 담기"};
            for (int i = 0; i < dimofi(ids); i++) {
                PaperButton(s, hwnd, ids[i], labels[i]);
            }
            return 0;
        }
        case WM_COMMAND: {
            int id = LOWORD(wp);
            int cmd = 0;
            switch (id) {
                case WorkspaceReader:
                    HideSheet(s);
                    break;
                case WorkspaceStudio:
                    ShowProblemSheet(s->win);
                    break;
                case WorkspaceOpen:
                    cmd = CmdOpenFile;
                    break;
                case WorkspaceMore:
                    WorkspaceMenu(s);
                    break;
                case WorkspacePrevious:
                    cmd = CmdGoToPrevPage;
                    break;
                case WorkspaceNext:
                    cmd = CmdGoToNextPage;
                    break;
                case WorkspacePage:
                    cmd = CmdGoToPage;
                    break;
                case WorkspaceZoomOut:
                    cmd = CmdZoomOut;
                    break;
                case WorkspaceZoomIn:
                    cmd = CmdZoomIn;
                    break;
                case WorkspaceFit:
                    cmd = CmdZoomFitPage;
                    break;
                case SheetCapture:
                    StartProblemCapture(s->win);
                    break;
                default:
                    SheetCommand(s, id);
                    break;
            }
            if (cmd) {
                PostMessageW(s->win->hwndFrame, WM_COMMAND, cmd, 0);
            }
            return 0;
        }
        case WM_DRAWITEM:
            PaintPaperButton(s, (DRAWITEMSTRUCT*)lp);
            return TRUE;
        case WM_PAINT: {
            PAINTSTRUCT ps;
            HDC dc = BeginPaint(hwnd, &ps);
            PaintWorkspace(s, dc);
            EndPaint(hwnd, &ps);
            return 0;
        }
        case WM_ERASEBKGND:
            return 1;
        case WM_NCDESTROY:
            s->workspace = nullptr;
            SetWindowLongPtrW(hwnd, GWLP_USERDATA, 0);
            break;
    }
    return DefWindowProcW(hwnd, msg, wp, lp);
}

void ShowProblemSheet(MainWindow* win) {
    if (win->presentation || win->isFullScreen) {
        ToggleFullScreen(win);
    }
    ProblemSheet* s = GetSheet(win);
    CloseCapture(s);
    s->studio = true;
    GetPaperWorkspace(win);
    if (!s->hwnd) {
        CreateWindowExW(WS_EX_CONTROLPARENT, kSheetClass, L"문제지 만들기", WS_CHILD | WS_CLIPCHILDREN, 0, 0, 0, 0,
                        s->workspace, nullptr, GetModuleHandleW(nullptr), s);
    }
    if (!s->hwnd) {
        SheetMessage(s, L"A4 편집 창을 열지 못했습니다.");
        return;
    }
    RefreshSheetFont(s);
    ShowWindow(s->hwnd, SW_SHOW);
    SetFocus(s->hwnd);
    DpiScope dpi(s->hwnd);
    ToolbarUpdateStateForWindow(win, true);
    ScheduleUiUpdate(win, kUiForceRelayout);
    LayoutWorkspace(s);
}

static void CloseCapture(ProblemSheet* s) {
    if (s->capture) {
        DestroyWindow(s->capture);
        SetFocus(s->win->hwndCanvas);
    }
}

static void CaptureClip(ProblemSheet* s, Rect selection) {
    MainWindow* win = s->win;
    DisplayModel* dm = win->AsFixed();
    if (win->CurrentTab() != s->sourceTab || !dm || dm->GetEngine() != s->sourceEngine ||
        dm->GetRotation() != s->sourceRotation || dm->GetZoomVirtual() != s->sourceZoom ||
        dm->GetViewPort() != s->sourceViewport || HwndClientRect(win->hwndCanvas) != s->canvasRect) {
        CloseCapture(s);
        SheetMessage(s, L"PDF 화면이 변경되었습니다. 다시 캡처해 주세요.");
        return;
    }
    EngineBase* engine = dm->GetEngine();
    RectF crop = dm->CvtFromScreen(selection, s->sourcePage).Intersect(engine->PageMediabox(s->sourcePage));
    float zoom = kCaptureDpi / engine->fileDPI;
    RectF pixels = engine->Transform(crop, s->sourcePage, zoom, s->sourceRotation);
    i64 bytes = (i64)ceilf(pixels.dx) * (i64)ceilf(pixels.dy) * 4;
    if (bytes <= 0 || bytes / 4 > kMaxCapturePixels || s->bytes + bytes > kMaxSheetBytes) {
        CloseCapture(s);
        SheetMessage(s,
                     L"캡처 크기 또는 메모리 한도를 초과했습니다. 영역을 줄이거나 사용하지 않는 캡처를 삭제해 주세요.");
        return;
    }
    SetCursor(LoadCursorW(nullptr, IDC_WAIT));
    RenderPageArgs args(s->sourcePage, zoom, s->sourceRotation, &crop, RenderTarget::Export);
    Pixmap* px = engine->RenderPage(args);
    if (px && px->format == PixmapFormat::Native) {
        Pixmap* converted = PixmapCopyAs32bppDIB(px);
        FreePixmap(px);
        px = converted;
    }
    Gdiplus::Bitmap* bitmap = NewGdiplusBitmapFromPixmap(px);
    CloseCapture(s);
    if (!bitmap) {
        SheetMessage(s, L"선택한 영역을 캡처하지 못했습니다.");
        return;
    }
    for (SheetClip& clip : s->clips) {
        clip.selected = false;
    }
    float width = bitmap->GetWidth() * kPointsPerInch / kCaptureDpi;
    float height = bitmap->GetHeight() * kPointsPerInch / kCaptureDpi;
    float scale =
        std::min(1.f, std::min((kSheetWidth - 2 * kSheetMargin) / width, (kSheetHeight - 2 * kSheetMargin) / height));
    VecAppend(s->clips, {bitmap, {kSheetMargin, kSheetMargin, width * scale, height * scale}, s->page, true, bytes});
    s->bytes += bytes;
    s->pending = len(s->clips) - 1;
    s->dirty = true;
    s->mode = PlacementMode::Ready;
    ShowProblemSheet(win);
}

static Rect CaptureRect(ProblemSheet* s) {
    return Rect::FromXY(s->start, s->end).Intersect(s->pageRect);
}

static LRESULT CALLBACK CaptureWndProc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp) {
    auto* s = (ProblemSheet*)GetWindowLongPtrW(hwnd, GWLP_USERDATA);
    if (msg == WM_NCCREATE) {
        s = (ProblemSheet*)((CREATESTRUCTW*)lp)->lpCreateParams;
        s->capture = hwnd;
        SetWindowLongPtrW(hwnd, GWLP_USERDATA, (LONG_PTR)s);
    }
    if (!s) {
        return DefWindowProcW(hwnd, msg, wp, lp);
    }
    Point p{(short)LOWORD(lp), (short)HIWORD(lp)};
    switch (msg) {
        case WM_PAINT: {
            PAINTSTRUCT ps;
            HDC dc = BeginPaint(hwnd, &ps);
            HDC mem = CreateCompatibleDC(dc);
            HGDIOBJ old = SelectObject(mem, s->backdrop);
            BitBlt(dc, 0, 0, s->canvasRect.dx, s->canvasRect.dy, mem, 0, 0, SRCCOPY);
            SelectObject(mem, old);
            DeleteDC(mem);
            if (s->capturing) {
                Rect r = CaptureRect(s);
                Gdiplus::Graphics g(dc);
                Gdiplus::SolidBrush fill(Gdiplus::Color(32, 105, 88, 222));
                Gdiplus::Pen pen(PaperColor(PaperColors().accent), 1.5f);
                g.FillRectangle(&fill, r.x, r.y, r.dx, r.dy);
                g.DrawRectangle(&pen, r.x, r.y, r.dx, r.dy);
            }
            SetBkMode(dc, OPAQUE);
            SetBkColor(dc, PaperColors().accent);
            SetTextColor(dc, RGB(255, 255, 255));
            RECT hint = {12, 8, s->canvasRect.dx - 12, 34};
            DrawTextW(dc, L"문제 영역을 드래그하세요 · Esc: 취소 · 한 번에 한 페이지 영역 캡처", -1, &hint,
                      DT_SINGLELINE | DT_CENTER | DT_VCENTER);
            EndPaint(hwnd, &ps);
            return 0;
        }
        case WM_ERASEBKGND:
            return 1;
        case WM_LBUTTONDOWN: {
            DisplayModel* dm = s->win->AsFixed();
            if (!dm || s->win->CurrentTab() != s->sourceTab) {
                CloseCapture(s);
                return 0;
            }
            int page = dm->GetPageNoByPoint(p);
            if (page < 1) {
                return 0;
            }
            s->sourcePage = page;
            s->pageRect = dm->CvtToScreen(page, dm->GetEngine()->PageMediabox(page)).Intersect(s->canvasRect);
            s->start = s->end = p;
            s->capturing = true;
            SetCapture(hwnd);
            return 0;
        }
        case WM_MOUSEMOVE:
            if (s->capturing) {
                s->end = p;
                InvalidateRect(hwnd, nullptr, FALSE);
            }
            return 0;
        case WM_LBUTTONUP:
            if (s->capturing) {
                s->end = p;
                Rect r = CaptureRect(s);
                s->capturing = false;
                ReleaseCapture();
                if (r.dx >= kMinCaptureSize && r.dy >= kMinCaptureSize) {
                    CaptureClip(s, r);
                } else {
                    InvalidateRect(hwnd, nullptr, FALSE);
                }
            }
            return 0;
        case WM_CAPTURECHANGED:
            s->capturing = false;
            InvalidateRect(hwnd, nullptr, FALSE);
            return 0;
        case WM_KEYDOWN:
            if (wp == VK_ESCAPE) {
                CloseCapture(s);
            }
            return 0;
        case WM_MOUSEWHEEL:
        case WM_MOUSEHWHEEL:
            return 0;
        case WM_RBUTTONDOWN:
            CloseCapture(s);
            return 0;
        case WM_NCDESTROY:
            s->capture = nullptr;
            s->capturing = false;
            DeleteObject(s->backdrop);
            s->backdrop = nullptr;
            SetWindowLongPtrW(hwnd, GWLP_USERDATA, 0);
            break;
    }
    return DefWindowProcW(hwnd, msg, wp, lp);
}

void StartProblemCapture(MainWindow* win) {
    DisplayModel* dm = win->AsFixed();
    if (!dm || !EngineMupdfIsPdf(dm->GetEngine()) || !HasPermission(Perm::CopySelection) ||
        !dm->GetEngine()->AllowsCopyingText()) {
        return;
    }
    ProblemSheet* s = GetSheet(win);
    if (s->capture) {
        CloseCapture(s);
        return;
    }
    if (s->pending >= 0) {
        ShowProblemSheet(win);
        SheetMessage(s, L"배치 중인 캡처를 먼저 확정하거나 삭제해 주세요.");
        return;
    }
    if (!s->studio) {
        ShowProblemSheet(win);
    }
    s->sourceTab = win->CurrentTab();
    s->sourceEngine = dm->GetEngine();
    s->sourceRotation = dm->GetRotation();
    s->sourceZoom = dm->GetZoomVirtual();
    s->sourceViewport = dm->GetViewPort();
    s->canvasRect = HwndClientRect(win->hwndCanvas);
    HDC dc = GetDC(win->hwndCanvas);
    HDC mem = CreateCompatibleDC(dc);
    s->backdrop = CreateCompatibleBitmap(dc, s->canvasRect.dx, s->canvasRect.dy);
    HGDIOBJ old = SelectObject(mem, s->backdrop);
    PrintWindow(win->hwndCanvas, mem, PW_CLIENTONLY);
    SelectObject(mem, old);
    DeleteDC(mem);
    ReleaseDC(win->hwndCanvas, dc);
    CreateWindowExW(0, kCaptureClass, L"문제 캡처", WS_CHILD | WS_VISIBLE, 0, 0, s->canvasRect.dx, s->canvasRect.dy,
                    win->hwndCanvas, nullptr, GetModuleHandleW(nullptr), s);
    if (!s->capture) {
        DeleteObject(s->backdrop);
        s->backdrop = nullptr;
        return;
    }
    SetFocus(s->capture);
    SetCursor(LoadCursorW(nullptr, IDC_CROSS));
}

bool ProblemSheetTranslate(MSG& msg) {
    if (msg.message < WM_KEYFIRST || msg.message > WM_KEYLAST) {
        return false;
    }
    for (MainWindow* win : gWindows) {
        ProblemSheet* s = win->problemSheet;
        if (!s) {
            continue;
        }
        if (s->capture && msg.hwnd == s->capture) {
            TranslateMessage(&msg);
            DispatchMessageW(&msg);
            return true;
        }
        if (s->workspaceActive && s->studio && msg.message == WM_KEYDOWN && msg.wParam == 'S' &&
            (GetKeyState(VK_CONTROL) & 0x8000) && (IsChild(s->workspace, msg.hwnd) || msg.hwnd == win->hwndCanvas)) {
            SaveSheetProject(s);
            return true;
        }
        if (s->workspaceActive && GetParent(msg.hwnd) == s->workspace && msg.hwnd != s->hwnd) {
            return IsDialogMessageW(s->workspace, &msg) != 0;
        }
        if (!s->hwnd || !IsWindowVisible(s->hwnd) || (msg.hwnd != s->hwnd && !IsChild(s->hwnd, msg.hwnd))) {
            continue;
        }
        if (msg.message == WM_KEYDOWN && msg.wParam == VK_ESCAPE) {
            HideSheet(s);
        } else if (msg.message == WM_KEYDOWN && msg.wParam == VK_DELETE) {
            DeleteSelected(s);
        } else if (msg.message == WM_KEYDOWN && msg.wParam == 'A' && (GetKeyState(VK_CONTROL) & 0x8000)) {
            SelectPage(s);
            SheetChanged(s);
        } else if (!IsDialogMessageW(s->hwnd, &msg)) {
            TranslateMessage(&msg);
            DispatchMessageW(&msg);
        }
        return true;
    }
    return false;
}

bool MaybeSaveProblemSheet(MainWindow* win) {
    ProblemSheet* s = win->problemSheet;
    return !s || MaybeSaveSheetProject(s);
}

void DestroyProblemSheet(MainWindow* win) {
    ProblemSheet* s = win->problemSheet;
    if (!s) {
        return;
    }
    if (s->capture) {
        DestroyWindow(s->capture);
    }
    if (s->hwnd) {
        DestroyWindow(s->hwnd);
    }
    if (s->workspace) {
        DestroyWindow(s->workspace);
    }
    DeleteObject(s->font);
    DeleteObject(s->titleFont);
    str::Free(s->fontName);
    ClearSheetClips(s);
    str::Free(s->projectPath);
    delete s;
    win->problemSheet = nullptr;
}
