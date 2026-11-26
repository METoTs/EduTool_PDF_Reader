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
#include "PageInk.h"
#include "SumatraDialogs.h"
#include "MainWindow.h"
#include "WindowTab.h"
#include "SumatraConfig.h"
#include "DocProperties.h"
#include "PdfCreator.h"
#include "PdfTools.h"
#include "ImageReader.h"
#include "PngOptimizer.h"
#include "Version.h"
#include "resource.h"
#include "Commands.h"
#include "CommandAvailability.h"
#include "Menu.h"
#include "Theme.h"
#include "Toolbar.h"
#include "Canvas.h"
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
constexpr int kSheetBottom = 64;
constexpr WCHAR kSheetClass[] = L"EduToolProblemSheet";
constexpr WCHAR kCaptureClass[] = L"EduToolProblemCapture";
constexpr WCHAR kWorkspaceClass[] = L"EduToolPaperWorkspace";
constexpr int kWorkspaceGap = 28;
constexpr int kWorkspaceRail = 88;
constexpr int kWorkspaceHeader = 92;
constexpr int kWorkspaceFooter = 12;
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
    WorkspaceSearch,
    WorkspaceContents,
    WorkspacePrint,
    WorkspacePresent,
    CaptureTabs,
    CaptureRows,
    CaptureBlank,
    CaptureOpen,
    CaptureUp,
    CaptureDown,
    CaptureDelete,
    CaptureSave,
    CaptureProjectSave,
    CaptureProjectOpen,
    CaptureGrid,
    CaptureGridToggle,
    SheetText,
    SourceAdd,
    SourceReplace,
    SourcePicker,
    ReaderZoom,
    ReaderCapture,
    ReaderColors,
    WorkspaceCompose,
    SheetDuplicate,
    SheetStyle,
    ReaderThumbs,
    ReaderThumbList,
    SheetSaveAs,
    SheetBold,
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

enum class TextKind : u8 {
    Title,
    Body,
    Number
};
struct SheetWords {
    Str text;
    TextKind kind = TextKind::Body;
    int size = 16;
    u8 color = 4;
    bool bold = false;
};

struct SheetClip {
    Gdiplus::Bitmap* bitmap = nullptr;
    RectF rect;
    int page = 0;
    bool selected = false;
    i64 bytes = 0;
    Gdiplus::Bitmap* preview = nullptr;
    SheetWords words;
};

struct BoardCapture {
    Str png;
    Gdiplus::Image* thumbnail;
    BoardState board;
    PageInk* ink = nullptr;
    int sourcePage = 0;
    int number;

    bool IsBlank() const { return sourcePage == 0; }
};

struct CaptureList {
    Vec<BoardCapture> items;
    int nextNumber = 1;
    int selected = -1;
    bool visible = false;
};

static void FreeBoardCapture(BoardCapture& capture) {
    str::Free(capture.png);
    delete capture.thumbnail;
    delete capture.ink;
}

void ClearCaptureList(CaptureList*& list) {
    if (!list) {
        return;
    }
    for (auto& capture : list->items) {
        FreeBoardCapture(capture);
    }
    delete list;
    list = nullptr;
}

struct ProblemSheet {
    MainWindow* win = nullptr;
    HWND hwnd = nullptr;
    HWND workspace = nullptr;
    CaptureList* displayedList = nullptr;
    int displayedCount = -1;
    bool grid = false;
    bool thumbs = false;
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
    HFONT smallFont = nullptr;
    HFONT iconFont = nullptr;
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
    StrVec sources;
    bool sourceProject = false;
};

static LRESULT CALLBACK SheetWndProc(HWND, UINT, WPARAM, LPARAM);
static LRESULT CALLBACK CaptureWndProc(HWND, UINT, WPARAM, LPARAM);
static void CloseCapture(ProblemSheet*);
static LRESULT CALLBACK WorkspaceWndProc(HWND, UINT, WPARAM, LPARAM);
static void LayoutWorkspace(ProblemSheet*);

Color PaperWorkspaceCanvasColor() {
    return ThemeWorkspaceColors().background;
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
    WorkspaceColors c = ThemeWorkspaceColors();
    bool primary = item->CtlID == SheetSave || item->CtlID == SheetConfirm || item->CtlID == WorkspacePresent ||
                   item->CtlID == CaptureSave;
    bool selected = (item->CtlID == WorkspaceReader && !s->studio) || (item->CtlID == WorkspaceStudio && s->studio);
    bool hot = GetPropW(item->hwndItem, L"EduToolHot") != nullptr || (item->itemState & ODS_SELECTED);
    bool projectAction = item->CtlID == SheetProjectOpen || item->CtlID == SheetProjectSave || item->CtlID == SheetSave;
    bool header = projectAction || item->CtlID == WorkspaceReader || item->CtlID == WorkspaceStudio;
    bool rail = item->CtlID == WorkspaceOpen || item->CtlID == WorkspaceSearch || item->CtlID == WorkspaceContents ||
                item->CtlID == WorkspacePrint || item->CtlID == WorkspaceMore;
    bool editTool = item->CtlID >= SheetVertical && item->CtlID <= SheetDelete && item->CtlID != SheetSelectAll;
    COLORREF base = header || rail || editTool ? c.panel : c.background;
    COLORREF fill = primary || selected ? c.accent : hot ? c.soft : rail || header ? base : c.panel;
    COLORREF text = primary || selected || (ThemeUsesHighContrastColors() && (selected || hot)) ? c.onAccent : c.text;
    if (item->itemState & ODS_DISABLED) {
        fill = base;
        text = c.muted;
    }
    Rect r = ToRect(item->rcItem);
    HdcFillRect(item->hDC, r, base);
    COLORREF edge = item->CtlID == SheetCapture ? c.accent : projectAction && !primary ? c.edge : fill;
    if (item->CtlID == SheetCapture && !(item->itemState & ODS_DISABLED)) text = c.accent;
    PaperRoundRect(item->hDC, r, fill, edge, kWorkspaceRadius);
    WCHAR label[80];
    GetWindowTextW(item->hwndItem, label, dimof(label));
    if (rail) {
        const WCHAR* glyph = item->CtlID == WorkspaceOpen       ? L"\xE8E5"
                             : item->CtlID == WorkspaceSearch   ? L"\xE721"
                             : item->CtlID == WorkspaceContents ? L"\xE8FD"
                             : item->CtlID == WorkspacePrint    ? L"\xE749"
                                                                : L"\xE712";
        PaperText(item->hDC, s->iconFont, ToUtf8Temp(glyph), {r.x, r.y + DpiScale(8), r.dx, DpiScale(28)}, text,
                  DT_CENTER);
        r.y += DpiScale(31);
        r.dy -= DpiScale(31);
    }
    const WCHAR* icon = item->CtlID == SheetProjectOpen   ? L"\xE8DA"
                        : item->CtlID == SheetProjectSave ? L"\xE74E"
                        : item->CtlID == SheetSave        ? L"\xE896"
                        : item->CtlID == WorkspaceReader  ? L"\xE8A5"
                        : item->CtlID == WorkspaceStudio  ? L"\xE70F"
                        : item->CtlID == SheetCapture     ? L"\xE710"
                                                          : nullptr;
    if (icon) {
        PaperText(item->hDC, s->iconFont, ToUtf8Temp(icon), {r.x + DpiScale(10), r.y, DpiScale(22), r.dy}, text,
                  DT_CENTER);
        r.x += DpiScale(30);
        r.dx -= DpiScale(36);
    }
    if (item->CtlID == SheetPrevious || item->CtlID == SheetNext) {
        wstr::BufSet(WStr(label, dimof(label)), item->CtlID == SheetPrevious ? WStrL(L"‹") : WStrL(L"›"));
    }
    PaperText(item->hDC, rail ? s->smallFont : s->font, ToUtf8Temp(label), r, text, DT_CENTER);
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
        str::Free(clip.words.text);
    }
    VecReset(s->clips);
    s->bytes = 0;
}

