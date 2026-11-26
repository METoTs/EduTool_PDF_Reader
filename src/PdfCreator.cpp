/* Copyright 2022 the SumatraPDF project authors (see AUTHORS file).
   License: GPLv3 */

#include "base/Base.h"
#include "base/Pixmap.h"
#include "base/Win.h"
#include "base/GdiPlusUtil.h"

extern "C" {
#include <mupdf/pdf.h>
}

#include "gui/UIModels.h"

#include "DocProperties.h"
#include "DocController.h"
#include "EngineBase.h"
#include "Annotation.h"
#include "ImageReader.h"
#include "PageInk.h"
#include "PdfCreator.h"

// EngineImages.cpp — avoid including EngineAll.h (needs full FileType for defaults)
Str EngineImagesGetImageData(EngineBase*, int pageNo);

static Str gPdfProducer;

// this name is included in all saved PDF files
void PdfCreator::SetProducerName(Str name) {
    if (!str::Eq(gPdfProducer, name)) {
        gPdfProducer = str::Dup(GetPermArena(), name);
    }
}

// TODO: the resulting pdf is big, even though we tell it to compress images
// maybe encode bitmaps to *.png or .jp2 and use AddPageFromImageData
static fz_image* render_to_pixmap(fz_context* ctx, HBITMAP hbmp, Size size) {
    int w = size.dx;
    int h = size.dy;
    int stride = (((w * 3) + 3) / 4) * 4;

    size_t totalSize = (size_t)stride * (size_t)h;
    u8* data = (u8*)fz_malloc(ctx, totalSize);
    if (!data) {
        fz_throw(ctx, FZ_ERROR_GENERIC, "render_to_pixmap: failed to allocate %d bytes", stride * h);
    }

    BITMAPINFO bmi{};
    bmi.bmiHeader.biSize = sizeof(bmi.bmiHeader);
    bmi.bmiHeader.biWidth = w;
    bmi.bmiHeader.biHeight = -h;
    bmi.bmiHeader.biPlanes = 1;
    bmi.bmiHeader.biBitCount = 24;
    bmi.bmiHeader.biCompression = BI_RGB;

    HDC hDC = GetDC(nullptr);
    int res = GetDIBits(hDC, hbmp, 0, h, data, &bmi, DIB_RGB_COLORS);
    ReleaseDC(nullptr, hDC);
    if (res == 0) {
        fz_free(ctx, data);
        fz_throw(ctx, FZ_ERROR_GENERIC, "GetDIBits failed");
    }

    // convert BGR to RGB without padding (fz_new_pixmap_with_data handles stride)
    u8 r, b;
    for (int y = 0; y < h; y++) {
        u8* d = data + ((size_t)y * stride);
        for (int x = 0; x < w; x++) {
            b = d[0];
            // gree in the middle, stays in place
            r = d[2];
            d[0] = r;
            // gree in the middle, stays in place
            d[2] = b;
            d += 3;
        }
    }

    fz_color_params cp = fz_default_color_params;
    fz_colorspace* cs = fz_device_rgb(ctx);
    fz_image* img = nullptr;
    fz_var(img);

    fz_try(ctx) {
        fz_pixmap* pix = fz_new_pixmap_with_data(ctx, cs, w, h, nullptr, 0, stride, data);
        pix->flags |= FZ_PIXMAP_FLAG_FREE_SAMPLES;
        img = fz_new_image_from_pixmap(ctx, pix, nullptr);
        fz_drop_pixmap(ctx, pix);
    }
    fz_catch(ctx) {
        fz_report_error(ctx);
        fz_rethrow(ctx);
    }
    return img;
}

PdfCreator::PdfCreator() {
    // fz_new_context_windows() routes mupdf warnings / errors to log()
    ctx = fz_new_context_windows(kFzStoreUnlimited);
    if (!ctx) {
        return;
    }

    fz_try(ctx) {
        doc = pdf_create_document(ctx);
    }
    fz_catch(ctx) {
        fz_report_error(ctx);
        doc = nullptr;
    }
}

PdfCreator::~PdfCreator() {
    pdf_drop_document(ctx, doc);
    fz_flush_warnings(ctx);
    fz_drop_context_windows(ctx);
}

__unused static pdf_obj* add_image_res(fz_context* ctx, pdf_document* doc, pdf_obj* resources, Str name,
                                       fz_image* image) {
    pdf_obj *subres, *ref;

    subres = pdf_dict_get(ctx, resources, PDF_NAME(XObject));
    if (!subres) {
        subres = pdf_new_dict(ctx, doc, 10);
        pdf_dict_put_drop(ctx, resources, PDF_NAME(XObject), subres);
    }

    ref = pdf_add_image(ctx, doc, image);
    pdf_dict_puts(ctx, subres, name.s, ref);
    pdf_drop_obj(ctx, ref);
    return ref;
}

// based on create_page in pdfcreate.c
bool PdfCreator::AddPageFromFzImage(fz_image* image, float imgDpi) const {
    ReportIf(!ctx || !doc);
    if (!ctx || !doc) {
        return false;
    }

    pdf_obj* resources = nullptr;
    fz_buffer* contents = nullptr;
    fz_device* dev = nullptr;

    fz_var(contents);
    fz_var(resources);
    fz_var(dev);

    bool ok = true;
    fz_var(ok);
    fz_try(ctx) {
        float zoom = 1.0f;
        if (imgDpi > 0) {
            zoom = 72.0f / imgDpi;
        }
        fz_matrix ctm = {(float)image->w * zoom, 0, 0, (float)image->h * zoom, 0, 0};
        fz_rect bounds = fz_unit_rect;
        bounds = fz_transform_rect(bounds, ctm);

        dev = pdf_page_write(ctx, doc, bounds, &resources, &contents);
        fz_fill_image(ctx, dev, image, ctm, 1.0f, fz_default_color_params);
        fz_drop_device(ctx, dev);
        dev = nullptr;

        pdf_obj* page = pdf_add_page(ctx, doc, bounds, 0, resources, contents);
        pdf_insert_page(ctx, doc, -1, page);
        pdf_drop_obj(ctx, page);
    }
    fz_always(ctx) {
        pdf_drop_obj(ctx, resources);
        fz_drop_buffer(ctx, contents);
        fz_drop_device(ctx, dev);
    }
    fz_catch(ctx) {
        ok = false;
        fz_report_error(ctx);
    }
    return ok;
}

static void PdfRgb(Color c, float (&rgb)[3]) {
    rgb[0] = GetRValue(c) / 255.f;
    rgb[1] = GetGValue(c) / 255.f;
    rgb[2] = GetBValue(c) / 255.f;
}

static void AddInkDot(fz_context* ctx, fz_path* dots, PointF p, float r) {
    // Four cubic quarter-circles form a filled pen tap.
    float k = 0.55228475f * r;
    fz_moveto(ctx, dots, p.x + r, p.y);
    fz_curveto(ctx, dots, p.x + r, p.y + k, p.x + k, p.y + r, p.x, p.y + r);
    fz_curveto(ctx, dots, p.x - k, p.y + r, p.x - r, p.y + k, p.x - r, p.y);
    fz_curveto(ctx, dots, p.x - r, p.y - k, p.x - k, p.y - r, p.x, p.y - r);
    fz_curveto(ctx, dots, p.x + k, p.y - r, p.x + r, p.y - k, p.x + r, p.y);
    fz_closepath(ctx, dots);
}

static void WriteInkStroke(fz_context* ctx, fz_device* dev, const PageInk& ink, SizeF size, int start, int end) {
    InkStyle style = ink.points[start].style;
    PointF p = ink.At(start, size);
    float rgb[3];
    PdfRgb(style.PenColor(), rgb);
    fz_path* path = fz_new_path(ctx);
    fz_stroke_state* stroke = nullptr;
    fz_var(stroke);
    fz_try(ctx) {
        if (end == start + 1) {
            AddInkDot(ctx, path, p, style.Width(size) / 2);
            fz_fill_path(ctx, dev, path, 0, fz_identity, fz_device_rgb(ctx), rgb, 1, fz_default_color_params);
        } else {
            fz_moveto(ctx, path, p.x, p.y);
            for (int i = start + 1; i < end; i++) {
                p = ink.At(i, size);
                fz_lineto(ctx, path, p.x, p.y);
            }
            stroke = fz_new_stroke_state(ctx);
            stroke->linewidth = style.Width(size);
            stroke->start_cap = stroke->end_cap = FZ_LINECAP_ROUND;
            stroke->linejoin = FZ_LINEJOIN_ROUND;
            fz_stroke_path(ctx, dev, path, stroke, fz_identity, fz_device_rgb(ctx), rgb, 1, fz_default_color_params);
        }
    }
    fz_always(ctx) {
        fz_drop_path(ctx, path);
        fz_drop_stroke_state(ctx, stroke);
    }
    fz_catch(ctx) {
        fz_rethrow(ctx);
    }
}