static Gdiplus::Bitmap* RenderSheetWords(const SheetWords& words, SizeF& size) {
    using namespace Gdiplus;
    constexpr float pixelsPerPoint = kCaptureDpi / kPointsPerInch;
    FontFamily family(L"맑은 고딕");
    Font font(&family, words.size * pixelsPerPoint, words.bold ? FontStyleBold : FontStyleRegular, UnitPixel);
    Gdiplus::Bitmap sample(1, 1, PixelFormat32bppPARGB);
    Graphics measure(&sample);
    WStr text = ToWStrTemp(words.text);
    Gdiplus::RectF space(0, 0, (kSheetWidth - 2 * kSheetMargin) * pixelsPerPoint,
                         (kSheetHeight - 2 * kSheetMargin) * pixelsPerPoint);
    Gdiplus::RectF bounds;
    int fitted = 0;
    StringFormat format;
    if (measure.MeasureString(text.s, len(text), &font, space, &format, &bounds, &fitted) != Ok || fitted < len(text))
        return nullptr;
    int w = std::max(1, (int)ceilf(bounds.Width) + 2), h = std::max(1, (int)ceilf(bounds.Height) + 2);
    AutoDelete<Gdiplus::Bitmap> bitmap(new Gdiplus::Bitmap(w, h, PixelFormat32bppPARGB));
    Graphics g(bitmap.o);
    g.Clear(Gdiplus::Color(0, 0, 0, 0));
    g.SetTextRenderingHint(TextRenderingHintAntiAliasGridFit);
    SolidBrush brush(PaperColor(InkStyle::colors[words.color]));
    if (g.DrawString(text.s, len(text), &font, space, &format, &brush) != Ok) {
        return nullptr;
    }
    size = {w / pixelsPerPoint, h / pixelsPerPoint};
    return std::exchange(bitmap.o, nullptr);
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

static bool WriteProjectFile(Str path, ByteWriterLE& out) {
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

// Embed lossless captures so projects remain editable without the source PDF.
static bool WriteSheetProject(ProblemSheet* s, Str path) {
    ByteWriterLE out;
    out.d.Append(kSheetProjectMagic);
    bool hasText = false;
    bool styled = false;
    for (const auto& clip : s->clips) {
        if (!len(clip.words.text)) continue;
        hasText = true;
        styled |= clip.words.bold != (clip.words.kind == TextKind::Title);
    }
    out.Write32(styled ? 4 : s->sourceProject ? 3 : hasText ? 2 : kSheetProjectVersion);
    out.Write32(s->pages);
    out.Write32(s->page);
    out.Write32(len(s->clips));
    for (const SheetClip& clip : s->clips) {
        out.Write32(clip.page);
        WriteSheetFloat(out, clip.rect.x);
        WriteSheetFloat(out, clip.rect.y);
        WriteSheetFloat(out, clip.rect.dx);
        WriteSheetFloat(out, clip.rect.dy);
        if (clip.words.text) {
            if ((i64)out.Size() + 12 + len(clip.words.text) > kMaxProjectFileBytes) return false;
            out.Write32(0);
            out.Write8x2((u8)clip.words.kind, clip.words.color);
            out.Write16((u16)clip.words.size);
            if (styled) out.Write8(clip.words.bold);
            out.Write32(len(clip.words.text));
            out.d.Append(clip.words.text);
            continue;
        }
        Pixmap* px = PixmapFromGdiplus(clip.bitmap);
        Str png = EncodePngFromPixmap(px);
        FreePixmap(px);
        if (!len(png) || (i64)out.Size() + 4 + len(png) > kMaxProjectFileBytes) {
            str::Free(png);
            return false;
        }
        out.Write32(len(png));
        out.d.Append(png);
        str::Free(png);
    }
    if (s->sourceProject || styled) {
        out.Write32(len(s->sources));
        for (Str source : s->sources) {
            out.Write32(len(source));
            out.d.Append(source);
        }
    }
    return out.Size() <= kMaxProjectFileBytes && WriteProjectFile(path, out);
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
    if (!in.IsOk() || (version < kSheetProjectVersion || version > 4) || pages == 0 || pages > kMaxSheetPages ||
        page >= pages || count > (u32)(len(data) - in.Offset()) / kProjectClipHeader) {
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
            r.y + r.dy > kSheetHeight + kSheetCoordTolerance || (!size && version == 1) ||
            size > (u32)(len(data) - in.Offset())) {
            return false;
        }
        if (!size) {
            SheetWords words;
            words.kind = (TextKind)in.UInt8();
            words.color = in.UInt8();
            words.size = in.UInt16LE();
            u8 weight = version == 4 ? in.UInt8() : (u8)(words.kind == TextKind::Title);
            if (weight > 1) return false;
            words.bold = weight != 0;
            u32 n = in.UInt32LE();
            if (!in.IsOk() || (int)words.kind > (int)TextKind::Number || words.color >= dimof(InkStyle::colors) ||
                words.size < 6 || words.size > 96 || !n || n > 8192 || n > (u32)(len(data) - in.Offset()))
                return false;
            Str text(data.s + in.Offset(), (int)n);
            in.Skip((int)n);
            if (memchr(text.s, 0, n) || !MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, text.s, (int)n, nullptr, 0))
                return false;
            words.text = text;
            SizeF natural;
            AutoDelete<Gdiplus::Bitmap> bitmap(RenderSheetWords(words, natural));
            if (!bitmap) return false;
            i64 bytes = (i64)bitmap->GetWidth() * bitmap->GetHeight() * 4;
            if (s->bytes + bytes > kMaxSheetBytes) return false;
            SheetClip clip{bitmap, r, (int)clipPage, false, bytes};
            clip.words = words;
            clip.words.text = str::Dup(text);
            VecAppend(s->clips, clip);
            bitmap.o = nullptr;
            s->bytes += bytes;
            continue;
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
    if (version >= 3) {
        u32 n = in.UInt32LE();
        if (n > (u32)(len(data) - in.Offset()) / 5) return false;
        for (u32 i = 0; i < n; i++) {
            u32 size = in.UInt32LE();
            if (!in.IsOk() || !size || size > 32767 * 4 || size > (u32)(len(data) - in.Offset())) return false;
            Str source(data.s + in.Offset(), (int)size);
            if (memchr(source.s, 0, size) ||
                !MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, source.s, (int)size, nullptr, 0) ||
                !str::EqI(path::GetExtTemp(source), StrL(".pdf")))
                return false;
            s->sources.Append(source);
            in.Skip((int)size);
        }
        s->sourceProject = true;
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
    MessageBoxW(s->win->hwndFrame, text, L"EduTool", MB_OK);
}

static RectF SheetPaper(ProblemSheet* s) {
    Rect client = HwndClientRect(s->hwnd);
    float availableW = (float)std::max(1, client.dx - DpiScale(32));
    int footer = kSheetBottom + (client.dx < DpiScale(360) ? 44 : 0);
    float availableH = (float)std::max(1, client.dy - s->paperTop - DpiScale(footer));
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

static int SheetTextCount(const ProblemSheet* s) {
    int count = 0;
    for (const auto& clip : s->clips)
        if (clip.words.text) count++;
    return count;
}

static int SheetSelectionCount(ProblemSheet* s) {
    int count = 0;
    for (const SheetClip& clip : s->clips) {
        count += clip.page == s->page && clip.selected;
    }
    return count;
}

static void UpdateSheetTools(ProblemSheet* s) {
    int count = SheetSelectionCount(s);
    for (int id : {SheetVertical, SheetHorizontal, SheetSmaller, SheetLarger, SheetDelete}) {
        HWND button = GetDlgItem(s->hwnd, id);
        if (!count && GetFocus() == button) {
            SetFocus(s->hwnd);
        }
        ShowWindow(button, count ? SW_SHOWNA : SW_HIDE);
        EnableWindow(button, count >= ((id == SheetVertical || id == SheetHorizontal) ? 2 : 1));
    }
    ShowWindow(GetDlgItem(s->hwnd, SheetDuplicate), count && s->pending < 0 ? SW_SHOWNA : SW_HIDE);
    const SheetWords* style = nullptr;
    for (const auto& clip : s->clips) {
        if (clip.selected && clip.page == s->page && len(clip.words.text)) style = &clip.words;
    }
    bool editStyle = style && count == 1 && s->pending < 0;
    for (int id : {SheetBold, SheetStyle}) ShowWindow(GetDlgItem(s->hwnd, id), editStyle ? SW_SHOWNA : SW_HIDE);
    if (editStyle) SetWindowTextW(GetDlgItem(s->hwnd, SheetBold), style->bold ? L"굵게 ✓" : L"굵게");
    bool hasClips = false;
    for (const SheetClip& clip : s->clips) {
        hasClips |= clip.page == s->page;
    }
    EnableWindow(GetDlgItem(s->hwnd, SheetSelectAll), hasClips);
}

static void SheetChanged(ProblemSheet* s) {
    if (!s->hwnd) {
        return;
    }
    int textCount = SheetTextCount(s);
    Str textLabel = textCount ? fmt(" · 글 %d", textCount) : Str{};
    TempStr title = fmt("A4 문제 배치 — %d / %d 페이지 · 캡처 %d%s%s", s->page + 1, s->pages, len(s->clips) - textCount,
                        textLabel, s->dirty ? StrL(" *") : StrL(""));
    SetWindowTextW(s->hwnd, ToWStrTemp(title).s);
    UpdateSheetTools(s);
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
    EnableWindow(GetDlgItem(s->workspace, SheetSave), CanAccessDisk() && s->pending < 0);
    EnableWindow(GetDlgItem(s->workspace, SheetProjectSave), s->pending < 0);
    EnableWindow(GetDlgItem(s->workspace, SheetSaveAs), s->pending < 0);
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
        str::Free(clip.words.text);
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
    if (SheetSelectionCount(s) < 2) {
        return;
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

static bool AddSheetPage(PdfCreator& creator, ProblemSheet* s, int page) {
    Vec<PdfPageImage> images;
    for (const SheetClip& clip : s->clips) {
        if (clip.page == page) {
            Str encoded;
            if (clip.words.text) {
                Pixmap* px = PixmapFromGdiplus(clip.bitmap);
                encoded = EncodePngFromPixmap(px);
                FreePixmap(px);
                if (!len(encoded)) {
                    for (auto& image : images) str::Free(image.encoded);
                    return false;
                }
            }
            VecAppend(images, {clip.bitmap, clip.rect, encoded});
        }
    }
    bool ok = creator.AddPageFromImages({kSheetWidth, kSheetHeight}, images);
    for (auto& image : images) str::Free(image.encoded);
    return ok;
}

static TempStr CaptureLabel(const BoardCapture& cap) {
    if (cap.IsBlank()) return fmt("캡처 %d  ·  빈 페이지", cap.number);
    return fmt("캡처 %d  ·  원본 %d쪽", cap.number, cap.sourcePage);
}

static bool AddCapturePage(PdfCreator& creator, const BoardCapture& cap) {
    constexpr float scale = kPointsPerInch / USER_DEFAULT_SCREEN_DPI;
    Rect area = cap.board.limits;
    if (area.IsEmpty()) return false;
    Vec<PdfPageImage> images;
    if (!cap.IsBlank()) {
        Rect pic = cap.board.picture;
        if (pic.IsEmpty() || len(cap.png) == 0) return false;
        RectF bounds{(pic.x - area.x) * scale, (pic.y - area.y) * scale, pic.dx * scale, pic.dy * scale};
        VecAppend(images, {nullptr, bounds, cap.png});
    }
    return creator.AddPageFromImages({area.dx * scale, area.dy * scale}, images, cap.board.BackgroundColor(), cap.ink);
}

static TempStr StageExportPdf(PdfCreator& creator, Str folder) {
    WCHAR temp[MAX_PATH];
    if (!GetTempFileNameW(ToWStrTemp(folder).s, L"edu", 0, temp)) return {};
    TempStr tempPath = ToUtf8Temp(temp);
    creator.SetProperty(DocProp::CreatorApp, StrL(kAppDisplayName));
    if (creator.SaveToFile(tempPath)) return tempPath;
    file::Delete(tempPath);
    return {};
}

static bool WriteExportPdf(PdfCreator& creator, Str dest) {
    TempStr temp = StageExportPdf(creator, path::GetDirTemp(dest));
    if (len(temp) == 0) return false;
    if (file::RenameReplace(dest, temp)) return true;
    file::Delete(temp);
    return false;
}

static TempStr PublishPageFile(Str folder, Str temp, Str prefix, int& number) {
    while (number < INT_MAX) {
        TempStr dest = path::JoinTemp(folder, fmt("%s_%03d.pdf", prefix, ++number));
        if (MoveFileExW(ToWStrTemp(temp).s, ToWStrTemp(dest).s, MOVEFILE_WRITE_THROUGH)) return dest;
        DWORD err = GetLastError();
        if (err != ERROR_FILE_EXISTS && err != ERROR_ALREADY_EXISTS && !dir::Exists(dest)) break;
    }
    return {};
}

static bool SavePageFiles(ProblemSheet* s, const CaptureList* list, const Vec<int>& pages, Str folder) {
    StrVec files;
    for (int page : pages) {
        PdfCreator creator;
        bool ok = list ? AddCapturePage(creator, list->items[page - 1]) : AddSheetPage(creator, s, page - 1);
        if (!ok) break;
        TempStr temp = StageExportPdf(creator, folder);
        if (len(temp) == 0) break;
        files.Append(temp);
    }
    // Publish only after all pages render. Track this export's paths for rollback.
    if (len(files) == len(pages)) {
        int number = 0;
        for (int i = 0; i < len(files); i++) {
            TempStr dest = PublishPageFile(folder, files[i], list ? StrL("캡처") : StrL("문제지"), number);
            if (len(dest) == 0) break;
            files.SetAt(i, dest);
            if (i + 1 == len(files)) return true;
        }
    }
    for (Str file : files) file::Delete(file);
    return false;
}

enum class PdfContents {
    Sheet,
    Captures
};

static TempStr ChooseExportPath(HWND owner, PdfContents contents) {
    bool captures = contents == PdfContents::Captures;
    WCHAR path[MAX_PATH];
    wcscpy_s(path, captures ? L"EduTool_캡처.pdf" : L"EduTool_문제지.pdf");
    OPENFILENAMEW ofn{};
    ofn.lStructSize = sizeof(ofn);
    ofn.hwndOwner = owner;
    ofn.lpstrFile = path;
    ofn.nMaxFile = dimof(path);
    ofn.lpstrFilter = L"PDF 파일 (*.pdf)\0*.pdf\0\0";
    ofn.lpstrDefExt = L"pdf";
    ofn.lpstrTitle = captures ? L"캡처 목록 PDF 저장" : L"A4 문제지 PDF 저장";
    ofn.Flags = OFN_OVERWRITEPROMPT | OFN_PATHMUSTEXIST | OFN_NOCHANGEDIR;
    return GetSaveFileNameW(&ofn) ? ToUtf8Temp(path) : Str{};
}

static void SaveWorkspacePdf(ProblemSheet* s, PdfContents contents) {
    WindowTab* tab = s->win->CurrentTab();
    CaptureList* list = tab ? tab->captureList : nullptr;
    bool captures = contents == PdfContents::Captures;
    if (!CanAccessDisk() || (captures && (!list || !len(list->items)))) return;
    if (!captures && s->pending >= 0) {
        SheetMessage(s, L"배치 중인 캡처의 위치를 ‘배치 확정’으로 먼저 확정해 주세요.");
        return;
    }
    HWND ownerHwnd = s->win->hwndFrame;
    Vec<int> pages;
    Vec<int> numbers;
    StrVec labels;
    if (captures) {
        for (const BoardCapture& cap : list->items) {
            VecAppend(numbers, cap.number);
            labels.Append(fmt("%d.  %s", len(numbers), CaptureLabel(cap)));
        }
    } else {
        for (int i = 1; i <= s->pages; i++) labels.Append(fmt("A4 문제지 %d쪽", i));
    }
    auto output = ChooseCapturePages(ownerHwnd, labels, pages, captures ? L"저장할 캡처 선택" : L"저장할 문제지 선택");
    if (output == CapturePdfOutput::Cancel || !IsWindow(ownerHwnd)) return;
    TempStr dest = output == CapturePdfOutput::Separate
                       ? ChooseCaptureFolder(ownerHwnd, captures ? L"캡처 PDF 저장 폴더" : L"문제지 PDF 저장 폴더")
                       : ChooseExportPath(ownerHwnd, contents);
    if (len(dest) == 0) return;
    MainWindow* owner = FindMainWindowByHwnd(ownerHwnd);
    if (!owner || owner->problemSheet != s || (captures && (owner->CurrentTab() != tab || tab->captureList != list))) {
        return;
    }
    for (int page : pages) {
        if (captures ? page > len(list->items) || list->items[page - 1].number != numbers[page - 1] : page > s->pages) {
            SheetMessage(s, L"목록이 변경되었습니다. 저장할 페이지를 다시 선택해 주세요.");
            return;
        }
    }
    if (output == CapturePdfOutput::Separate) {
        if (!SavePageFiles(s, captures ? list : nullptr, pages, dest))
            SheetMessage(s, L"개별 PDF를 저장하지 못했습니다. 저장 폴더를 확인해 주세요.");
        return;
    }
    for (MainWindow* win : gWindows) {
        for (WindowTab* openTab : win->Tabs()) {
            if (path::IsSame(openTab->filePath, dest)) {
                SheetMessage(s, L"열려 있는 원본 PDF와 다른 이름으로 저장해 주세요.");
                return;
            }
        }
    }
    PdfCreator creator;
    bool ok = true;
    for (int page : pages) {
        ok = captures ? AddCapturePage(creator, list->items[page - 1]) : AddSheetPage(creator, s, page - 1);
        if (!ok) break;
    }
    if (!ok || !WriteExportPdf(creator, dest)) {
        SheetMessage(s, L"PDF를 저장하지 못했습니다. 저장 경로와 파일 사용 여부를 확인해 주세요.");
        return;
    }
    if (!captures) SheetChanged(s);
}

enum class ProjectSave {
    Current,
    As
};

static bool SaveSheetProject(ProblemSheet* s, ProjectSave mode = ProjectSave::Current) {
    if (!CanAccessDisk()) {
        return false;
    }
    if (s->pending >= 0) {
        SheetMessage(s, L"배치 중인 캡처의 위치를 ‘배치 확정’으로 먼저 확정해 주세요.");
        return false;
    }
    Str dest = s->projectPath;
    if (!len(dest) || mode == ProjectSave::As) {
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
        dest = ToUtf8Temp(path);
    }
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
    if (dest.s != s->projectPath.s) str::ReplaceWithCopy(&s->projectPath, dest);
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
                    L"EduTool", MB_YESNOCANCEL | MB_ICONQUESTION);
    return answer == IDNO || (answer == IDYES && SaveSheetProject(s));
}

static void RefreshSources(ProblemSheet* s) {
    HWND box = GetDlgItem(s->workspace, SourcePicker);
    if (!box) return;
    ComboBox_ResetContent(box);
    for (Str path : s->sources) ComboBox_AddString(box, ToWStrTemp(path::GetBaseNameTemp(path)).s);
    WindowTab* tab = s->win->CurrentTab();
    ComboBox_SetCurSel(box, tab ? s->sources.FindI(tab->filePath) : -1);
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
    s->sources = loaded.sources;
    s->sourceProject = loaded.sourceProject;
    auto* tab = s->win->CurrentTab();
    if (!s->sourceProject && tab && str::EqI(path::GetExtTemp(tab->filePath), StrL(".pdf")))
        s->sources.Append(tab->filePath);
    RefreshSources(s);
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

static INT_PTR CALLBACK SheetTextProc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp) {
    if (msg == WM_INITDIALOG) {
        auto* words = (SheetWords*)lp;
        SetWindowLongPtrW(hwnd, DWLP_USER, lp);
        HWND kind = GetDlgItem(hwnd, IDC_TEXT_KIND), color = GetDlgItem(hwnd, IDC_TEXT_COLOR);
        for (auto label : {L"제목", L"본문", L"문항 번호"}) ComboBox_AddString(kind, label);
        for (auto label : {L"빨강", L"파랑", L"초록", L"노랑", L"검정", L"흰색"}) ComboBox_AddString(color, label);
        ComboBox_SetCurSel(kind, (int)words->kind);
        ComboBox_SetCurSel(color, words->color);
        SetDlgItemInt(hwnd, IDC_TEXT_SIZE, words->size, FALSE);
        SendDlgItemMessageW(hwnd, IDC_TEXT_CONTENT, EM_SETLIMITTEXT, 2048, 0);
        SetDlgItemTextW(hwnd, IDC_TEXT_CONTENT, ToWStrTemp(words->text).s);
        return TRUE;
    }
    if (msg != WM_COMMAND) return FALSE;
    auto* words = (SheetWords*)GetWindowLongPtrW(hwnd, DWLP_USER);
    if (LOWORD(wp) == IDCANCEL) {
        EndDialog(hwnd, IDCANCEL);
        return TRUE;
    }
    if (LOWORD(wp) == IDC_TEXT_KIND && HIWORD(wp) == CBN_SELCHANGE) {
        auto kind = (TextKind)ComboBox_GetCurSel((HWND)lp);
        SetDlgItemInt(hwnd, IDC_TEXT_SIZE, kind == TextKind::Title ? 24 : 16, FALSE);
        if (kind == TextKind::Number && !GetWindowTextLengthW(GetDlgItem(hwnd, IDC_TEXT_CONTENT)))
            SetDlgItemTextW(hwnd, IDC_TEXT_CONTENT, L"1.");
        return TRUE;
    }
    if (LOWORD(wp) != IDOK) return FALSE;
    Str text = HwndGetTextTemp(GetDlgItem(hwnd, IDC_TEXT_CONTENT));
    int size = (int)GetDlgItemInt(hwnd, IDC_TEXT_SIZE, nullptr, FALSE);
    if (!len(text) || size < 6 || size > 96) {
        MessageBoxW(hwnd, L"내용과 6~96pt 사이의 크기를 입력하세요.", L"글·번호", MB_OK);
        return TRUE;
    }
    words->text = str::Dup(text);
    words->size = size;
    words->color = (u8)ComboBox_GetCurSel(GetDlgItem(hwnd, IDC_TEXT_COLOR));
    auto kind = (TextKind)ComboBox_GetCurSel(GetDlgItem(hwnd, IDC_TEXT_KIND));
    if (words->kind != kind) words->bold = kind == TextKind::Title;
    words->kind = kind;
    EndDialog(hwnd, IDOK);
    return TRUE;
}

static void ApplySheetWords(ProblemSheet* s, int index, SheetWords words) {
    SizeF size;
    auto* bitmap = RenderSheetWords(words, size);
    i64 bytes = bitmap ? (i64)bitmap->GetWidth() * bitmap->GetHeight() * 4 : 0;
    if (!bitmap || s->bytes + bytes - (index < 0 ? 0 : s->clips[index].bytes) > kMaxSheetBytes) {
        delete bitmap;
        str::Free(words.text);
        SheetMessage(s, L"글이 페이지에 들어가지 않습니다. 내용이나 크기를 줄이세요.");
        return;
    }
    PointF origin{kSheetMargin, kSheetMargin};
    if (index < 0 && words.kind == TextKind::Number)
        for (const auto& clip : s->clips)
            if (clip.page == s->page && clip.selected) {
                origin = {clip.rect.x, clip.rect.y - size.dy};
                break;
            }
    for (auto& clip : s->clips) clip.selected = false;
    if (index < 0) {
        index = len(s->clips);
        VecAppend(s->clips, SheetClip{});
    }
    auto& clip = s->clips[index];
    if (clip.words.text) {
        origin = {clip.rect.x, clip.rect.y};
        float scale = clip.rect.dx / (clip.bitmap->GetWidth() * kPointsPerInch / kCaptureDpi);
        scale = std::min(scale, std::min(kSheetWidth / size.dx, kSheetHeight / size.dy));
        size.dx *= scale;
        size.dy *= scale;
    }
    s->bytes += bytes - clip.bytes;
    delete clip.bitmap;
    delete clip.preview;
    str::Free(clip.words.text);
    clip = {bitmap, {origin.x, origin.y, size.dx, size.dy}, s->page, true, bytes};
    clip.words = words;
    ClampClip(clip.rect);
    s->dirty = true;
    SheetChanged(s);
}

static void EditSheetWords(ProblemSheet* s) {
    if (s->pending >= 0) {
        SheetMessage(s, L"먼저 문제 배치를 확정하세요.");
        return;
    }
    int index = -1;
    for (int i = 0; i < len(s->clips); i++)
        if (s->clips[i].page == s->page && s->clips[i].selected && s->clips[i].words.text) {
            index = i;
            break;
        }
    SheetWords words = index >= 0 ? s->clips[index].words : SheetWords{};
    if (DialogBoxParamW(nullptr, MAKEINTRESOURCEW(IDD_SHEET_TEXT), s->hwnd, SheetTextProc, (LPARAM)&words) != IDOK)
        return;
    ApplySheetWords(s, index, words);
}

static void StyleSheetWords(ProblemSheet* s, int tool) {
    if (s->pending >= 0 || SheetSelectionCount(s) != 1) return;
    int index = 0;
    while (index < len(s->clips) && !(s->clips[index].selected && s->clips[index].page == s->page)) index++;
    if (index == len(s->clips) || !len(s->clips[index].words.text)) return;
    auto words = s->clips[index].words;
    if (tool == SheetBold) {
        words.bold = !words.bold;
        words.text = str::Dup(words.text);
        ApplySheetWords(s, index, words);
        return;
    }
    HMENU menu = CreatePopupMenu();
    enum {
        Smaller = 1,
        Larger,
        FirstColor
    };
    AppendMenuW(menu, MF_STRING | (words.size <= 6 ? MF_GRAYED : 0), Smaller, L"글자 작게 (−2pt)");
    AppendMenuW(menu, MF_STRING | (words.size >= 96 ? MF_GRAYED : 0), Larger, L"글자 크게 (+2pt)");
    AppendMenuW(menu, MF_SEPARATOR, 0, nullptr);
    const WCHAR* colors[] = {L"빨강", L"파랑", L"초록", L"노랑", L"검정", L"흰색"};
    for (int i = 0; i < dimofi(colors); i++)
        AppendMenuW(menu, MF_STRING | (words.color == i ? MF_CHECKED : 0), FirstColor + i, colors[i]);
    RECT r;
    GetWindowRect(GetDlgItem(s->hwnd, SheetStyle), &r);
    int cmd = TrackPopupMenu(menu, TPM_RETURNCMD | TPM_NONOTIFY, r.left, r.bottom, 0, s->hwnd, nullptr);
    DestroyMenu(menu);
    if (!cmd) return;
    if (cmd == Smaller || cmd == Larger)
        words.size = std::clamp(words.size + (cmd == Smaller ? -2 : 2), 6, 96);
    else
        words.color = (u8)(cmd - FirstColor);
    words.text = str::Dup(words.text);
    ApplySheetWords(s, index, words);
}

static void DuplicateSheetClips(ProblemSheet* s) {
    if (s->pending >= 0) return;
    Vec<SheetClip> copies;
    i64 bytes = 0;
    for (auto& clip : s->clips) {
        if (!clip.selected || clip.page != s->page) continue;
        bytes += clip.bytes;
        if (s->bytes + bytes > kMaxSheetBytes) break;
        auto* bmp = clip.bitmap;
        SheetClip copy = clip;
        copy.bitmap = bmp->Clone(0, 0, (INT)bmp->GetWidth(), (INT)bmp->GetHeight(), bmp->GetPixelFormat());
        if (!copy.bitmap || copy.bitmap->GetLastStatus() != Gdiplus::Ok) {
            delete copy.bitmap;
            break;
        }
        copy.preview = nullptr;
        copy.words.text = clip.words.text ? str::Dup(clip.words.text) : Str{};
        copy.rect.x += kSheetGap;
        copy.rect.y += kSheetGap;
        ClampClip(copy.rect);
        VecAppend(copies, copy);
    }
    if (len(copies) != SheetSelectionCount(s)) {
        for (auto& copy : copies) {
            delete copy.bitmap;
            str::Free(copy.words.text);
        }
        SheetMessage(s, L"선택한 항목을 복제할 메모리가 부족합니다.");
        return;
    }
    if (!len(copies)) return;
    for (auto& clip : s->clips) clip.selected = false;
    for (auto& copy : copies) VecAppend(s->clips, copy);
    s->bytes += bytes;
    s->dirty = true;
    SheetChanged(s);
}

static void SheetCommand(ProblemSheet* s, int command) {
    switch (command) {
        case SheetDuplicate:
            DuplicateSheetClips(s);
            break;
        case SheetBold:
        case SheetStyle:
            StyleSheetWords(s, command);
            break;
        case SheetText:
            EditSheetWords(s);
            break;
        case SheetReturn:
            HideSheet(s);
            break;
        case SheetSave:
            SaveWorkspacePdf(s, PdfContents::Sheet);
            break;
        case SheetSaveAs:
        case SheetProjectSave:
            SaveSheetProject(s, command == SheetSaveAs ? ProjectSave::As : ProjectSave::Current);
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
    s->font = CreateFontW(-DpiScale(16), 0, 0, 0, FW_NORMAL, FALSE, FALSE, FALSE, DEFAULT_CHARSET, OUT_DEFAULT_PRECIS,
                          CLIP_DEFAULT_PRECIS, CLEARTYPE_QUALITY, DEFAULT_PITCH | FF_SWISS, face);
    DeleteObject(s->titleFont);
    s->titleFont =
        CreateFontW(-DpiScale(22), 0, 0, 0, FW_BOLD, FALSE, FALSE, FALSE, DEFAULT_CHARSET, OUT_DEFAULT_PRECIS,
                    CLIP_DEFAULT_PRECIS, CLEARTYPE_QUALITY, DEFAULT_PITCH | FF_SWISS, face);
    DeleteObject(s->smallFont);
    s->smallFont =
        CreateFontW(-DpiScale(14), 0, 0, 0, FW_NORMAL, FALSE, FALSE, FALSE, DEFAULT_CHARSET, OUT_DEFAULT_PRECIS,
                    CLIP_DEFAULT_PRECIS, CLEARTYPE_QUALITY, DEFAULT_PITCH | FF_SWISS, face);
    DeleteObject(s->iconFont);
    s->iconFont =
        CreateFontW(-DpiScale(20), 0, 0, 0, FW_NORMAL, FALSE, FALSE, FALSE, DEFAULT_CHARSET, OUT_DEFAULT_PRECIS,
                    CLIP_DEFAULT_PRECIS, CLEARTYPE_QUALITY, DEFAULT_PITCH, L"Segoe MDL2 Assets");
    for (int id = SheetReturn; id <= SourcePicker; id++) {
        SendMessageW(GetDlgItem(s->hwnd, id), WM_SETFONT, (WPARAM)s->font, TRUE);
        SendMessageW(GetDlgItem(s->workspace, id), WM_SETFONT, (WPARAM)s->font, TRUE);
    }
    DeleteObject(old);
}

static void LayoutSheet(ProblemSheet* s) {
    Rect client = HwndClientRect(s->hwnd);
    constexpr int ids[] = {SheetVertical, SheetHorizontal, SheetSmaller, SheetLarger,
                           SheetDelete,   SheetDuplicate,  SheetBold,    SheetStyle};
    constexpr int widths[] = {80, 80, 68, 68, 48, 48, 64, 94};
    static_assert(dimofi(ids) == dimofi(widths));
    int toolStart = std::max(DpiScale(12), (client.dx - DpiScale(578)) / 2);
    int x = toolStart;
    int y = DpiScale(72);
    int height = DpiScale(kWorkspaceControlHeight);
    MoveWindow(GetDlgItem(s->hwnd, SheetText), client.dx - DpiScale(116), DpiScale(49), DpiScale(104), DpiScale(22),
               TRUE);
    MoveWindow(GetDlgItem(s->hwnd, SheetSelectAll), client.dx - DpiScale(98), DpiScale(10), DpiScale(86), height, TRUE);
    for (int i = 0; i < dimofi(widths); i++) {
        int width = DpiScale(widths[i]);
        if (x + width > client.dx - DpiScale(12)) {
            x = DpiScale(12);
            y += DpiScale(44);
        }
        MoveWindow(GetDlgItem(s->hwnd, ids[i]), x, y, width, height, TRUE);
        x += width + DpiScale(4);
    }
    // Reserve the tool row so selecting a problem never moves the paper.
    s->paperTop = y + DpiScale(28);
    y = client.dy - DpiScale(48);
    int navX = client.dx >= DpiScale(480) ? (client.dx - DpiScale(156)) / 2 : DpiScale(12);
    MoveWindow(GetDlgItem(s->hwnd, SheetPrevious), navX, y, DpiScale(38), height, TRUE);
    MoveWindow(GetDlgItem(s->hwnd, SheetNext), navX + DpiScale(118), y, DpiScale(38), height, TRUE);
    int addY = client.dx < DpiScale(360) ? y - DpiScale(44) : y;
    MoveWindow(GetDlgItem(s->hwnd, SheetAddPage), client.dx - DpiScale(144), addY, DpiScale(132), height, TRUE);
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

static Str PaperProjectTitle(ProblemSheet* s) {
    return len(s->projectPath) > 0 ? path::GetBaseNameTemp(s->projectPath) : StrL("새 문제지");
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
    WorkspaceColors colors = ThemeWorkspaceColors();
    HdcFillRect(mem, client, colors.background);

    {
        RectF shadowPaper = SheetPaper(s);
        DrawWorkspacePaperShadow(mem,
                                 {(int)shadowPaper.x, (int)shadowPaper.y, (int)shadowPaper.dx, (int)shadowPaper.dy});
        Gdiplus::Graphics g(mem);

        g.SetInterpolationMode(Gdiplus::InterpolationModeBilinear);
        RectF paper = SheetPaper(s);
        Gdiplus::SolidBrush white(Gdiplus::Color(255, 255, 255));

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
    if (SheetSelectionCount(s) > 0) {
        Rect tools;
        for (int id : {SheetVertical, SheetHorizontal, SheetSmaller, SheetLarger, SheetDelete}) {
            Rect button = ChildPosWithinParent(GetDlgItem(s->hwnd, id));
            tools = tools.IsEmpty() ? button : tools.Union(button);
        }
        tools.Inflate(DpiScale(6), DpiScale(5));
        Rect shadow = tools;
        shadow.Offset(0, DpiScale(2));
        PaperRoundRect(mem, shadow, colors.edge, colors.edge, 12);
        PaperRoundRect(mem, tools, colors.panel, colors.edge, 12);
    }

    HGDIOBJ oldFont = SelectObject(mem, s->font);
    SetBkMode(mem, TRANSPARENT);
    SetTextColor(mem, colors.muted);
    PaperText(mem, s->titleFont, len(s->projectPath) > 0 ? PaperProjectTitle(s) : StrL("문제지 · A4 세로"),
              {DpiScale(24), DpiScale(4), client.dx - DpiScale(134), DpiScale(32)}, colors.text);
    TempStr count = fmt("%d문제 · %d개 선택 · %s", len(s->clips) - SheetTextCount(s), SheetSelectionCount(s),
                        s->dirty ? StrL("저장하지 않은 변경") : StrL("저장됨"));
    PaperText(mem, s->smallFont, count, {DpiScale(24), DpiScale(38), client.dx - DpiScale(146), DpiScale(22)},
              colors.muted);
    if (SheetSelectionCount(s) == 0) {
        PaperText(mem, s->font, StrL("문제를 선택하면 편집 도구가 표시됩니다"),
                  {DpiScale(24), DpiScale(72), client.dx - DpiScale(36), DpiScale(kWorkspaceControlHeight)},
                  colors.muted);
    }
    TempStr pageText = fmt("%d / %d", s->page + 1, s->pages);
    int navX = client.dx >= DpiScale(480) ? (client.dx - DpiScale(156)) / 2 : DpiScale(12);
    RECT footer = {navX + DpiScale(38), client.dy - DpiScale(48), navX + DpiScale(118), client.dy - DpiScale(8)};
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
            SheetButtonCreate(s, SheetDuplicate, L"복제");
            SheetButtonCreate(s, SheetBold, L"굵게");
            SheetButtonCreate(s, SheetStyle, L"글 크기·색");
            SheetButtonCreate(s, SheetText, L"글·번호 편집");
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

static void MovePaperButton(ProblemSheet* s, int id, int x, int y, int width, int height = kWorkspaceControlHeight) {
    MoveWindow(GetDlgItem(s->workspace, id), x, y, DpiScale(width), DpiScale(height), TRUE);
}

static CaptureList* ActiveCaptureList(ProblemSheet* s) {
    WindowTab* tab = s->win->CurrentTab();
    return tab ? tab->captureList : nullptr;
}

static bool InCaptureList(ProblemSheet* s) {
    CaptureList* list = ActiveCaptureList(s);
    return !s->studio && list && list->visible;
}

static BoardBackground NewBoardBackground() {
    CaptureBackgroundMode mode = GetCaptureBackgroundMode();
    bool white = mode == CaptureBackgroundMode::White ||
                 (mode == CaptureBackgroundMode::Follow && gSettings->originalDocumentColors);
    return white ? BoardBackground::White : BoardBackground::Green;
}

static void AppendCapture(ProblemSheet* s, BoardCapture& cap) {
    WindowTab* tab = s->win->CurrentTab();
    if (!tab->captureList) tab->captureList = new CaptureList();
    CaptureList* list = tab->captureList;
    cap.number = list->nextNumber++;
    VecAppend(list->items, cap);
    list->selected = len(list->items) - 1;
    s->displayedList = nullptr;
}

static void AddBlankCapture(ProblemSheet* s) {
    if (!InCaptureList(s)) return;
    BoardCapture cap{};
    cap.board.background = NewBoardBackground();
    cap.board.limits = CaptureBoardLimits(HwndGetFullscreenRect(s->win->hwndFrame).Size());
    AppendCapture(s, cap);
    LayoutWorkspace(s);
    SetFocus(GetDlgItem(s->workspace, s->grid ? CaptureGrid : CaptureRows));
}

static Gdiplus::Image* CaptureThumb(Gdiplus::Bitmap* image) {
    float scale = std::min(1.f, 192.f / std::max(image->GetWidth(), image->GetHeight()));
    return image->GetThumbnailImage(std::max(1U, (UINT)roundf(image->GetWidth() * scale)),
                                    std::max(1U, (UINT)roundf(image->GetHeight() * scale)));
}

static i64 CaptureStorage(int pngBytes, int width, int height, int inkPoints) {
    return sizeof(BoardCapture) + sizeof(PageInk) + (i64)pngBytes + 4LL * width * height +
           (i64)inkPoints * sizeof(InkPoint);
}
constexpr Str kCaptureMagic = StrL("EduToolCaptures");
static bool WriteCaptureProject(const CaptureList& list, Str path) {
    ByteWriterLE out;
    out.d.Append(kCaptureMagic);
    out.Write32(1);
    out.Write32(len(list.items));
    out.Write32(list.selected + 1);
    i64 budget = 0;
    for (const BoardCapture& cap : list.items) {
        PageInk* ink = cap.ink;
        int n = ink ? len(ink->points) : 0;
        int w = cap.thumbnail ? (int)cap.thumbnail->GetWidth() : 0,
            h = cap.thumbnail ? (int)cap.thumbnail->GetHeight() : 0;
        budget += CaptureStorage(len(cap.png), w, h, n);
        if (budget > kMaxProjectFileBytes || (i64)out.Size() + 64 + len(cap.png) + 11LL * n > kMaxProjectFileBytes)
            return false;
        out.Write32(cap.number);
        out.Write32(cap.sourcePage);
        out.Write8((u8)cap.board.background);
        for (Rect r : {cap.board.limits, cap.board.picture}) {
            out.Write32(r.x);
            out.Write32(r.y);
            out.Write32(r.dx);
            out.Write32(r.dy);
        }
        out.Write32(len(cap.png));
        out.d.Append(cap.png);
        InkStyle pen = ink ? ink->pen : InkStyle{};
        out.Write8x2(pen.colorIndex, pen.widthIndex);
        out.Write32(n);
        if (ink)
            for (const auto& pt : ink->points) {
                WriteSheetFloat(out, pt.position.x);
                WriteSheetFloat(out, pt.position.y);
                out.Write8(pt.startsStroke);
                out.Write8x2(pt.style.colorIndex, pt.style.widthIndex);
            }
    }
    return WriteProjectFile(path, out);
}

static bool ReadInkStyle(ByteReader& in, InkStyle& style) {
    style.colorIndex = in.UInt8();
    style.widthIndex = in.UInt8();
    return in.IsOk() && style.colorIndex < dimof(InkStyle::colors) && style.widthIndex < dimof(InkStyle::widths);
}

static bool ParseCaptureProject(CaptureList& list, Str data) {
    if (!str::StartsWith(data, kCaptureMagic)) return false;
    ByteReader in(data);
    in.Skip(len(kCaptureMagic));
    if (in.UInt32LE() != 1) return false;
    u32 count = in.UInt32LE(), selected = in.UInt32LE();
    if (!count || count > (u32)len(data) / 51 || selected > count) return false;
    i64 budget = (i64)count * CaptureStorage(0, 0, 0, 0);
    if (budget > kMaxProjectFileBytes) return false;
    for (u32 i = 0; i < count; i++) {
        BoardCapture* cap = VecAppendBlanks(list.items, 1);
        if (!cap) return false;
        *cap = BoardCapture{};
        cap->number = (int)in.UInt32LE();
        cap->sourcePage = (int)in.UInt32LE();
        int bg = in.UInt8();
        if (cap->number <= 0 || cap->number >= INT_MAX - 1 || cap->sourcePage < 0 || bg > 1) return false;
        list.nextNumber = std::max(list.nextNumber, cap->number + 1);
        cap->board.background = (BoardBackground)bg;
        for (Rect* r : {&cap->board.limits, &cap->board.picture}) {
            r->x = (int)in.UInt32LE();
            r->y = (int)in.UInt32LE();
            r->dx = (int)in.UInt32LE();
            r->dy = (int)in.UInt32LE();
            for (int value : {r->x, r->y, r->dx, r->dy})
                if (value < 0 || value > 65535) return false;
        }
        Rect limits = cap->board.limits, pic = cap->board.picture;
        if (limits.IsEmpty() || (!cap->IsBlank() && (pic.IsEmpty() || pic.Intersect(limits) != pic))) return false;
        u32 bytes = in.UInt32LE();
        if (!in.IsOk() || bytes > (u32)(len(data) - in.Offset()) || cap->IsBlank() != (bytes == 0)) return false;
        if (bytes) {
            Str png(data.s + in.Offset(), (int)bytes);
            FileTypeInfo info = GuessFileInfoFromData(png);
            bool valid = info.ft == FileType::Png && info.hasImageSize && info.imageDx > 0 && info.imageDy > 0 &&
                         (i64)info.imageDx * info.imageDy <= kMaxCapturePixels;
            FreeFileTypeInfo(&info);
            if (!valid) return false;
            AutoDelete<Gdiplus::Bitmap> bitmap(NewGdiplusBitmapFromPixmap(PixmapFromData(png)));
            if (!bitmap) return false;
            cap->thumbnail = CaptureThumb(bitmap);
            cap->png = str::Dup(png);
            if (!cap->thumbnail || !len(cap->png)) return false;
            budget += bytes + 4LL * cap->thumbnail->GetWidth() * cap->thumbnail->GetHeight();
            in.Skip((int)bytes);
        }
        cap->ink = new PageInk();
        if (!ReadInkStyle(in, cap->ink->pen)) return false;
        u32 points = in.UInt32LE();
        budget += (i64)points * sizeof(InkPoint);
        if (budget > kMaxProjectFileBytes || !in.IsOk() || points > (u32)(len(data) - in.Offset()) / 11 ||
            !VecResize(cap->ink->points, (int)points))
            return false;
        for (auto& point : cap->ink->points) {
            point.position.x = ReadSheetFloat(in);
            point.position.y = ReadSheetFloat(in);
            u8 start = in.UInt8();
            point.startsStroke = start == 1;
            if (start > 1 || !isfinite(point.position.x) || !isfinite(point.position.y) ||
                fabsf(point.position.x) > 65535 || fabsf(point.position.y) > 65535 || !ReadInkStyle(in, point.style))
                return false;
        }
        if (points && !cap->ink->points[0].startsStroke) return false;
    }
    list.visible = true;
    list.selected = selected ? (int)selected - 1 : 0;
    return in.IsOk() && in.Offset() == len(data);
}

static void CaptureProject(ProblemSheet* s, int action) {
    if (!CanAccessDisk() || !InCaptureList(s)) return;
    bool save = action == CaptureProjectSave;
    HWND owner = s->win->hwndFrame;
    WindowTab* tab = s->win->CurrentTab();
    WCHAR path[MAX_PATH] = {};
    OPENFILENAMEW ofn{sizeof(ofn)};
    ofn.hwndOwner = owner;
    ofn.lpstrFile = path;
    ofn.nMaxFile = dimof(path);
    ofn.lpstrFilter = L"EduTool 캡처 목록 (*.educap)\0*.educap\0\0";
    ofn.lpstrDefExt = L"educap";
    ofn.lpstrTitle = save ? L"캡처 목록 저장" : L"캡처 목록 불러오기";
    ofn.Flags = OFN_NOCHANGEDIR | OFN_PATHMUSTEXIST | (save ? OFN_OVERWRITEPROMPT : OFN_FILEMUSTEXIST);
    if (!(save ? GetSaveFileNameW(&ofn) : GetOpenFileNameW(&ofn))) return;
    MainWindow* win = FindMainWindowByHwnd(owner);
    if (!win || win->problemSheet != s || win->CurrentTab() != tab || !tab->captureList) return;
    Str dest = ToUtf8Temp(path);
    if (save) {
        if (!str::EqI(path::GetExtTemp(dest), StrL(".educap")) || !WriteCaptureProject(*tab->captureList, dest))
            SheetMessage(s, L"캡처 목록을 .educap 파일로 저장하지 못했습니다.");
        return;
    }
    CaptureList* loaded = new CaptureList();
    file::Mapping mapping;
    bool ok = false;
    if (file::MemoryMap(dest, &mapping)) {
        ok = mapping.size > 0 && mapping.size <= kMaxProjectFileBytes &&
             ParseCaptureProject(*loaded, Str((char*)mapping.data, (int)mapping.size));
        file::MemoryUnmap(&mapping);
    }
    if (!ok)
        SheetMessage(s, L"캡처 목록 파일이 손상되었거나 지원하지 않는 형식입니다.");
    else if (!len(tab->captureList->items) || MessageBoxW(owner, L"현재 캡처 목록을 불러온 목록으로 교체할까요?",
                                                          L"캡처 목록 불러오기", MB_OKCANCEL) == IDOK) {
        win = FindMainWindowByHwnd(owner);
        if (win && win->problemSheet == s && win->CurrentTab() == tab) {
            std::swap(tab->captureList, loaded);
            s->displayedList = nullptr;
            LayoutWorkspace(s);
        }
    }
    ClearCaptureList(loaded);
}

static void EnableCaptureActions(ProblemSheet* s, CaptureList* list) {
    int i = list ? list->selected : -1;
    EnableWindow(GetDlgItem(s->workspace, CaptureProjectOpen), CanAccessDisk());
    EnableWindow(GetDlgItem(s->workspace, CaptureProjectSave), list && len(list->items) && CanAccessDisk());
    EnableWindow(GetDlgItem(s->workspace, CaptureOpen), i >= 0);
    EnableWindow(GetDlgItem(s->workspace, CaptureUp), i > 0);
    EnableWindow(GetDlgItem(s->workspace, CaptureDown), i >= 0 && i + 1 < len(list->items));
    EnableWindow(GetDlgItem(s->workspace, CaptureDelete), i >= 0);
    EnableWindow(GetDlgItem(s->workspace, CaptureSave), list && len(list->items) > 0 && CanAccessDisk());
}

static void FillCaptureRows(ProblemSheet* s, CaptureList* list) {
    HWND rows = GetDlgItem(s->workspace, s->grid ? CaptureGrid : CaptureRows);
    SendMessageW(rows, WM_SETREDRAW, FALSE, 0);
    SendMessageW(rows, LB_RESETCONTENT, 0, 0);
    if (list) {
        for (const auto& cap : list->items) {
            SendMessageW(rows, LB_ADDSTRING, 0, (LPARAM)ToWStrTemp(CaptureLabel(cap)).s);
        }
        SendMessageW(rows, LB_SETCURSEL, list->selected, 0);
    }
    SendMessageW(rows, WM_SETREDRAW, TRUE, 0);
    InvalidateRect(rows, nullptr, TRUE);
    s->displayedList = list;
}

static void PaintCaptureRow(ProblemSheet* s, const DRAWITEMSTRUCT& item) {
    CaptureList* list = ActiveCaptureList(s);
    if (!list || item.itemID >= (UINT)len(list->items)) {
        return;
    }
    const BoardCapture& cap = list->items[item.itemID];
    WorkspaceColors c = ThemeWorkspaceColors();
    bool selected = item.itemState & ODS_SELECTED;
    Rect row = ToRect(item.rcItem);
    HdcFillRect(item.hDC, row, selected ? c.accent : c.panel);
    Rect limits = cap.board.limits;
    Rect pic = cap.board.picture;
    int gap = DpiScale(6);
    float scale = std::min((float)(s->grid ? row.dx - 2 * gap : DpiScale(110)) / limits.dx,
                           (float)(row.dy - 2 * gap - (s->grid ? DpiScale(30) : 0)) / limits.dy);
    Rect board{row.x + gap, row.y + gap, (int)roundf(limits.dx * scale), (int)roundf(limits.dy * scale)};
    if (s->grid) board.x = row.x + (row.dx - board.dx) / 2;
    Rect border = board;
    border.Inflate(1, 1);
    HdcFillRect(item.hDC, border, c.edge);
    HdcFillRect(item.hDC, board, cap.board.BackgroundColor());
    if (cap.thumbnail) {
        Gdiplus::Graphics g(item.hDC);
        g.DrawImage(cap.thumbnail, board.x + (int)roundf((pic.x - limits.x) * scale),
                    board.y + (int)roundf((pic.y - limits.y) * scale), std::max(1, (int)roundf(pic.dx * scale)),
                    std::max(1, (int)roundf(pic.dy * scale)));
    }
    if (cap.ink) DrawBoardInk(item.hDC, board, *cap.ink);
    int indent = DpiScale(128);
    Str source = cap.IsBlank() ? StrL("빈 페이지") : fmt("원본 %d쪽", cap.sourcePage);
    Str bg = cap.board.background == BoardBackground::White ? StrL("화이트보드") : StrL("청칠판");
    Rect label = s->grid ? Rect{row.x + gap, board.Bottom(), row.dx - 2 * gap, row.Bottom() - board.Bottom()}
                         : Rect{row.x + indent, row.y, row.dx - indent, row.dy};
    PaperText(item.hDC, s->grid ? s->smallFont : s->font, fmt("%d · %s · %s", item.itemID + 1, source, bg), label,
              selected ? c.onAccent : c.text);
    if (item.itemState & ODS_FOCUS) {
        DrawFocusRect(item.hDC, &item.rcItem);
    }
}

static void OpenCapture(ProblemSheet* s) {
    CaptureList* list = ActiveCaptureList(s);
    if (!list || list->selected < 0) {
        return;
    }
    for (;;) {
        BoardCapture& cap = list->items[list->selected];
        Gdiplus::Bitmap* image = nullptr;
        if (!cap.IsBlank()) {
            image = NewGdiplusBitmapFromPixmap(PixmapFromData(cap.png));
            if (!image) {
                SheetMessage(s, L"캡처 이미지를 열지 못했습니다.");
                return;
            }
        }
        HWND owner = s->win->hwndFrame;
        BoardState board = cap.board;
        AutoDelete<PageInk> ink(cap.ink ? new PageInk(*cap.ink) : new PageInk());
        int index = list->selected;
        int number = cap.number;
        BoardExit result = ShowCaptureBoard(owner, image, board, *ink, index, len(list->items));
        delete image;
        MainWindow* win = FindMainWindowByHwnd(owner);
        if (result == BoardExit::Failed || !win || win->problemSheet != s || ActiveCaptureList(s) != list ||
            index >= len(list->items) || list->items[index].number != number)
            return;
        auto& saved = list->items[index];
        saved.board = board;
        std::swap(saved.ink, ink.o);
        InvalidateRect(GetDlgItem(s->workspace, s->grid ? CaptureGrid : CaptureRows), nullptr, FALSE);
        if (result == BoardExit::Back) return;
        int next = index + (result == BoardExit::Previous ? -1 : 1);
        if (next < 0 || next >= len(list->items)) return;
        list->selected = next;
        SendDlgItemMessageW(s->workspace, s->grid ? CaptureGrid : CaptureRows, LB_SETCURSEL, next, 0);
        EnableCaptureActions(s, list);
    }
}

static void ChangeCapture(ProblemSheet* s, int action) {
    CaptureList* list = ActiveCaptureList(s);
    if (!list || list->selected < 0) {
        return;
    }
    int i = list->selected;
    if (action == CaptureDelete) {
        FreeBoardCapture(list->items[i]);
        VecRemoveAt(list->items, i);
        list->selected = std::min(i, len(list->items) - 1);
    } else {
        int j = action == CaptureUp ? i - 1 : i + 1;
        if (j < 0 || j >= len(list->items)) {
            return;
        }
        std::swap(list->items[i], list->items[j]);
        list->selected = j;
    }
    FillCaptureRows(s, list);
    LayoutWorkspace(s);
    SetFocus(GetDlgItem(s->workspace, len(list->items) ? (s->grid ? CaptureGrid : CaptureRows) : CaptureTabs));
}

void RefreshPaperWorkspace(MainWindow* win) {
    ProblemSheet* s = win->problemSheet;
    if (!s || !s->workspace) {
        return;
    }
    SetWindowTextW(GetDlgItem(s->workspace, ReaderColors),
                   gSettings->originalDocumentColors ? L"원본 → 청칠판" : L"청칠판 → 원본");
    EnableWindow(GetDlgItem(s->workspace, ReaderColors), win->AsFixed() != nullptr);
    EnableWindow(GetDlgItem(s->workspace, ReaderCapture), CanCaptureProblem(win));
    EnableWindow(GetDlgItem(s->workspace, ReaderZoom), win->AsFixed() != nullptr);
    EnableWindow(GetDlgItem(s->workspace, SheetCapture), CanCaptureProblem(win) && s->pending < 0);
    EnableWindow(GetDlgItem(s->workspace, WorkspacePrevious), win->ctrl && win->ctrl->CurrentPageNo() > 1);
    EnableWindow(GetDlgItem(s->workspace, WorkspaceNext),
                 win->ctrl && win->ctrl->CurrentPageNo() < win->ctrl->PageCount());
    for (int id : {WorkspacePage, WorkspaceFit, WorkspaceZoomIn, WorkspaceZoomOut}) {
        EnableWindow(GetDlgItem(s->workspace, id), win->IsDocLoaded());
    }
    AppCommandCtx ctx = NewAppCommandCtx(win);
    const int controls[] = {WorkspaceOpen, WorkspaceSearch, WorkspaceContents, WorkspacePrint, WorkspacePresent};
    const int commands[] = {CmdOpenFile, CmdFindFirst, CmdToggleBookmarks, CmdPrint, CmdTogglePresentationMode};
    for (int i = 0; i < dimofi(controls); i++) {
        bool enabled = GetCommandVisibility(commands[i], ctx, CommandSurface::Toolbar) == CommandVisibility::Show;
        EnableWindow(GetDlgItem(s->workspace, controls[i]), enabled);
    }
    HWND thumbs = GetDlgItem(s->workspace, ReaderThumbList);
    if (win->ctrl && IsWindowVisible(thumbs) && ListBox_GetCurSel(thumbs) != win->ctrl->CurrentPageNo() - 1)
        ListBox_SetCurSel(thumbs, win->ctrl->CurrentPageNo() - 1);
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
    bool compact = r.dx < DpiScale(s->studio ? 1360 : 1100);
    int top = DpiScale(kWorkspaceHeader + (compact && s->studio ? 54 : 0));
    int height = std::max(1, r.dy - top - DpiScale(kWorkspaceFooter));
    int sourceWidth = s->studio ? std::max(1, (width - gap) / 2) : width;
    s->sourceRect = {left, top, sourceWidth, height};
    s->sheetRect = {left + sourceWidth + gap, top, std::max(1, width - sourceWidth - gap), height};
    s->documentRect = {left + DpiScale(14), top + DpiScale(88), std::max(1, sourceWidth - DpiScale(28)),
                       std::max(1, height - DpiScale(140))};

    int modesX = compact ? DpiScale(162) : (r.dx - DpiScale(540)) / 2;
    MovePaperButton(s, WorkspaceReader, modesX, DpiScale(16), 148, 40);
    MovePaperButton(s, WorkspaceStudio, modesX + DpiScale(152), DpiScale(16), 172, 40);
    const int railIds[] = {WorkspaceOpen, WorkspaceSearch, WorkspaceContents, WorkspacePrint, WorkspaceMore};
    for (int i = 0; i < dimofi(railIds); i++) {
        MovePaperButton(s, railIds[i], DpiScale(8), DpiScale(90 + i * 86), 72, 66);
    }
    int actionX = compact ? left : r.dx - gap - DpiScale(516);
    int actionY = DpiScale(compact ? 80 : 16);
    MovePaperButton(s, SheetProjectOpen, actionX, actionY, 98, 40);
    MovePaperButton(s, SheetProjectSave, actionX + DpiScale(102), actionY, 128, 40);
    MovePaperButton(s, SheetSaveAs, actionX + DpiScale(234), actionY, 138, 40);
    MovePaperButton(s, SheetSave, actionX + DpiScale(376), actionY, 140, 40);
    for (int id : {SheetProjectOpen, SheetProjectSave, SheetSaveAs, SheetSave, SheetCapture}) {
        ShowWindow(GetDlgItem(s->workspace, id), s->studio ? SW_SHOWNA : SW_HIDE);
    }
    int sourceBtn = std::min(DpiScale(86), sourceWidth / 3);
    HWND box = GetDlgItem(s->workspace, SourcePicker);
    MoveWindow(box, left + DpiScale(8), top + DpiScale(4), std::max(1, sourceWidth - 2 * sourceBtn - DpiScale(18)),
               DpiScale(200), TRUE);
    for (int i = 0; i < 2; i++)
        MoveWindow(GetDlgItem(s->workspace, i ? SourceReplace : SourceAdd),
                   left + sourceWidth - (2 - i) * sourceBtn - DpiScale(5), top + DpiScale(2), sourceBtn, DpiScale(30),
                   TRUE);
    for (int id : {SourceAdd, SourceReplace, SourcePicker})
        ShowWindow(GetDlgItem(s->workspace, id), s->studio ? SW_SHOWNA : SW_HIDE);
    WindowTab* sourceTab = s->win->CurrentTab();
    if (s->studio && !ComboBox_GetDroppedState(box))
        ComboBox_SetCurSel(box, sourceTab ? s->sources.FindI(sourceTab->filePath) : -1);
    int controlsY = top + DpiScale(40);
    CaptureList* list = ActiveCaptureList(s);
    bool gallery = InCaptureList(s);
    int count = list ? len(list->items) : 0;
    HWND tabs = GetDlgItem(s->workspace, CaptureTabs);
    if (count != s->displayedCount) {
        TCITEMW item{TCIF_TEXT};
        item.pszText = ToWStrTemp(fmt("캡처 목록 (%d)", count)).s;
        TabCtrl_SetItem(tabs, 1, &item);
        s->displayedCount = count;
    }
    TabCtrl_SetCurSel(tabs, gallery ? 1 : 0);
    MoveWindow(tabs, left + DpiScale(14), top, sourceWidth - DpiScale(28), DpiScale(36), TRUE);
    ShowWindow(tabs, s->studio ? SW_HIDE : SW_SHOWNA);
    int buttonX = s->documentRect.x;
    int buttonY = controlsY;
    for (int id : {CaptureBlank, CaptureOpen, CaptureUp, CaptureDown, CaptureDelete, CaptureSave, CaptureProjectSave,
                   CaptureProjectOpen, CaptureGridToggle}) {
        int buttonWidth = id == CaptureGridToggle                                ? 100
                          : id == CaptureProjectSave || id == CaptureProjectOpen ? 108
                          : id == CaptureOpen                                    ? 120
                          : id == CaptureSave || id == CaptureBlank              ? 90
                                                                                 : 60;
        if (buttonX != s->documentRect.x && buttonX + DpiScale(buttonWidth) > s->documentRect.Right()) {
            buttonX = s->documentRect.x;
            buttonY += DpiScale(40);
        }
        MovePaperButton(s, id, buttonX, buttonY, buttonWidth, 36);
        ShowWindow(GetDlgItem(s->workspace, id), gallery ? SW_SHOWNA : SW_HIDE);
        buttonX += DpiScale(buttonWidth + 4);
    }
    HWND rows = GetDlgItem(s->workspace, s->grid ? CaptureGrid : CaptureRows);
    if (gallery && s->displayedList != list) {
        FillCaptureRows(s, list);
    }
    ShowWindow(GetDlgItem(s->workspace, s->grid ? CaptureRows : CaptureGrid), SW_HIDE);
    if (!gallery) {
        s->displayedList = nullptr;
    }
    int rowsY = s->documentRect.y + buttonY - controlsY;
    int listHeight = std::max(1, s->sourceRect.Bottom() - rowsY - DpiScale(12));
    int itemHeight = DpiScale(s->grid ? 140 : 70);
    SendMessageW(rows, LB_SETITEMHEIGHT, 0, itemHeight);
    if (s->grid) {
        int edge = 2 * GetSystemMetrics(SM_CYEDGE);
        int columns = std::max(1, (s->documentRect.dx - edge) / DpiScale(210));
        int cardWidth = std::max(1, (s->documentRect.dx - edge) / columns);
        SendMessageW(rows, LB_SETCOLUMNWIDTH, cardWidth, 0);
        int lines = (std::max(1, count) - 1) / columns + 1;
        listHeight = (int)std::min<i64>(listHeight, (i64)lines * itemHeight + edge);
    }
    MoveWindow(rows, s->documentRect.x, rowsY, s->documentRect.dx, listHeight, TRUE);
    ShowWindow(rows, gallery && count ? SW_SHOWNA : SW_HIDE);
    EnableCaptureActions(s, list);
    MovePaperButton(s, SheetCapture, left + sourceWidth - DpiScale(144), controlsY, 132, 36);
    int x = s->documentRect.x;
    int y = controlsY;
    for (int id : {ReaderThumbs, ReaderZoom, ReaderCapture, ReaderColors, WorkspaceCompose, WorkspacePresent}) {
        int w = id == WorkspacePresent ? 132 : 106;
        if (x > s->documentRect.x && x + DpiScale(w) > s->documentRect.Right()) {
            x = s->documentRect.x;
            y += DpiScale(40);
        }
        MovePaperButton(s, id, x, y, w, 36);
        ShowWindow(GetDlgItem(s->workspace, id), s->studio || gallery ? SW_HIDE : SW_SHOWNA);
        x += DpiScale(w + 4);
    }
    if (s->studio) {
        MovePaperButton(s, WorkspaceCompose, left + DpiScale(8), controlsY, 96, 36);
        ShowWindow(GetDlgItem(s->workspace, WorkspaceCompose), SW_SHOWNA);
    }
    if (!s->studio && !gallery) {
        s->documentRect.y += y - controlsY;
        s->documentRect.dy = std::max(1, s->documentRect.dy - (y - controlsY));
    }

    int zoomY = r.dy - DpiScale(kWorkspaceFooter + 48);
    int navX = left + std::max(DpiScale(12), (sourceWidth - DpiScale(380)) / 2);
    bool narrowPane = sourceWidth < DpiScale(380);
    int navY = narrowPane ? zoomY - DpiScale(44) : zoomY;
    if (narrowPane) s->documentRect.dy = std::max(1, s->documentRect.dy - DpiScale(44));
    MovePaperButton(s, WorkspacePrevious, navX, navY, 30, 38);
    MovePaperButton(s, WorkspacePage, navX + DpiScale(32), navY, 64, 38);
    MovePaperButton(s, WorkspaceNext, navX + DpiScale(98), navY, 30, 38);
    int zoomX = navX + DpiScale(144);
    if (narrowPane) zoomX = left + std::max(0, (sourceWidth - DpiScale(196)) / 2);
    MovePaperButton(s, WorkspaceZoomOut, zoomX, zoomY, 32, 38);
    MovePaperButton(s, WorkspaceFit, zoomX + DpiScale(36), zoomY, 124, 38);
    MovePaperButton(s, WorkspaceZoomIn, zoomX + DpiScale(164), zoomY, 32, 38);
    for (int id : {WorkspacePrevious, WorkspacePage, WorkspaceNext, WorkspaceZoomOut, WorkspaceFit, WorkspaceZoomIn}) {
        ShowWindow(GetDlgItem(s->workspace, id), gallery ? SW_HIDE : SW_SHOWNA);
    }

    HWND thumbs = GetDlgItem(s->workspace, ReaderThumbList);
    bool showThumbs = s->thumbs && !s->studio && !gallery && s->win->AsFixed();
    if (showThumbs) {
        int w = std::min(DpiScale(132), s->documentRect.dx / 3);
        MoveWindow(thumbs, s->documentRect.x, s->documentRect.y, w, s->documentRect.dy, TRUE);
        SendMessageW(thumbs, LB_SETITEMHEIGHT, 0, DpiScale(116));
        int pages = s->win->ctrl->PageCount();
        if (ListBox_GetCount(thumbs) != pages) SendMessageW(thumbs, LB_SETCOUNT, pages, 0);
        s->documentRect.x += w + DpiScale(5);
        s->documentRect.dx = std::max(1, s->documentRect.dx - w - DpiScale(5));
    }
    ShowWindow(thumbs, showThumbs ? SW_SHOWNA : SW_HIDE);
    RECT canvas = ToRECT(s->documentRect);
    MapWindowPoints(s->workspace, s->win->hwndFrame, (POINT*)&canvas, 2);
    Rect bounds = ToRect(canvas);
    if (ChildPosWithinParent(s->win->hwndCanvas) != bounds) {
        CloseCapture(s);
        SetWindowPos(s->win->hwndCanvas, HWND_TOP, bounds.x, bounds.y, bounds.dx, bounds.dy, SWP_NOACTIVATE);
    }
    // No-document projects still show the sheet; keep the home page out of the source pane.
    ShowWindow(s->win->hwndCanvas, !gallery && s->win->IsDocLoaded() ? SW_SHOWNA : SW_HIDE);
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
    WorkspaceColors c = ThemeWorkspaceColors();
    Rect r = HwndClientRect(s->workspace);
    HdcFillRect(dc, r, c.background);
    HdcFillRect(dc, {0, 0, r.dx, DpiScale(72)}, c.panel);
    HdcFillRect(dc, {0, DpiScale(72), DpiScale(kWorkspaceRail), r.dy - DpiScale(72)}, c.panel);
    PaperText(dc, s->titleFont, StrL("edutool"), {DpiScale(20), DpiScale(12), DpiScale(125), DpiScale(36)}, c.text);
    Rect source = s->sourceRect;
    if (InCaptureList(s)) {
        if (!len(ActiveCaptureList(s)->items)) {
            PaperText(dc, s->font, StrL("빈 페이지를 추가하거나 발표에서 문제를 캡처하세요."), s->documentRect, c.muted,
                      DT_CENTER);
        }
        return;
    }

    if (s->studio) {
        int divider = source.Right() + DpiScale(kWorkspaceGap / 2);
        HdcFillRect(dc, {divider, source.y + DpiScale(76), DpiScale(1), source.dy - DpiScale(130)}, c.edge);
    }
    if (!s->win->IsDocLoaded()) {
        PaperText(dc, s->font, StrL("왼쪽 ‘열기’에서 PDF를 선택하세요"), s->documentRect, c.muted, DT_CENTER);
    }
}

static void SelectSource(ProblemSheet* s, int action) {
    if (!CanAccessDisk() || !s->studio) return;
    if (s->pending >= 0) {
        RefreshSources(s);
        SheetMessage(s, L"먼저 문제 배치를 확정하세요.");
        return;
    }
    HWND owner = s->win->hwndFrame;
    MainWindow* win = s->win;
    int old = win->CurrentTab() ? s->sources.FindI(win->CurrentTab()->filePath) : -1;
    WCHAR file[MAX_PATH] = {};
    if (action == SourcePicker) {
        int sel = ComboBox_GetCurSel(GetDlgItem(s->workspace, SourcePicker));
        if (sel < 0 || sel >= len(s->sources) || sel == old) return;
        WStr path = ToWStrTemp(s->sources[sel]);
        if (len(path) >= dimofi(file)) {
            SheetMessage(s, L"원본 경로가 너무 깁니다.");
            return;
        }
        wcscpy_s(file, path.s);
    } else {
        OPENFILENAMEW ofn{sizeof(ofn)};
        ofn.hwndOwner = owner;
        ofn.lpstrFile = file;
        ofn.nMaxFile = dimof(file);
        ofn.lpstrFilter = L"PDF (*.pdf)\0*.pdf\0\0";
        ofn.lpstrTitle = action == SourceAdd ? L"원본 추가" : L"원본 교체";
        ofn.Flags = OFN_FILEMUSTEXIST | OFN_PATHMUSTEXIST | OFN_NOCHANGEDIR;
        if (!GetOpenFileNameW(&ofn)) return;
    }
    if (FindMainWindowByHwnd(owner) != win || win->problemSheet != s) return;
    if (!str::EqI(path::GetExtTemp(ToUtf8Temp(file)), StrL(".pdf"))) {
        SheetMessage(s, L"PDF 파일을 선택하세요.");
        return;
    }
    CloseCapture(s);
    WindowTab* existing = nullptr;
    for (WindowTab* tab : win->Tabs())
        if (path::IsSame(tab->filePath, ToUtf8Temp(file)) && tab->ctrl) {
            existing = tab;
            break;
        }
    if (existing)
        SelectTabInWindow(existing);
    else {
        LoadArgs args(ToUtf8Temp(file), win);
        args.workspaceTab = true;
        LoadDocument(&args);
    }
    if (FindMainWindowByHwnd(owner) != win || win->problemSheet != s) return;
    WindowTab* tab = win->CurrentTab();
    if (!tab || !win->AsFixed() || !EngineMupdfIsPdf(win->AsFixed()->GetEngine()) ||
        !path::IsSame(tab->filePath, ToUtf8Temp(file))) {
        RefreshSources(s);
        return;
    }
    int found = s->sources.FindI(tab->filePath);
    if (action == SourceReplace && old >= 0 && old != found) {
        if (found < 0)
            s->sources.SetAt(old, tab->filePath);
        else
            s->sources.RemoveAt(old);
    } else if (found < 0)
        s->sources.Append(tab->filePath);
    if (action != SourcePicker) {
        s->sourceProject = true;
        s->dirty = true;
    }
    RefreshSources(s);
    LayoutWorkspace(s);
}

static void DrawPageThumb(ProblemSheet* s, const DRAWITEMSTRUCT& item) {
    int page = (int)item.itemID + 1;
    auto* dm = s->win->AsFixed();
    if (!dm || page < 1 || page > dm->PageCount()) return;
    auto c = ThemeWorkspaceColors();
    Rect r = ToRect(item.rcItem);
    bool selected = item.itemState & ODS_SELECTED;
    HdcFillRect(item.hDC, r, selected ? c.soft : c.panel);
    int labelHeight = DpiScale(22);
    RectF box = dm->GetEngine()->PageMediabox(page);
    if (!box.IsEmpty()) {
        float scale =
            std::max(1, std::min(r.dx - DpiScale(10), r.dy - labelHeight - DpiScale(8))) / std::max(box.dx, box.dy);
        RenderPageArgs args(page, scale, dm->GetRotation(), nullptr, RenderTarget::View);
        Pixmap* px = dm->GetEngine()->RenderPage(args);
        if (px && px->format == PixmapFormat::Native) {
            auto* converted = PixmapCopyAs32bppDIB(px);
            FreePixmap(px);
            px = converted;
        }
        AutoDelete<Gdiplus::Bitmap> bmp(NewGdiplusBitmapFromPixmap(px));
        if (bmp) {
            Gdiplus::Graphics g(item.hDC);
            g.DrawImage(bmp.o, r.x + (r.dx - (int)bmp->GetWidth()) / 2, r.y + DpiScale(4), (int)bmp->GetWidth(),
                        (int)bmp->GetHeight());
        }
    }
    PaperText(item.hDC, s->smallFont, fmt("%d", page), {r.x, r.Bottom() - labelHeight, r.dx, labelHeight}, c.text,
              DT_CENTER);
}

static int ViewOptions(ProblemSheet* s) {
    auto* ctrl = s->win->ctrl;
    if (!ctrl) return 0;
    HMENU menu = CreatePopupMenu();
    auto option = [&](int id, const WCHAR* label, bool checked) {
        AppendMenuW(menu, MF_STRING | (checked ? MF_CHECKED : 0), id, label);
    };
    auto mode = ctrl->GetDisplayMode();
    option(CmdSinglePageView, L"한 페이지", IsSingle(mode));
    option(CmdFacingView, L"두 페이지", IsFacing(mode));
    option(CmdToggleContinuousView, L"연속 보기", IsContinuous(mode));
    AppendMenuW(menu, MF_SEPARATOR, 0, nullptr);
    float zoom = ctrl->GetZoomVirtual();
    option(CmdZoomFitPage, L"페이지 맞춤", zoom == kZoomFitPage);
    option(CmdZoomFitWidth, L"너비 맞춤", zoom == kZoomFitWidth);
    option(CmdZoomFitContent, L"내용 맞춤", zoom == kZoomFitContent);
    RECT r;
    GetWindowRect(GetDlgItem(s->workspace, WorkspaceFit), &r);
    int cmd =
        TrackPopupMenu(menu, TPM_RETURNCMD | TPM_NONOTIFY | TPM_BOTTOMALIGN, r.left, r.top, 0, s->workspace, nullptr);
    DestroyMenu(menu);
    return cmd;
}

static void WorkspaceMenu(ProblemSheet* s) {
    HMENU menu = CreatePopupMenu();

    AppendMenuW(menu, MF_STRING | (gSettings->originalDocumentColors ? MF_CHECKED : 0), CmdOriginalDocumentColors,
                L"원본 색상");
    AppendMenuW(menu, MF_STRING, CmdTogglePretendard, L"글꼴 전환");
    if (HasPermission(Perm::SavePreferences)) {
        AppendMenuW(menu, MF_STRING, CmdOptions, L"설정");
    }
    AppendMenuW(menu, MF_STRING, CmdCommandPalette, L"모든 명령");
    MarkMenuOwnerDraw(menu);
    RECT rect;
    GetWindowRect(GetDlgItem(s->workspace, WorkspaceMore), &rect);
    int cmd = TrackPopupMenu(menu, TPM_RETURNCMD | TPM_NONOTIFY, rect.right, rect.top, 0, s->win->hwndFrame, nullptr);
    FreeMenuOwnerDrawInfoData(menu);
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
            const int ids[] = {
                WorkspaceReader,    WorkspaceStudio,   WorkspaceOpen,     WorkspaceMore, SheetProjectOpen,
                SheetProjectSave,   SheetSave,         WorkspacePrevious, WorkspaceNext, WorkspacePage,
                WorkspaceZoomOut,   WorkspaceZoomIn,   WorkspaceFit,      SheetCapture,  WorkspaceSearch,
                WorkspaceContents,  WorkspacePrint,    WorkspacePresent,  CaptureOpen,   CaptureUp,
                CaptureDown,        CaptureDelete,     CaptureSave,       CaptureBlank,  CaptureProjectSave,
                CaptureProjectOpen, CaptureGridToggle, SourceAdd,         SourceReplace, ReaderZoom,
                ReaderCapture,      ReaderColors,      WorkspaceCompose,  ReaderThumbs,  SheetSaveAs};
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
                                     L"보기·맞춤 ▾",
                                     L"문제 담기",
                                     L"검색",
                                     L"목차",
                                     L"인쇄",
                                     L"전체 화면 발표",
                                     L"칠판에서 열기",
                                     L"위로",
                                     L"아래로",
                                     L"삭제",
                                     L"PDF 저장",
                                     L"빈 페이지",
                                     L"목록 저장",
                                     L"목록 불러오기",
                                     L"격자 보기",
                                     L"원본 추가",
                                     L"원본 교체",
                                     L"영역 확대",
                                     L"캡처 후 이동",
                                     L"보기 색상",
                                     L"페이지 구성",
                                     L"쪽 미리보기",
                                     L"다른 이름으로 저장"};
            for (int i = 0; i < dimofi(ids); i++) {
                PaperButton(s, hwnd, ids[i], labels[i]);
            }
            HWND thumbs = CreateWindowExW(WS_EX_CLIENTEDGE, WC_LISTBOXW, L"페이지 미리보기",
                                          WS_CHILD | WS_VSCROLL | WS_TABSTOP | LBS_NOTIFY | LBS_OWNERDRAWFIXED |
                                              LBS_NODATA | LBS_NOINTEGRALHEIGHT,
                                          0, 0, 0, 0, hwnd, (HMENU)ReaderThumbList, GetModuleHandleW(nullptr), nullptr);
            SendMessageW(thumbs, WM_SETFONT, (WPARAM)s->font, FALSE);
            HWND sourceBox =
                CreateWindowExW(0, WC_COMBOBOXW, L"원본 PDF", WS_CHILD | WS_TABSTOP | CBS_DROPDOWNLIST | WS_VSCROLL, 0,
                                0, 0, 0, hwnd, (HMENU)SourcePicker, GetModuleHandleW(nullptr), nullptr);
            SendMessageW(sourceBox, WM_SETFONT, (WPARAM)s->font, FALSE);
            HINSTANCE instance = GetModuleHandleW(nullptr);
            HWND tabs = CreateWindowExW(0, WC_TABCONTROLW, nullptr, WS_CHILD | WS_TABSTOP, 0, 0, 0, 0, hwnd,
                                        (HMENU)CaptureTabs, instance, nullptr);
            SendMessageW(tabs, WM_SETFONT, (WPARAM)s->font, FALSE);
            TCITEMW tab{TCIF_TEXT};
            tab.pszText = (WCHAR*)L"문서";
            TabCtrl_InsertItem(tabs, 0, &tab);
            tab.pszText = (WCHAR*)L"캡처 목록";
            TabCtrl_InsertItem(tabs, 1, &tab);
            HWND rows = CreateWindowExW(WS_EX_CLIENTEDGE, WC_LISTBOXW, L"캡처 목록",
                                        WS_CHILD | WS_TABSTOP | WS_VSCROLL | LBS_NOTIFY | LBS_OWNERDRAWFIXED |
                                            LBS_HASSTRINGS | LBS_NOINTEGRALHEIGHT,
                                        0, 0, 0, 0, hwnd, (HMENU)CaptureRows, instance, nullptr);
            SendMessageW(rows, WM_SETFONT, (WPARAM)s->font, FALSE);
            HWND grid = CreateWindowExW(WS_EX_CLIENTEDGE, WC_LISTBOXW, L"캡처 격자",
                                        WS_CHILD | WS_TABSTOP | WS_HSCROLL | LBS_MULTICOLUMN | LBS_NOTIFY |
                                            LBS_OWNERDRAWFIXED | LBS_HASSTRINGS | LBS_NOINTEGRALHEIGHT,
                                        0, 0, 0, 0, hwnd, (HMENU)CaptureGrid, instance, nullptr);
            SendMessageW(grid, WM_SETFONT, (WPARAM)s->font, FALSE);
            return 0;
        }
        case WM_NOTIFY: {
            auto* hdr = (NMHDR*)lp;
            if (hdr->idFrom == CaptureTabs && hdr->code == TCN_SELCHANGE) {
                WindowTab* tab = s->win->CurrentTab();
                if (tab) {
                    if (!tab->captureList) tab->captureList = new CaptureList();
                    tab->captureList->visible = TabCtrl_GetCurSel(hdr->hwndFrom) == 1;
                    if (tab->captureList->visible && IsPickingPresentationArea(s->win)) EscapePresentationTool(s->win);
                    LayoutWorkspace(s);
                }
            }
            return 0;
        }
        case WM_COMMAND: {
            int id = LOWORD(wp);
            int cmd = 0;
            switch (id) {
                case SourcePicker:
                    if (HIWORD(wp) != CBN_SELENDOK &&
                        (HIWORD(wp) != CBN_SELCHANGE || ComboBox_GetDroppedState((HWND)lp)))
                        break;
                    [[fallthrough]];
                case SourceAdd:
                case SourceReplace:
                    SelectSource(s, id);
                    break;
                case CaptureGridToggle:
                    s->grid = !s->grid;
                    s->displayedList = nullptr;
                    SetWindowTextW(GetDlgItem(hwnd, id), s->grid ? L"목록 보기" : L"격자 보기");
                    LayoutWorkspace(s);
                    break;
                case CaptureGrid:
                case CaptureRows:
                    if (HIWORD(wp) != LBN_SELCHANGE && HIWORD(wp) != LBN_DBLCLK) break;
                    if (CaptureList* list = ActiveCaptureList(s)) {
                        list->selected = (int)SendMessageW((HWND)lp, LB_GETCURSEL, 0, 0);
                        EnableCaptureActions(s, list);
                        if (HIWORD(wp) == LBN_DBLCLK) OpenCapture(s);
                    }
                    break;
                case CaptureOpen:
                    OpenCapture(s);
                    break;
                case CaptureProjectSave:
                case CaptureProjectOpen:
                    CaptureProject(s, id);
                    break;
                case CaptureBlank:
                    AddBlankCapture(s);
                    break;
                case CaptureSave:
                    SaveWorkspacePdf(s, PdfContents::Captures);
                    break;
                case CaptureUp:
                case CaptureDown:
                case CaptureDelete:
                    ChangeCapture(s, id);
                    break;
                case WorkspaceReader:
                    HideSheet(s);
                    break;
                case WorkspaceStudio:
                    ShowProblemSheet(s->win);
                    break;
                case WorkspaceOpen:
                    cmd = CmdOpenFile;
                    break;
                case WorkspaceSearch:
                    cmd = CmdFindFirst;
                    break;
                case WorkspaceContents:
                    cmd = CmdToggleBookmarks;
                    break;
                case WorkspacePrint:
                    cmd = CmdPrint;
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
                    cmd = ViewOptions(s);
                    break;
                case ReaderThumbs:
                    s->thumbs = !s->thumbs;
                    LayoutWorkspace(s);
                    break;
                case ReaderThumbList:
                    if (HIWORD(wp) == LBN_SELCHANGE && s->win->ctrl) {
                        int page = ListBox_GetCurSel((HWND)lp) + 1;
                        if (page > 0 && page <= s->win->ctrl->PageCount()) s->win->ctrl->GoToPage(page, true);
                        SetFocus(s->win->hwndCanvas);
                    }
                    break;
                case WorkspaceCompose: {
                    StrVec paths;
                    if (s->studio && len(s->sources)) {
                        for (Str source : s->sources) paths.Append(source);
                    } else if (auto* tab = s->win->CurrentTab(); tab && s->win->AsFixed())
                        paths.Append(tab->filePath);
                    ShowPageComposer(s->win, paths);
                    break;
                }
                case ReaderColors:
                    cmd = CmdOriginalDocumentColors;
                    break;
                case ReaderCapture:
                case ReaderZoom:
                    StartPagePick(s->win, id == ReaderCapture ? PresentationPick::Capture : PresentationPick::Zoom);
                    break;
                case WorkspacePresent:
                    cmd = CmdTogglePresentationMode;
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
            if (wp == ReaderThumbList) {
                DrawPageThumb(s, *(DRAWITEMSTRUCT*)lp);
                return TRUE;
            }
            if (wp == CaptureRows || wp == CaptureGrid) {
                PaintCaptureRow(s, *(DRAWITEMSTRUCT*)lp);
                return TRUE;
            }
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
    if (IsPickingPresentationArea(win)) EscapePresentationTool(win);
    s->studio = true;
    GetPaperWorkspace(win);
    WindowTab* source = win->CurrentTab();
    if (source && !len(s->sources) && str::EqI(path::GetExtTemp(source->filePath), StrL(".pdf")))
        s->sources.Append(source->filePath);
    RefreshSources(s);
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

bool CanCaptureProblem(MainWindow* win) {
    DisplayModel* dm = win->AsFixed();
    return dm && EngineMupdfIsPdf(dm->GetEngine()) && HasPermission(Perm::CopySelection) &&
           dm->GetEngine()->AllowsCopyingText();
}

static Gdiplus::Bitmap* RenderProblemCrop(DisplayModel* dm, int page, RectF crop, float zoom) {
    RenderPageArgs args(page, zoom, dm->GetRotation(), &crop, RenderTarget::Export);
    Pixmap* px = dm->GetEngine()->RenderPage(args);
    if (px && px->format == PixmapFormat::Native) {
        Pixmap* converted = PixmapCopyAs32bppDIB(px);
        FreePixmap(px);
        px = converted;
    }
    return NewGdiplusBitmapFromPixmap(px);
}

void ShowProblemOnBoard(MainWindow* win, int page, Rect area) {
    if (!CanCaptureProblem(win) || area.IsEmpty()) {
        return;
    }
    DisplayModel* dm = win->AsFixed();
    RectF crop = dm->CvtFromScreen(area, page).Intersect(dm->GetEngine()->PageMediabox(page));
    if (crop.IsEmpty()) {
        return;
    }
    // Render enough detail to fill the projector even when the source problem looks small.
    Rect screen = HwndGetFullscreenRect(win->hwndFrame);
    float fit = std::min((float)screen.dx / area.dx, (float)screen.dy / area.dy);
    float maxScale = sqrtf((float)kMaxCapturePixels / area.dx / area.dy);
    auto* image = RenderProblemCrop(dm, page, crop, dm->GetZoomReal(page) * std::min(fit, maxScale));
    if (!image) {
        MessageBoxW(win->hwndFrame, L"선택한 영역을 캡처하지 못했습니다.", L"EduTool", MB_OK);
        return;
    }
    HWND owner = win->hwndFrame;
    WindowTab* source = win->CurrentTab();
    BoardCapture cap{};
    AutoDelete<PageInk> ink(new PageInk());
    cap.board.background = NewBoardBackground();
    int index = source->captureList ? len(source->captureList->items) : 0;
    BoardExit result = ShowCaptureBoard(owner, image, cap.board, *ink, index, index + 1);
    if (result != BoardExit::Failed && FindMainWindowByHwnd(owner) == win && win->CurrentTab() == source) {
        // Keep a lossless crop and a small preview while the document is open.
        Pixmap* px = PixmapFromGdiplus(image);
        cap.png = EncodePngFromPixmap(px);
        FreePixmap(px);
        if (len(cap.png)) {
            cap.thumbnail = CaptureThumb(image);
            cap.sourcePage = page;
            std::swap(cap.ink, ink.o);
            auto* sheet = GetSheet(win);
            AppendCapture(sheet, cap);
            if (result == BoardExit::Previous && source->captureList->selected > 0) {
                source->captureList->selected--;
                OpenCapture(sheet);
            }
        } else {
            MessageBoxW(owner, L"캡처 이미지를 목록에 보관하지 못했습니다.", L"EduTool", MB_OK);
        }
    }
    delete image;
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
    Gdiplus::Bitmap* bitmap = RenderProblemCrop(dm, s->sourcePage, crop, zoom);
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
                Gdiplus::Pen pen(PaperColor(ThemeWorkspaceColors().accent), 1.5f);
                g.FillRectangle(&fill, r.x, r.y, r.dx, r.dy);
                g.DrawRectangle(&pen, r.x, r.y, r.dx, r.dy);
            }
            SetBkMode(dc, OPAQUE);
            SetBkColor(dc, ThemeWorkspaceColors().accent);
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
    if (!CanCaptureProblem(win)) {
        return;
    }
    DisplayModel* dm = win->AsFixed();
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
            (GetKeyState(VK_CONTROL) & 0x8000) &&
            (IsChild(s->workspace, msg.hwnd) || msg.hwnd == win->hwndFrame || msg.hwnd == win->hwndCanvas)) {
            SaveSheetProject(s, (GetKeyState(VK_SHIFT) & 0x8000) ? ProjectSave::As : ProjectSave::Current);
            return true;
        }
        if (s->workspaceActive && GetParent(msg.hwnd) == s->workspace && msg.hwnd != s->hwnd) {
            if (msg.wParam == VK_F5) return false;
            if (msg.message == WM_KEYDOWN && msg.wParam == VK_RETURN &&
                msg.hwnd == GetDlgItem(s->workspace, s->grid ? CaptureGrid : CaptureRows)) {
                OpenCapture(s);
                return true;
            }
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
    DeleteObject(s->smallFont);
    DeleteObject(s->iconFont);
    str::Free(s->fontName);
    ClearSheetClips(s);
    str::Free(s->projectPath);
    delete s;
    win->problemSheet = nullptr;
}