// Page dimensions and image positions are PDF points, measured from the top left.
bool PdfCreator::AddPageFromImages(SizeF size, const Vec<PdfPageImage>& images, Color background, const PageInk* ink) {
    if (!ctx || !doc || size.dx <= 0 || size.dy <= 0) {
        return false;
    }
    pdf_obj* resources = nullptr;
    pdf_obj* page = nullptr;
    fz_buffer* contents = nullptr;
    fz_device* dev = nullptr;
    fz_image* image = nullptr;
    HBITMAP hbmp = nullptr;
    fz_path* path = nullptr;
    fz_buffer* encoded = nullptr;
    bool ok = true;
    fz_var(resources);
    fz_var(page);
    fz_var(contents);
    fz_var(dev);
    fz_var(image);
    fz_var(hbmp);
    fz_var(path);
    fz_var(encoded);
    fz_var(ok);
    fz_try(ctx) {
        fz_rect bounds = {0, 0, size.dx, size.dy};
        dev = pdf_page_write(ctx, doc, bounds, &resources, &contents);
        if (background != kColorUnset) {
            float rgb[3];
            PdfRgb(background, rgb);
            path = fz_new_path(ctx);
            fz_rectto(ctx, path, 0, 0, size.dx, size.dy);
            fz_fill_path(ctx, dev, path, 0, fz_identity, fz_device_rgb(ctx), rgb, 1, fz_default_color_params);
            fz_drop_path(ctx, path);
            path = nullptr;
        }
        for (const PdfPageImage& placement : images) {
            if (placement.encoded) {
                encoded = fz_new_buffer_from_copied_data(ctx, (const u8*)placement.encoded.s, len(placement.encoded));
                image = fz_new_image_from_buffer(ctx, encoded);
                fz_drop_buffer(ctx, encoded);
                encoded = nullptr;
            } else {
                auto* bmp = placement.bitmap;
                if (!bmp || bmp->GetHBITMAP((Gdiplus::ARGB)Gdiplus::Color::White, &hbmp) != Gdiplus::Ok) {
                    fz_throw(ctx, FZ_ERROR_GENERIC, "Cannot read sheet image");
                }
                image = render_to_pixmap(ctx, hbmp, Size((int)bmp->GetWidth(), (int)bmp->GetHeight()));
                DeleteObject(hbmp);
                hbmp = nullptr;
            }
            RectF r = placement.bounds;
            fz_matrix ctm = {r.dx, 0, 0, r.dy, r.x, r.y};
            fz_fill_image(ctx, dev, image, ctm, 1.0f, fz_default_color_params);
            fz_drop_image(ctx, image);
            image = nullptr;
        }
        if (ink) {
            for (int start = 0; start < len(ink->points);) {
                int end = ink->StrokeEnd(start);
                WriteInkStroke(ctx, dev, *ink, size, start, end);
                start = end;
            }
        }
        fz_close_device(ctx, dev);
        page = pdf_add_page(ctx, doc, bounds, 0, resources, contents);
        pdf_insert_page(ctx, doc, -1, page);
    }
    fz_always(ctx) {
        if (hbmp) {
            DeleteObject(hbmp);
        }
        fz_drop_path(ctx, path);
        fz_drop_buffer(ctx, encoded);
        fz_drop_image(ctx, image);
        fz_drop_device(ctx, dev);
        pdf_drop_obj(ctx, page);
        pdf_drop_obj(ctx, resources);
        fz_drop_buffer(ctx, contents);
    }
    fz_catch(ctx) {
        fz_report_error(ctx);
        ok = false;
    }
    return ok;
}

static bool AddPageFromHBITMAP(PdfCreator* c, HBITMAP hbmp, Size size, float imgDpi) {
    if (!c->ctx || !c->doc) {
        return false;
    }

    bool ok = false;
    fz_var(ok);
    fz_try(c->ctx) {
        fz_image* image = render_to_pixmap(c->ctx, hbmp, size);
        ok = c->AddPageFromFzImage(image, imgDpi);
        fz_drop_image(c->ctx, image);
    }
    fz_catch(c->ctx) {
        fz_report_error(c->ctx);
        return false;
    }
    return ok;
}

bool PdfCreator::AddPageFromGdiplusBitmap(Gdiplus::Bitmap* bmp, float imgDpi) {
    HBITMAP hbmp;
    if (bmp->GetHBITMAP((Gdiplus::ARGB)Gdiplus::Color::White, &hbmp) != Gdiplus::Ok) {
        return false;
    }
    if (!(bool)imgDpi) {
        imgDpi = bmp->GetHorizontalResolution();
    }
    bool ok = AddPageFromHBITMAP(this, hbmp, Size((int)bmp->GetWidth(), (int)bmp->GetHeight()), imgDpi);
    DeleteObject(hbmp);
    return ok;
}

bool PdfCreator::AddPageFromImageData(Str data, float imgDpi) const {
    ReportIf(!ctx || !doc);
    if (!ctx || !doc || len(data) == 0) {
        return false;
    }

    fz_image* img = nullptr;
    fz_var(img);

    fz_try(ctx) {
        fz_buffer* buf = fz_new_buffer_from_copied_data(ctx, (u8*)data.s, (size_t)data.len);
        img = fz_new_image_from_buffer(ctx, buf);
    }
    fz_catch(ctx) {
        fz_report_error(ctx);
        img = nullptr;
    }
    if (!img) {
        return false;
    }
    bool ok = AddPageFromFzImage(img, imgDpi);
    fz_drop_image(ctx, img);
    return ok;
}

// @gen-start docprop-pdfcreator
// clang-format off
static SeqStrNum pdfCreatorPropsMap =
    "Title\0" "\x02"
    "Author\0" "\x04"
    "Subject\0" "\x08"
    "Copyright\0" "\x06"
    "CreationDate\0" "\x0a"
    "ModDate\0" "\x0c"
    "Creator\0" "\x0e"
    "Producer\0" "\x16"
    "\0";
// clang-format on
// @gen-end docprop-pdfcreator

bool PdfCreator::SetProperty(DocProp prop, Str value) const {
    if (!ctx || !doc) {
        return false;
    }

    Str name = SeqStrNumStrByNumber(pdfCreatorPropsMap, (i64)prop);
    if (len(name) == 0) {
        return false;
    }

    fz_try(ctx) {
        pdf_obj* info = pdf_dict_get(ctx, pdf_trailer(ctx, doc), PDF_NAME(Info));
        if (!info) {
            info = pdf_new_dict(ctx, doc, 8);
            pdf_dict_put(ctx, pdf_trailer(ctx, doc), PDF_NAME(Info), info);
            pdf_drop_obj(ctx, info);
        }

        // TODO: not sure if pdf_new_text_string() handles utf8
        pdf_obj* valobj = pdf_new_text_string(ctx, CStrTemp(value));
        pdf_dict_puts_drop(ctx, info, name.s, valobj);
    }
    fz_catch(ctx) {
        fz_report_error(ctx);
        return false;
    }
    return true;
}

// clang-format off
static const DocProp propsToCopy[] = {
    DocProp::Title,
    DocProp::Author,
    DocProp::Subject,
    DocProp::Copyright,
    DocProp::ModificationDate,
    DocProp::CreatorApp,
};
// clang-format on

bool PdfCreator::CopyProperties(EngineBase* engine) const {
    bool ok;
    for (DocProp prop : propsToCopy) {
        TempStr value = engine->GetPropertyTemp(prop);
        if (value) {
            ok = SetProperty(prop, value);
            if (!ok) {
                return false;
            }
        }
    }
    return true;
}

const pdf_write_options pdf_default_write_options2 = {
    0,  /* do_incremental */
    0,  /* do_pretty */
    0,  /* do_ascii */
    0,  /* do_compress */
    0,  /* do_compress_images */
    0,  /* do_compress_fonts */
    0,  /* do_decompress */
    0,  /* do_garbage */
    0,  /* do_linear */
    0,  /* do_clean */
    0,  /* do_sanitize */
    0,  /* do_appearance */
    0,  /* do_encrypt */
    0,  /* dont_regenerate_id */
    ~0, /* permissions */
    "", /* opwd_utf8[128] */
    "", /* upwd_utf8[128] */
};

bool PdfCreator::SaveToFile(Str filePath) const {
    if (!ctx || !doc) {
        return false;
    }

    if (gPdfProducer) {
        SetProperty(DocProp::PdfProducer, gPdfProducer);
    }

    fz_try(ctx) {
        pdf_write_options opts = pdf_default_write_options2;
        opts.do_compress = 1;
        opts.do_compress_images = 1;
        pdf_save_document(ctx, doc, CStrTemp(filePath), &opts);
    }
    fz_catch(ctx) {
        fz_report_error(ctx);
        return false;
    }
    return true;
}

// creates a simple PDF with all pages rendered as a single image
bool PdfCreator::RenderToFile(Str pdfFileName, EngineBase* engine, int dpi) {
    EnsureFullLayout(engine);
    PdfCreator* c = new PdfCreator();
    bool ok = true;
    // render all pages to images
    float zoom = (float)dpi / engine->GetFileDPI();
    for (int i = 1; ok && i <= engine->PageCount(); i++) {
        RenderPageArgs args(i, zoom, 0, nullptr, RenderTarget::Export);
        Pixmap* bmp = engine->RenderPage(args);
        ok = false;
        if (bmp) {
            ok = AddPageFromHBITMAP(c, bmp->hbmp, Size(bmp->width, bmp->height), (float)dpi);
        }
        FreePixmap(bmp);
    }
    if (!ok) {
        delete c;
        return false;
    }
    c->CopyProperties(engine);
    ok = c->SaveToFile(pdfFileName);
    delete c;
    return ok;
}

// Comic book / image folder / multi-page image → multi-page PDF (issue #4118).
// 1) Embed original bytes when MuPDF can re-wrap them (JPEG, PNG, …).
// 2) Else optional fallbackToEmbeddable (e.g. decode → optimized PNG).
// 3) Else render the page at native resolution.
// Pages that fail every path are skipped.
bool PdfCreator::SaveImageCollectionAsPdf(Str pdfFileName, EngineBase* engine,
                                          ImageDataFallbackFn fallbackToEmbeddable) {
    if (!engine || !engine->IsImageCollection() || engine->PageCount() <= 0) {
        return false;
    }
    EnsureFullLayout(engine);

    PdfCreator* c = new PdfCreator();
    if (!c->ctx || !c->doc) {
        delete c;
        return false;
    }

    float dpi = engine->GetFileDPI();
    if (dpi <= 0) {
        dpi = 96.0f;
    }

    int pagesAdded = 0;
    int nPages = engine->PageCount();
    for (int i = 1; i <= nPages; i++) {
        bool pageOk = false;

        Str data = EngineImagesGetImageData(engine, i);
        // One file holds every frame (GIF/TIFF/ICO). Embedding that blob on
        // each PDF page makes MuPDF show the last frame (issue #1930).
        if (engine->kind == kindEngineImage && nPages > 1) {
            data = {};
        }
        if (len(data) > 0) {
            pageOk = c->AddPageFromImageData(data, dpi);
            if (!pageOk && fallbackToEmbeddable) {
                // WebP, JXL, HEIC, AVIF, TGA, … — convert to something PDF can store.
                Str converted = fallbackToEmbeddable(data);
                if (len(converted) > 0) {
                    pageOk = c->AddPageFromImageData(converted, dpi);
                }
                str::Free(converted);
            }
        }

        if (!pageOk) {
            // Last resort: render at native resolution (zoom 1.0 relative to file DPI).
            RenderPageArgs args(i, 1.0f, 0, nullptr, RenderTarget::Export);
            Pixmap* bmp = engine->RenderPage(args);
            if (bmp && bmp->hbmp) {
                pageOk = AddPageFromHBITMAP(c, bmp->hbmp, Size(bmp->width, bmp->height), dpi);
            }
            if (!pageOk && bmp) {
                Gdiplus::Bitmap* gp = WrapPixmapGdiplus(bmp);
                if (gp) {
                    pageOk = c->AddPageFromGdiplusBitmap(gp, dpi);
                    delete gp;
                }
            }
            FreePixmap(bmp);
        }

        if (pageOk) {
            pagesAdded++;
        } else {
            logf("PdfCreator::SaveImageCollectionAsPdf: skipped page %d (embed+convert+render failed)\n", i);
        }
    }

    if (pagesAdded == 0) {
        delete c;
        return false;
    }

    c->CopyProperties(engine);
    bool ok = c->SaveToFile(pdfFileName);
    delete c;
    return ok;
}

PdfComposer::~PdfComposer() {
    for (auto* source : sources) pdf_drop_document(pdf.ctx, source);
}

int PdfComposer::Open(Str path) {
    fz_context* ctx = pdf.ctx;
    if (!ctx) return 0;
    fz_stream* stream = nullptr;
    pdf_document* source = nullptr;
    fz_var(stream);
    fz_var(source);
    int count = 0;
    fz_try(ctx) {
        stream = fz_open_file_w(ctx, ToWStrTemp(path).s);
        source = pdf_open_document_with_stream(ctx, stream);
        if (!pdf_needs_password(ctx, source) && pdf_has_permission(ctx, source, FZ_PERMISSION_ASSEMBLE)) {
            // Keep annotations and form appearances when copying independent pages.
            pdf_bake_document(ctx, source, 1, 1);
            count = pdf_count_pages(ctx, source);
        }
    }
    fz_always(ctx) {
        fz_drop_stream(ctx, stream);
    }
    fz_catch(ctx) {
        fz_report_error(ctx);
        count = 0;
    }
    if (count > 0)
        VecAppend(sources, source);
    else
        pdf_drop_document(ctx, source);
    return count;
}

Gdiplus::Bitmap* PdfComposer::Preview(SourcePage entry, int edge) {
    fz_context* ctx = pdf.ctx;
    fz_page* page = nullptr;
    fz_pixmap* pix = nullptr;
    fz_buffer* png = nullptr;
    Gdiplus::Bitmap* result = nullptr;
    fz_var(page);
    fz_var(pix);
    fz_var(png);
    fz_try(ctx) {
        page = (fz_page*)pdf_load_page(ctx, sources[entry.source], entry.page - 1);
        auto box = fz_bound_page(ctx, page);
        float scale = edge / std::max(1.f, std::max(box.x1 - box.x0, box.y1 - box.y0));
        auto transform = fz_pre_rotate(fz_scale(scale, scale), (float)entry.rotation);
        pix = fz_new_pixmap_from_page(ctx, page, transform, fz_device_rgb(ctx), 0);
        png = fz_new_buffer_from_pixmap_as_png(ctx, pix, fz_default_color_params);
        unsigned char* data;
        size_t size = fz_buffer_storage(ctx, png, &data);
        result = NewGdiplusBitmapFromPixmap(PixmapFromData(Str((char*)data, (int)size)));
    }
    fz_always(ctx) {
        fz_drop_buffer(ctx, png);
        fz_drop_pixmap(ctx, pix);
        fz_drop_page(ctx, page);
    }
    fz_catch(ctx) {
        fz_report_error(ctx);
        return nullptr;
    }
    return result;
}

bool PdfComposer::Write(Str dest, const Vec<SourcePage>& pages) {
    fz_context* ctx = pdf.ctx;
    if (!ctx || !len(pages)) return false;
    pdf_document* output = nullptr;
    fz_var(output);
    Vec<pdf_graft_map*> maps;
    for (int i = 0; i < len(sources); i++) VecAppend(maps, nullptr);
    fz_try(ctx) {
        output = pdf_create_document(ctx);
        for (int i = 0; i < len(pages); i++) {
            const auto& p = pages[i];
            auto*& map = maps[p.source];
            if (!map) map = pdf_new_graft_map(ctx, output);
            pdf_graft_mapped_page(ctx, map, -1, sources[p.source], p.page - 1);
            if (!p.rotation) continue;
            auto* obj = pdf_lookup_page_obj(ctx, output, i);
            int rot = pdf_to_int(ctx, pdf_dict_get_inheritable(ctx, obj, PDF_NAME(Rotate)));
            pdf_dict_put_int(ctx, obj, PDF_NAME(Rotate), ((rot % 360) + p.rotation) % 360);
        }
        auto opts = pdf_default_write_options2;
        opts.do_compress = 1;
        pdf_save_document(ctx, output, CStrTemp(dest), &opts);
    }
    fz_always(ctx) {
        for (auto* map : maps) pdf_drop_graft_map(ctx, map);
        pdf_drop_document(ctx, output);
    }
    fz_catch(ctx) {
        fz_report_error(ctx);
        return false;
    }
    return true;
}
