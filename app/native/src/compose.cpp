/*
 * compose.cpp — the glass bar: DirectComposition + Direct2D (WARP) + DirectWrite.
 *
 * Two modes share one graphics core:
 *   - scene: an on-screen showing window (click-through, no activation, out of
 *     Alt+Tab) over the mapped strip, fed by a composition swap chain.
 *   - render: the same painting path into an offscreen WIC bitmap, saved as
 *     PNG (deterministic; `--render bar out.png [layers]`).
 *
 * Painting layers, bottom to top: shadow, backdrop, tint, rim, text.
 * Live backdrop on screen is the DWM acrylic blur behind our transparent
 * pixels; offscreen it degrades to the solid base. Wallpaper backdrop decodes
 * and blurs the desktop wallpaper through WIC + D2D gaussian blur.
 */

#include <initguid.h>
extern "C" {
#include "internal.h"
}
#include <stdio.h>
#include <string.h>
#include <wchar.h>

#include <d3d11_1.h>
#include <dxgi1_2.h>
#include <d2d1_1.h>
#include <d2d1effects.h>
#include <dcomp.h>
#include <dwrite.h>
#include <wincodec.h>
#include <dwmapi.h>

/* ------------------------------------------------------------------------ */
/* Minimal COM pointer                                                       */

template <typename T>
class Cm {
    T* p_ = nullptr;
public:
    Cm() {}
    ~Cm() { reset(); }
    Cm(const Cm&) = delete;
    Cm& operator=(const Cm&) = delete;
    T** put() { reset(); return &p_; }
    T* get() const { return p_; }
    T* operator->() const { return p_; }
    explicit operator bool() const { return p_ != nullptr; }
    void reset() { if (p_) { p_->Release(); p_ = nullptr; } }
};

/* ------------------------------------------------------------------------ */
/* Glass property set, labels                                                */

struct Glass {
    int32_t backdrop;
    int32_t blur_px;
    uint32_t tint;
    uint32_t rim;
    int32_t rim_width_px;
    uint32_t shadow;
    int32_t shadow_blur_px;
    int32_t shadow_dy_px;
    int32_t radius_px;
    int32_t inset_px;
};

static Glass g_glass = { BB_BACKDROP_LIVE, 20, 0xC8181820u, 0x59FFFFFFu, 1, 0x66000000u, 16, 2, 14, 8 };
static char g_label_left[64] = "血栏";
static char g_label_right[64] = "BloodBar";

/* Layer bits (draw order is fixed: shadow, backdrop, tint, rim, text). */
enum {
    L_SHADOW = 1,
    L_BACKDROP = 2,
    L_TINT = 4,
    L_RIM = 8,
    L_TEXT = 16,
    L_ALL = 31
};

static D2D1_COLOR_F argb(uint32_t c) {
    return D2D1::ColorF((float)((c >> 16) & 0xFF) / 255.0f,
                        (float)((c >> 8) & 0xFF) / 255.0f,
                        (float)(c & 0xFF) / 255.0f,
                        (float)((c >> 24) & 0xFF) / 255.0f);
}

/* ------------------------------------------------------------------------ */
/* Graphics core shared by scene and render modes                            */

struct Gfx {
    bool inited = false;
    bool co_init = false;
    Cm<ID3D11Device> d3d;
    Cm<IDXGIDevice> dxgi;
    Cm<ID2D1Factory1> factory;
    Cm<ID2D1Device> d2d;
    Cm<ID2D1DeviceContext> dc;
    Cm<IWICImagingFactory> wic;
    Cm<IDWriteFactory> dwrite;
};

static Gfx g_gfx;

static void gfx_release(void) {
    g_gfx.wic.reset();
    g_gfx.dwrite.reset();
    g_gfx.dc.reset();
    g_gfx.d2d.reset();
    g_gfx.factory.reset();
    g_gfx.dxgi.reset();
    g_gfx.d3d.reset();
    if (g_gfx.co_init) {
        CoUninitialize();
        g_gfx.co_init = false;
    }
    g_gfx.inited = false;
}

static int gfx_init(void) {
    if (g_gfx.inited) return BB_OK;
    HRESULT co = CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED);
    if (co == S_OK || co == S_FALSE) g_gfx.co_init = true;

    D3D_FEATURE_LEVEL fl = D3D_FEATURE_LEVEL_11_0;
    D3D_FEATURE_LEVEL want[2] = { D3D_FEATURE_LEVEL_11_1, D3D_FEATURE_LEVEL_11_0 };
    UINT flags = D3D11_CREATE_DEVICE_BGRA_SUPPORT;
    HRESULT hr = D3D11CreateDevice(nullptr, D3D_DRIVER_TYPE_WARP, nullptr, flags, want, 2,
                                   D3D11_SDK_VERSION, g_gfx.d3d.put(), &fl, nullptr);
    if (FAILED(hr)) {
        bb_log("ERROR", "gfx: D3D11CreateDevice hr=0x%08lx", (unsigned long)hr);
        gfx_release();
        return BB_ERR_GENERIC;
    }
    hr = g_gfx.d3d->QueryInterface(__uuidof(IDXGIDevice), (void**)g_gfx.dxgi.put());
    if (FAILED(hr)) { gfx_release(); return BB_ERR_GENERIC; }

    D2D1_FACTORY_OPTIONS fo;
    memset(&fo, 0, sizeof fo);
    hr = D2D1CreateFactory(D2D1_FACTORY_TYPE_SINGLE_THREADED, __uuidof(ID2D1Factory1), &fo, (void**)g_gfx.factory.put());
    if (FAILED(hr)) { bb_log("ERROR", "gfx: D2D1CreateFactory hr=0x%08lx", (unsigned long)hr); gfx_release(); return BB_ERR_GENERIC; }
    hr = g_gfx.factory->CreateDevice(g_gfx.dxgi.get(), g_gfx.d2d.put());
    if (FAILED(hr)) { gfx_release(); return BB_ERR_GENERIC; }
    hr = g_gfx.d2d->CreateDeviceContext(D2D1_DEVICE_CONTEXT_OPTIONS_NONE, g_gfx.dc.put());
    if (FAILED(hr)) { gfx_release(); return BB_ERR_GENERIC; }
    g_gfx.dc->SetDpi(96.0f, 96.0f);
    g_gfx.dc->SetTextAntialiasMode(D2D1_TEXT_ANTIALIAS_MODE_GRAYSCALE);
    g_gfx.dc->SetAntialiasMode(D2D1_ANTIALIAS_MODE_PER_PRIMITIVE);

    if (g_gfx.co_init) {
        hr = CoCreateInstance(CLSID_WICImagingFactory, nullptr, CLSCTX_INPROC_SERVER,
                              __uuidof(IWICImagingFactory), (void**)g_gfx.wic.put());
        if (FAILED(hr)) bb_log("WARN", "gfx: WIC unavailable hr=0x%08lx", (unsigned long)hr);
    }
    hr = DWriteCreateFactory(DWRITE_FACTORY_TYPE_SHARED, __uuidof(IDWriteFactory),
                             reinterpret_cast<IUnknown**>(g_gfx.dwrite.put()));
    if (FAILED(hr)) bb_log("WARN", "gfx: DirectWrite unavailable hr=0x%08lx", (unsigned long)hr);

    g_gfx.inited = true;
    return BB_OK;
}

/* ------------------------------------------------------------------------ */
/* Painting                                                                  */

static void push_clip(ID2D1DeviceContext* dc, ID2D1Geometry* geom) {
    D2D1_LAYER_PARAMETERS1 lp = D2D1::LayerParameters1(
        D2D1::InfiniteRect(), geom, D2D1_ANTIALIAS_MODE_PER_PRIMITIVE,
        D2D1::Matrix3x2F::Identity(), 1.0f, nullptr, D2D1_LAYER_OPTIONS1_NONE);
    dc->PushLayer(&lp, nullptr);
}

static void fill_solid_base(ID2D1DeviceContext* dc, const D2D1_RECT_F& island, float radius) {
    Cm<ID2D1SolidColorBrush> br;
    if (SUCCEEDED(dc->CreateSolidColorBrush(argb(0xFF0E0E12u), br.put()))) {
        dc->FillRoundedRectangle(D2D1::RoundedRect(island, radius, radius), br.get());
    }
}

/*
 * Draw the blurred desktop wallpaper clipped to the island. Returns 1 when the
 * wallpaper was decoded and drawn, 0 when unavailable.
 */
static int draw_wallpaper(ID2D1DeviceContext* dc, const RECT* strip_rect, int cw, int ch, float blur_px) {
    if (!g_gfx.wic) return 0;
    WCHAR path[MAX_PATH * 2];
    path[0] = 0;
    if (!SystemParametersInfoW(SPI_GETDESKWALLPAPER, MAX_PATH, path, 0) || path[0] == 0) {
        /* Slideshow/theme wallpapers live in TranscodedWallpaper under APPDATA. */
        WCHAR appdata[MAX_PATH];
        DWORD n = GetEnvironmentVariableW(L"APPDATA", appdata, MAX_PATH);
        path[0] = 0;
        if (n > 0 && n < MAX_PATH) {
            wcscpy(path, appdata);
            bb_wappend(path, MAX_PATH * 2, L"\\Microsoft\\Windows\\Themes\\TranscodedWallpaper");
        }
    }
    if (path[0] == 0) { bb_log("WARN", "wallpaper: no path"); return 0; }
    if (GetFileAttributesW(path) == INVALID_FILE_ATTRIBUTES) {
        bb_log("WARN", "wallpaper: path not found");
        return 0;
    }

    Cm<IWICBitmapDecoder> dec;
    HRESULT dhr = g_gfx.wic->CreateDecoderFromFilename(path, nullptr, GENERIC_READ,
                                                       WICDecodeMetadataCacheOnDemand, dec.put());
    if (FAILED(dhr)) { bb_log("WARN", "wallpaper: decoder hr=0x%08lx", (unsigned long)dhr); return 0; }
    Cm<IWICBitmapFrameDecode> frame;
    dhr = dec->GetFrame(0, frame.put());
    if (FAILED(dhr)) { bb_log("WARN", "wallpaper: frame hr=0x%08lx", (unsigned long)dhr); return 0; }
    UINT iw = 0, ih = 0;
    if (FAILED(frame->GetSize(&iw, &ih)) || iw == 0 || ih == 0) { bb_log("WARN", "wallpaper: size failed"); return 0; }

    RECT ref;
    if (strip_rect) {
        ref = *strip_rect;
    } else {
        ref.left = 0; ref.top = 0; ref.right = cw; ref.bottom = ch;
    }
    POINT pt;
    pt.x = ref.left + 1;
    pt.y = ref.top + 1;
    HMONITOR mon = MonitorFromPoint(pt, MONITOR_DEFAULTTONEAREST);
    MONITORINFO mi;
    mi.cbSize = sizeof mi;
    if (!GetMonitorInfoW(mon, &mi)) return 0;
    int mw = (int)(mi.rcMonitor.right - mi.rcMonitor.left);
    int mh = (int)(mi.rcMonitor.bottom - mi.rcMonitor.top);
    if (mw <= 0 || mh <= 0) return 0;

    /* cover-scale the wallpaper to the monitor, centre-cropped */
    double sx = (double)mw / (double)iw;
    double sy = (double)mh / (double)ih;
    double sc = sx > sy ? sx : sy;
    UINT sw = (UINT)((double)iw * sc + 0.5);
    UINT sh = (UINT)((double)ih * sc + 0.5);
    if (sw < (UINT)mw) sw = (UINT)mw;
    if (sh < (UINT)mh) sh = (UINT)mh;

    Cm<IWICBitmapScaler> scaler;
    HRESULT shr = g_gfx.wic->CreateBitmapScaler(scaler.put());
    if (FAILED(shr)) { bb_log("WARN", "wallpaper: scaler create hr=0x%08lx", (unsigned long)shr); return 0; }
    shr = scaler->Initialize(frame.get(), sw, sh, WICBitmapInterpolationModeFant);
    if (FAILED(shr)) { bb_log("WARN", "wallpaper: scaler init hr=0x%08lx", (unsigned long)shr); return 0; }
    Cm<IWICFormatConverter> conv;
    shr = g_gfx.wic->CreateFormatConverter(conv.put());
    if (FAILED(shr)) { bb_log("WARN", "wallpaper: converter create hr=0x%08lx", (unsigned long)shr); return 0; }
    shr = conv->Initialize(scaler.get(), GUID_WICPixelFormat32bppPBGRA, WICBitmapDitherTypeNone,
                           nullptr, 0.0, WICBitmapPaletteTypeCustom);
    if (FAILED(shr)) { bb_log("WARN", "wallpaper: converter init hr=0x%08lx", (unsigned long)shr); return 0; }
    Cm<ID2D1Bitmap> wall;
    shr = dc->CreateBitmapFromWicBitmap(conv.get(), nullptr, wall.put());
    if (FAILED(shr)) { bb_log("WARN", "wallpaper: d2d bitmap hr=0x%08lx", (unsigned long)shr); return 0; }

    int ox = ((int)sw - mw) / 2;
    int oy = ((int)sh - mh) / 2;
    int cx, cy;
    if (strip_rect) {
        cx = (int)(strip_rect->left - mi.rcMonitor.left) + ox;
        cy = (int)(strip_rect->top - mi.rcMonitor.top) + oy;
    } else {
        /* offscreen render without a mapped strip: top-centre band */
        cx = (mw - cw) / 2 + ox;
        cy = oy;
    }
    if (cx < 0) cx = 0;
    if (cy < 0) cy = 0;
    if (cx + cw > (int)sw) cx = (int)sw - cw;
    if (cy + ch > (int)sh) cy = (int)sh - ch;
    if (cx < 0) cx = 0;
    if (cy < 0) cy = 0;

    Cm<ID2D1Effect> blur;
    HRESULT ehr = dc->CreateEffect(CLSID_D2D1GaussianBlur, blur.put());
    if (FAILED(ehr)) { bb_log("WARN", "wallpaper: effect hr=0x%08lx", (unsigned long)ehr); return 0; }
    blur->SetInput(0, wall.get());
    if (blur_px > 0.0f) {
        blur->SetValue(D2D1_GAUSSIANBLUR_PROP_STANDARD_DEVIATION, blur_px);
        blur->SetValue(D2D1_GAUSSIANBLUR_PROP_BORDER_MODE, (UINT32)1); /* hard: clamp edges */
    }
    D2D1_RECT_F src = D2D1::RectF((float)cx, (float)cy, (float)(cx + cw), (float)(cy + ch));
    dc->DrawImage(blur.get(), nullptr, &src, D2D1_INTERPOLATION_MODE_LINEAR, D2D1_COMPOSITE_MODE_SOURCE_OVER);
    return 1;
}

static void draw_text_line(ID2D1DeviceContext* dc, const WCHAR* text, const D2D1_RECT_F& island,
                           float pad, float size, DWRITE_FONT_WEIGHT weight, DWRITE_TEXT_ALIGNMENT align,
                           uint32_t color) {
    if (!g_gfx.dwrite || text[0] == 0) return;
    float islW = island.right - island.left;
    float islH = island.bottom - island.top;
    if (islW <= pad * 2 + 4) return;
    Cm<IDWriteTextFormat> fmt;
    HRESULT hr = g_gfx.dwrite->CreateTextFormat(L"Microsoft YaHei UI", nullptr, weight,
                                                DWRITE_FONT_STYLE_NORMAL, DWRITE_FONT_STRETCH_NORMAL,
                                                size, L"zh-CN", fmt.put());
    if (FAILED(hr)) return;
    fmt->SetWordWrapping(DWRITE_WORD_WRAPPING_NO_WRAP);
    fmt->SetTextAlignment(align);
    Cm<IDWriteTextLayout> lay;
    hr = g_gfx.dwrite->CreateTextLayout(text, (UINT32)wcslen(text), fmt.get(), islW - pad * 2, islH, lay.put());
    if (FAILED(hr)) return;
    DWRITE_TEXT_METRICS m;
    if (FAILED(lay->GetMetrics(&m))) return;
    float y = island.top + (islH - m.height) * 0.5f;
    Cm<ID2D1SolidColorBrush> br;
    if (FAILED(dc->CreateSolidColorBrush(argb(color), br.put()))) return;
    dc->DrawTextLayout(D2D1::Point2F(island.left + pad, y), lay.get(), br.get(), D2D1_DRAW_TEXT_OPTIONS_CLIP);
}

static void draw_labels(ID2D1DeviceContext* dc, const D2D1_RECT_F& island) {
    if (!g_gfx.dwrite) return;
    WCHAR wl[64], wr[128];
    bb_utf8_to_utf16(g_label_left, wl, 64);
    bb_utf8_to_utf16(g_label_right, wr, 128);
    float pad = 12.0f;
    draw_text_line(dc, wl, island, pad, 15.0f, DWRITE_FONT_WEIGHT_SEMI_BOLD,
                   DWRITE_TEXT_ALIGNMENT_LEADING, 0xF2FFFFFFu);
    draw_text_line(dc, wr, island, pad, 13.5f, DWRITE_FONT_WEIGHT_NORMAL,
                   DWRITE_TEXT_ALIGNMENT_TRAILING, 0xA6FFFFFFu);
}

static bool scene_is_active(void);

static void ensure_scratch(Cm<ID2D1Bitmap1>& scratch, int w, int h) {
    if (scratch) return;
    D2D1_SIZE_U sz;
    sz.width = (UINT32)w;
    sz.height = (UINT32)h;
    D2D1_BITMAP_PROPERTIES1 bp = D2D1::BitmapProperties1(
        D2D1_BITMAP_OPTIONS_TARGET, D2D1::PixelFormat(DXGI_FORMAT_B8G8R8A8_UNORM, D2D1_ALPHA_MODE_PREMULTIPLIED),
        96.0f, 96.0f);
    (void)g_gfx.dc->CreateBitmap(sz, nullptr, 0, &bp, scratch.put());
}

static HRESULT paint_frame(ID2D1DeviceContext* dc, ID2D1Bitmap1* target, Cm<ID2D1Bitmap1>& scratch,
                           int w, int h, const Glass& gl, const RECT* strip_rect, unsigned layers,
                           int* wallpaper_state) {
    if (wallpaper_state) *wallpaper_state = 0;
    if (!dc || !target) return E_FAIL;

    int inset = gl.inset_px < 0 ? 0 : gl.inset_px;
    if (inset * 2 + 2 > h) inset = (h - 2) / 2;
    if (inset * 2 + 2 > w) inset = (w - 2) / 2;
    if (inset < 0) inset = 0;
    D2D1_RECT_F island = D2D1::RectF((float)inset, (float)inset, (float)(w - inset), (float)(h - inset));
    float radius = (float)(gl.radius_px < 0 ? 0 : gl.radius_px);
    float maxr = island.right - island.left;
    if (island.bottom - island.top < maxr) maxr = island.bottom - island.top;
    maxr *= 0.5f;
    if (radius > maxr) radius = maxr;

    Cm<ID2D1RoundedRectangleGeometry> geom;
    if (FAILED(g_gfx.factory->CreateRoundedRectangleGeometry(D2D1::RoundedRect(island, radius, radius), geom.put())))
        return E_FAIL;

    /* Pass 1: shadow shape into the scratch bitmap, blurred on composite. */
    if ((layers & L_SHADOW) != 0) {
        ensure_scratch(scratch, w, h);
        if (scratch) {
            dc->SetTarget(scratch.get());
            dc->BeginDraw();
            dc->Clear(D2D1::ColorF(0, 0, 0, 0));
            Cm<ID2D1SolidColorBrush> sb;
            if (SUCCEEDED(dc->CreateSolidColorBrush(argb(gl.shadow), sb.put()))) {
                float dy = (float)gl.shadow_dy_px;
                D2D1_RECT_F sr = D2D1::RectF(island.left, island.top + dy, island.right, island.bottom + dy);
                dc->FillRoundedRectangle(D2D1::RoundedRect(sr, radius, radius), sb.get());
            }
            dc->EndDraw();
        }
    }

    /* Pass 2: composite everything onto the target. */
    dc->SetTarget(target);
    dc->BeginDraw();
    dc->Clear(D2D1::ColorF(0, 0, 0, 0));

    if ((layers & L_SHADOW) != 0 && scratch) {
        Cm<ID2D1Effect> blur;
        if (SUCCEEDED(dc->CreateEffect(CLSID_D2D1GaussianBlur, blur.put()))) {
            blur->SetInput(0, scratch.get());
            float sd = (float)(gl.shadow_blur_px < 0 ? 0 : gl.shadow_blur_px) * 0.5f;
            if (sd > 0.0f) blur->SetValue(D2D1_GAUSSIANBLUR_PROP_STANDARD_DEVIATION, sd);
            D2D1_RECT_F area = D2D1::RectF(0.0f, 0.0f, (float)w, (float)h);
            dc->DrawImage(blur.get(), nullptr, &area, D2D1_INTERPOLATION_MODE_LINEAR, D2D1_COMPOSITE_MODE_SOURCE_OVER);
        }
    }

    if ((layers & L_BACKDROP) != 0) {
        if (gl.backdrop == BB_BACKDROP_WALLPAPER) {
            push_clip(dc, geom.get());
            int ok = draw_wallpaper(dc, strip_rect, w, h, (float)(gl.blur_px < 0 ? 0 : gl.blur_px));
            dc->PopLayer();
            if (wallpaper_state) *wallpaper_state = ok ? 1 : 2;
            if (!ok) fill_solid_base(dc, island, radius);
        } else if (gl.backdrop == BB_BACKDROP_SOLID ||
                   (gl.backdrop == BB_BACKDROP_LIVE && !scene_is_active())) {
            /* live on screen: transparent pixels reveal the DWM acrylic blur */
            fill_solid_base(dc, island, radius);
        }
    }

    if ((layers & L_TINT) != 0) {
        Cm<ID2D1SolidColorBrush> tb;
        if (SUCCEEDED(dc->CreateSolidColorBrush(argb(gl.tint), tb.put()))) {
            dc->FillRoundedRectangle(D2D1::RoundedRect(island, radius, radius), tb.get());
        }
    }

    if ((layers & L_RIM) != 0 && gl.rim_width_px > 0 && (gl.rim >> 24) != 0) {
        float hw = (float)gl.rim_width_px * 0.5f;
        float ir = radius > hw ? radius - hw : 0.0f;
        D2D1_RECT_F rr = D2D1::RectF(island.left + hw, island.top + hw, island.right - hw, island.bottom - hw);
        D2D1_GRADIENT_STOP stops[2];
        stops[0].position = 0.0f;
        stops[0].color = argb(gl.rim);
        uint32_t low = gl.rim & 0x00FFFFFFu;
        low |= (((gl.rim >> 24) * 3u) / 10u) << 24;
        stops[1].position = 1.0f;
        stops[1].color = argb(low);
        Cm<ID2D1GradientStopCollection> coll;
        if (SUCCEEDED(dc->CreateGradientStopCollection(stops, 2, D2D1_GAMMA_2_2, D2D1_EXTEND_MODE_CLAMP, coll.put()))) {
            Cm<ID2D1LinearGradientBrush> gb;
            if (SUCCEEDED(dc->CreateLinearGradientBrush(
                    D2D1::LinearGradientBrushProperties(D2D1::Point2F(island.left, island.top),
                                                        D2D1::Point2F(island.left, island.bottom)),
                    coll.get(), gb.put()))) {
                dc->DrawRoundedRectangle(D2D1::RoundedRect(rr, ir, ir), gb.get(), (float)gl.rim_width_px);
            }
        }
    }

    if ((layers & L_TEXT) != 0) {
        push_clip(dc, geom.get());
        draw_labels(dc, island);
        dc->PopLayer();
    }

    HRESULT hr = dc->EndDraw();
    dc->SetTarget(nullptr);
    return hr;
}

/* ------------------------------------------------------------------------ */
/* PNG output (render mode)                                                  */
/* ------------------------------------------------------------------------ */

static int save_png(IWICImagingFactory* wic, IWICBitmapSource* src, const char* path_utf8) {
    if (!wic || !src) return 0;
    WCHAR wpath[BB_MAX_PATH];
    if (!bb_utf8_to_utf16(path_utf8, wpath, BB_MAX_PATH)) return 0;
    Cm<IStream> stream;
    if (FAILED(CreateStreamOnHGlobal(nullptr, TRUE, stream.put()))) return 0;
    Cm<IWICBitmapEncoder> enc;
    if (FAILED(wic->CreateEncoder(GUID_ContainerFormatPng, nullptr, enc.put()))) return 0;
    if (FAILED(enc->Initialize(stream.get(), WICBitmapEncoderNoCache))) return 0;
    Cm<IWICBitmapFrameEncode> frame;
    if (FAILED(enc->CreateNewFrame(frame.put(), nullptr))) return 0;
    if (FAILED(frame->Initialize(nullptr))) return 0;
    UINT w = 0, h = 0;
    if (FAILED(src->GetSize(&w, &h))) return 0;
    if (FAILED(frame->SetSize(w, h))) return 0;
    WICPixelFormatGUID pf = GUID_WICPixelFormat32bppBGRA;
    if (FAILED(frame->SetPixelFormat(&pf))) return 0;
    if (FAILED(frame->WriteSource(src, nullptr))) return 0;
    if (FAILED(frame->Commit())) return 0;
    if (FAILED(enc->Commit())) return 0;
    HGLOBAL hg = nullptr;
    if (FAILED(GetHGlobalFromStream(stream.get(), &hg)) || hg == nullptr) return 0;
    LARGE_INTEGER move;
    move.QuadPart = 0;
    ULARGE_INTEGER end;
    end.QuadPart = 0;
    if (FAILED(stream->Seek(move, STREAM_SEEK_END, &end))) return 0;
    SIZE_T len = (SIZE_T)end.QuadPart;
    void* data = GlobalLock(hg);
    if (!data) return 0;
    FILE* f = nullptr;
    if (_wfopen_s(&f, wpath, L"wb") != 0 || f == nullptr) {
        GlobalUnlock(hg);
        return 0;
    }
    size_t wr = fwrite(data, 1, len, f);
    fclose(f);
    GlobalUnlock(hg);
    return wr == len ? 1 : 0;
}

#define RENDER_W 1280
#define RENDER_H 48

struct Render {
    bool inited = false;
    Cm<IWICBitmap> wic_bitmap;
    Cm<ID3D11Texture2D> tex;
    Cm<ID3D11Texture2D> staging;
    Cm<IDXGISurface> surf;
    Cm<ID2D1Bitmap1> target;
    Cm<ID2D1Bitmap1> scratch;
};

static Render g_render;

/* Copy the rendered D3D texture back into the WIC bitmap used for encoding. */
static int readback_to_wic(void) {
    if (!g_render.tex || !g_render.staging || !g_render.wic_bitmap) return 0;
    ID3D11DeviceContext* ctx = nullptr;
    g_gfx.d3d->GetImmediateContext(&ctx);
    if (!ctx) return 0;
    ctx->CopyResource(g_render.staging.get(), g_render.tex.get());
    D3D11_MAPPED_SUBRESOURCE map;
    memset(&map, 0, sizeof map);
    if (FAILED(ctx->Map(g_render.staging.get(), 0, D3D11_MAP_READ, 0, &map))) {
        ctx->Release();
        return 0;
    }
    WICRect rc;
    rc.X = 0;
    rc.Y = 0;
    rc.Width = RENDER_W;
    rc.Height = RENDER_H;
    Cm<IWICBitmapLock> lock;
    int ok = 0;
    if (SUCCEEDED(g_render.wic_bitmap->Lock(&rc, WICBitmapLockWrite | WICBitmapLockRead, lock.put()))) {
        UINT cb = 0;
        BYTE* dst = nullptr;
        UINT dst_stride = 0;
        if (SUCCEEDED(lock->GetDataPointer(&cb, &dst)) && SUCCEEDED(lock->GetStride(&dst_stride))) {
            const BYTE* src = (const BYTE*)map.pData;
            for (UINT y = 0; y < RENDER_H; y++) {
                memcpy(dst + (size_t)y * dst_stride, src + (size_t)y * map.RowPitch, (size_t)RENDER_W * 4);
            }
            ok = 1;
        }
    }
    ctx->Unmap(g_render.staging.get(), 0);
    ctx->Release();
    return ok;
}

/* ------------------------------------------------------------------------ */
/* Multi-monitor scenes                                                      */

#define MAX_SCENES 8
#define ICON_CACHE 48

struct IconSlot {
    uint64_t id = 0;
    bool used = false;
    Cm<ID2D1Bitmap> bmp;
};
static IconSlot g_icons[ICON_CACHE];

enum {
    L_BAR_ICONS = 32,
    L_BAR_ALL = 63
};

struct Scene {
    bool active = false;
    bool hidden = false;
    bool bar_ready = false;
    int mon = 0;
    RECT monrect;
    RECT strip;
    int dpi = 96;
    int w = 0;
    int h = 0;
    HWND hwnd = nullptr;
    HWND input = nullptr;
    Cm<IDXGISwapChain1> swap;
    Cm<ID2D1Bitmap1> target;
    Cm<ID2D1Bitmap1> scratch;
    Cm<IDCompositionDevice> comp;
    Cm<IDCompositionTarget> comp_target;
    Cm<IDCompositionVisual> visual;
    Cm<IDCompositionEffectGroup> fx_group;
    double reveal = 0.0;
    bb_layout layout;
    double hover[24];
    uint64_t order[24];
    int order_n = 0;
    WCHAR clock_time[16];
    WCHAR clock_date[40];
};

static Scene g_scenes[MAX_SCENES];
static int g_scene_count = 0;

static int32_t g_cfg_align = 1;
static int32_t g_cfg_pos = 0;
static int32_t g_cfg_auto_hide = 0;
static int32_t g_cfg_all_mon = 1;
static double g_last_reveal = 0.0;
static bool g_auto_hidden = false;

static bool scene_is_active(void) {
    return g_scene_count > 0;
}

static void icon_cache_clear(void) {
    for (int i = 0; i < ICON_CACHE; i++) {
        g_icons[i].bmp.reset();
        g_icons[i].used = false;
        g_icons[i].id = 0;
    }
}

/* ------------------------------------------------------------------------ */
/* Acrylic (live backdrop) and window plumbing                               */

struct ACCENT_POLICY_X {
    DWORD AccentState;
    DWORD AccentFlags;
    DWORD GradientColor;
    DWORD AnimationId;
};
struct WINCOMPATTRDATA_X {
    DWORD nAttribute;
    PVOID pvData;
    SIZE_T cbData;
};

static int enable_acrylic(HWND h, uint32_t gradient) {
    typedef BOOL(WINAPI* Fn)(HWND, WINCOMPATTRDATA_X*);
    HMODULE u = GetModuleHandleW(L"user32.dll");
    if (!u) return 0;
    Fn fn = (Fn)GetProcAddress(u, "SetWindowCompositionAttribute");
    if (!fn) return 0;
    ACCENT_POLICY_X pol;
    pol.AccentState = 4; /* ACCENT_ENABLE_ACRYLICBLURBEHIND */
    pol.AccentFlags = 0;
    pol.GradientColor = gradient;
    pol.AnimationId = 0;
    WINCOMPATTRDATA_X d;
    d.nAttribute = 19; /* WCA_ACCENT_POLICY */
    d.pvData = &pol;
    d.cbData = sizeof pol;
    return fn(h, &d) ? 1 : 0;
}

static LRESULT CALLBACK show_proc(HWND h, UINT msg, WPARAM w, LPARAM l) {
    switch (msg) {
    case WM_NCHITTEST:
        return HTTRANSPARENT;
    case WM_MOUSEACTIVATE:
        return MA_NOACTIVATE;
    case WM_ERASEBKGND:
        return 1;
    default:
        break;
    }
    return DefWindowProcW(h, msg, w, l);
}

static LRESULT CALLBACK input_proc(HWND h, UINT msg, WPARAM w, LPARAM l) {
    int mon = (int)(intptr_t)GetPropW(h, L"bb_mon") - 1;
    int x = (int)(short)LOWORD(l);
    int y = (int)(short)HIWORD(l);
    switch (msg) {
    case WM_MOUSEACTIVATE:
        return MA_NOACTIVATE;
    case WM_ERASEBKGND:
        return 1;
    case WM_MOUSEMOVE: {
        TRACKMOUSEEVENT tme;
        memset(&tme, 0, sizeof tme);
        tme.cbSize = sizeof tme;
        tme.dwFlags = TME_LEAVE;
        tme.hwndTrack = h;
        TrackMouseEvent(&tme);
        bb_input_push(1, x, y, mon, 0);
        return 0;
    }
    case WM_LBUTTONDOWN:
        SetCapture(h);
        bb_input_push(2, x, y, mon, 0);
        return 0;
    case WM_LBUTTONUP:
        if (GetCapture() == h) ReleaseCapture();
        bb_input_push(3, x, y, mon, 0);
        return 0;
    case WM_RBUTTONDOWN:
        bb_input_push(5, x, y, mon, 0);
        return 0;
    case WM_MOUSELEAVE:
        bb_input_push(4, x, y, mon, 0);
        return 0;
    default:
        break;
    }
    return DefWindowProcW(h, msg, w, l);
}

static int register_classes(void) {
    static int done = 0;
    if (done) return 1;
    HINSTANCE hi = GetModuleHandleW(NULL);
    WNDCLASSEXW wc;
    memset(&wc, 0, sizeof wc);
    wc.cbSize = sizeof wc;
    wc.lpfnWndProc = show_proc;
    wc.hInstance = hi;
    wc.lpszClassName = BB_SHOW_CLASS_NAME;
    wc.hCursor = LoadCursorW(nullptr, IDC_ARROW);
    if (!RegisterClassExW(&wc) && GetLastError() != ERROR_CLASS_ALREADY_EXISTS) return 0;
    WNDCLASSEXW ic;
    memset(&ic, 0, sizeof ic);
    ic.cbSize = sizeof ic;
    ic.lpfnWndProc = input_proc;
    ic.hInstance = hi;
    ic.lpszClassName = BB_INPUT_CLASS_NAME;
    if (!RegisterClassExW(&ic) && GetLastError() != ERROR_CLASS_ALREADY_EXISTS) return 0;
    done = 1;
    return 1;
}

/* ------------------------------------------------------------------------ */
/* Bar painting                                                              */

static ID2D1Bitmap* icon_bitmap(uint64_t id) {
    for (int i = 0; i < ICON_CACHE; i++) {
        if (g_icons[i].used && g_icons[i].id == id) return g_icons[i].bmp.get();
    }
    void* src = bb_app_icon_source(id);
    if (src == nullptr) return nullptr;
    for (int i = 0; i < ICON_CACHE; i++) {
        if (!g_icons[i].used) {
            if (SUCCEEDED(g_gfx.dc->CreateBitmapFromWicBitmap((IWICBitmapSource*)src, nullptr, g_icons[i].bmp.put()))) {
                g_icons[i].id = id;
                g_icons[i].used = true;
                return g_icons[i].bmp.get();
            }
            return nullptr;
        }
    }
    return nullptr;
}

static void draw_bar_icons(ID2D1DeviceContext* dc, Scene* sc, const D2D1_RECT_F& ap) {
    const bb_layout& L = sc->layout;
    int slots = L.shown;
    if (slots > sc->order_n) slots = sc->order_n;
    if (slots > 24) slots = 24;
    float scale_dpi = (float)sc->dpi / 96.0f;
    HWND fg = GetForegroundWindow();
    for (int i = 0; i < slots; i++) {
        uint64_t id = sc->order[i];
        if (id == 0) continue;
        ID2D1Bitmap* bmp = icon_bitmap(id);
        if (bmp == nullptr) continue;
        float t = sc->hover[i];
        if (t < 0.0f) t = 0.0f;
        if (t > 1.0f) t = 1.0f;
        float scale = 1.0f + 0.22f * t;
        if (L.pressed == i) scale -= 0.10f;
        float lift = 0.0f;
        if (L.hop_item == i) {
            float ht = (float)L.hop_t;
            if (ht < 0.0f) ht = 0.0f;
            if (ht > 1.0f) ht = 1.0f;
            float bump = 4.0f * ht * (1.0f - ht);
            scale += 0.12f * bump;
            lift = -7.0f * bump;
        }
        float base = (float)L.item_size * 0.62f * scale;
        float cx = (float)L.item_x0 + (float)i * (float)L.item_step +
                   (float)L.item_size * 0.5f;
        float cy = ap.top + (ap.bottom - ap.top) * 0.5f + lift;
        D2D1_RECT_F dst = D2D1::RectF(cx - base * 0.5f, cy - base * 0.5f, cx + base * 0.5f, cy + base * 0.5f);
        dc->DrawBitmap(bmp, dst, 1.0f, D2D1_INTERPOLATION_MODE_LINEAR);
        bool active = fg != nullptr && (uint64_t)(uintptr_t)fg == id;
        bool minimized = IsIconic((HWND)(uintptr_t)id) != 0;
        if (active || minimized) {
            float rr = 2.2f * scale_dpi;
            float iy = ap.bottom - 5.0f * scale_dpi;
            Cm<ID2D1SolidColorBrush> ib;
            uint32_t col = active ? 0xF2FFFFFFu : 0x66FFFFFFu;
            if (SUCCEEDED(dc->CreateSolidColorBrush(argb(col), ib.put()))) {
                dc->FillEllipse(D2D1::Ellipse(D2D1::Point2F(cx, iy), rr, rr), ib.get());
            }
        }
    }
}

static HRESULT paint_bar_frame(ID2D1DeviceContext* dc, ID2D1Bitmap1* target, Cm<ID2D1Bitmap1>& scratch,
                               Scene* sc, const RECT* strip_rect, unsigned layers, int* wallpaper_state) {
    if (wallpaper_state) *wallpaper_state = 0;
    if (!dc || !target) return E_FAIL;
    int w = sc->w;
    int h = sc->h;
    const bb_layout& L = sc->layout;
    bool has_apps = L.shown > 0 && L.apps_w > 0 && L.apps_h > 0;
    bool has_clock = L.clock_w > 0 && L.clock_h > 0;
    D2D1_RECT_F ap = D2D1::RectF((float)L.apps_x, (float)L.apps_y, (float)(L.apps_x + L.apps_w),
                                 (float)(L.apps_y + L.apps_h));
    D2D1_RECT_F ck = D2D1::RectF((float)L.clock_x, (float)L.clock_y, (float)(L.clock_x + L.clock_w),
                                 (float)(L.clock_y + L.clock_h));
    float base_r = (float)(g_glass.radius_px < 0 ? 0 : g_glass.radius_px);
    float ra = base_r, rc = base_r;
    {
        float m = ap.right - ap.left;
        if (ap.bottom - ap.top < m) m = ap.bottom - ap.top;
        m *= 0.5f;
        if (ra > m) ra = m;
        m = ck.right - ck.left;
        if (ck.bottom - ck.top < m) m = ck.bottom - ck.top;
        m *= 0.5f;
        if (rc > m) rc = m;
    }

    Cm<ID2D1RoundedRectangleGeometry> ga, gc;
    if (has_apps && FAILED(g_gfx.factory->CreateRoundedRectangleGeometry(D2D1::RoundedRect(ap, ra, ra), ga.put())))
        return E_FAIL;
    if (has_clock && FAILED(g_gfx.factory->CreateRoundedRectangleGeometry(D2D1::RoundedRect(ck, rc, rc), gc.put())))
        return E_FAIL;

    if ((layers & L_SHADOW) != 0) {
        ensure_scratch(scratch, w, h);
        if (scratch) {
            dc->SetTarget(scratch.get());
            dc->BeginDraw();
            dc->Clear(D2D1::ColorF(0, 0, 0, 0));
            Cm<ID2D1SolidColorBrush> sb;
            if (SUCCEEDED(dc->CreateSolidColorBrush(argb(g_glass.shadow), sb.put()))) {
                float dy = (float)g_glass.shadow_dy_px;
                if (has_apps) {
                    D2D1_RECT_F sr = D2D1::RectF(ap.left, ap.top + dy, ap.right, ap.bottom + dy);
                    dc->FillRoundedRectangle(D2D1::RoundedRect(sr, ra, ra), sb.get());
                }
                if (has_clock) {
                    D2D1_RECT_F sr = D2D1::RectF(ck.left, ck.top + dy, ck.right, ck.bottom + dy);
                    dc->FillRoundedRectangle(D2D1::RoundedRect(sr, rc, rc), sb.get());
                }
            }
            dc->EndDraw();
        }
    }

    dc->SetTarget(target);
    dc->BeginDraw();
    dc->Clear(D2D1::ColorF(0, 0, 0, 0));

    if ((layers & L_SHADOW) != 0 && scratch) {
        Cm<ID2D1Effect> blur;
        if (SUCCEEDED(dc->CreateEffect(CLSID_D2D1GaussianBlur, blur.put()))) {
            blur->SetInput(0, scratch.get());
            float sd = (float)(g_glass.shadow_blur_px < 0 ? 0 : g_glass.shadow_blur_px) * 0.5f;
            if (sd > 0.0f) blur->SetValue(D2D1_GAUSSIANBLUR_PROP_STANDARD_DEVIATION, sd);
            D2D1_RECT_F area = D2D1::RectF(0.0f, 0.0f, (float)w, (float)h);
            dc->DrawImage(blur.get(), nullptr, &area, D2D1_INTERPOLATION_MODE_LINEAR, D2D1_COMPOSITE_MODE_SOURCE_OVER);
        }
    }

    auto draw_base = [&](const D2D1_RECT_F& r, float radius, ID2D1RoundedRectangleGeometry* geom) {
        if ((layers & L_BACKDROP) != 0) {
            if (g_glass.backdrop == BB_BACKDROP_WALLPAPER) {
                push_clip(dc, geom);
                int ok = draw_wallpaper(dc, strip_rect, w, h, (float)(g_glass.blur_px < 0 ? 0 : g_glass.blur_px));
                dc->PopLayer();
                if (wallpaper_state) *wallpaper_state = ok ? 1 : 2;
                if (!ok) fill_solid_base(dc, r, radius);
            } else if (g_glass.backdrop == BB_BACKDROP_SOLID ||
                       (g_glass.backdrop == BB_BACKDROP_LIVE && !scene_is_active())) {
                fill_solid_base(dc, r, radius);
            }
        }
        if ((layers & L_TINT) != 0) {
            Cm<ID2D1SolidColorBrush> tb;
            if (SUCCEEDED(dc->CreateSolidColorBrush(argb(g_glass.tint), tb.put()))) {
                dc->FillRoundedRectangle(D2D1::RoundedRect(r, radius, radius), tb.get());
            }
        }
        if ((layers & L_RIM) != 0 && g_glass.rim_width_px > 0 && (g_glass.rim >> 24) != 0) {
            float hw = (float)g_glass.rim_width_px * 0.5f;
            float ir = radius > hw ? radius - hw : 0.0f;
            D2D1_RECT_F rr = D2D1::RectF(r.left + hw, r.top + hw, r.right - hw, r.bottom - hw);
            D2D1_GRADIENT_STOP stops[2];
            stops[0].position = 0.0f;
            stops[0].color = argb(g_glass.rim);
            uint32_t low = g_glass.rim & 0x00FFFFFFu;
            low |= (((g_glass.rim >> 24) * 3u) / 10u) << 24;
            stops[1].position = 1.0f;
            stops[1].color = argb(low);
            Cm<ID2D1GradientStopCollection> coll;
            if (SUCCEEDED(dc->CreateGradientStopCollection(stops, 2, D2D1_GAMMA_2_2, D2D1_EXTEND_MODE_CLAMP, coll.put()))) {
                Cm<ID2D1LinearGradientBrush> gb;
                if (SUCCEEDED(dc->CreateLinearGradientBrush(
                        D2D1::LinearGradientBrushProperties(D2D1::Point2F(r.left, r.top),
                                                            D2D1::Point2F(r.left, r.bottom)),
                        coll.get(), gb.put()))) {
                    dc->DrawRoundedRectangle(D2D1::RoundedRect(rr, ir, ir), gb.get(), (float)g_glass.rim_width_px);
                }
            }
        }
    };

    if (has_apps) draw_base(ap, ra, ga.get());
    if (has_clock) draw_base(ck, rc, gc.get());

    if (has_apps && (layers & L_BAR_ICONS) != 0) {
        push_clip(dc, ga.get());
        draw_bar_icons(dc, sc, ap);
        dc->PopLayer();
    }
    if (has_clock && (layers & L_TEXT) != 0) {
        float sdpi = (float)sc->dpi / 96.0f;
        float ch = ck.bottom - ck.top;
        D2D1_RECT_F tr = D2D1::RectF(ck.left, ck.top, ck.right, ck.top + ch * 0.64f);
        D2D1_RECT_F dr = D2D1::RectF(ck.left, ck.top + ch * 0.50f, ck.right, ck.bottom);
        push_clip(dc, gc.get());
        draw_text_line(dc, sc->clock_time, tr, 6.0f, 14.5f * sdpi, DWRITE_FONT_WEIGHT_SEMI_BOLD,
                       DWRITE_TEXT_ALIGNMENT_CENTER, 0xF2FFFFFFu);
        draw_text_line(dc, sc->clock_date, dr, 6.0f, 10.0f * sdpi, DWRITE_FONT_WEIGHT_NORMAL,
                       DWRITE_TEXT_ALIGNMENT_CENTER, 0xB8FFFFFFu);
        dc->PopLayer();
    }

    HRESULT hr = dc->EndDraw();
    dc->SetTarget(nullptr);
    return hr;
}

/* ------------------------------------------------------------------------ */
/* Scene lifecycle                                                           */

static bool scene_create_targets(Scene* sc) {
    Cm<IDXGIAdapter> adapter;
    if (FAILED(g_gfx.dxgi->GetAdapter(adapter.put()))) {
        bb_log("ERROR", "scene[%d]: GetAdapter failed", sc->mon);
        return false;
    }
    Cm<IDXGIFactory2> f2;
    if (FAILED(adapter->GetParent(__uuidof(IDXGIFactory2), (void**)f2.put()))) {
        bb_log("ERROR", "scene[%d]: IDXGIFactory2 unavailable", sc->mon);
        return false;
    }
    DXGI_SWAP_CHAIN_DESC1 sd;
    memset(&sd, 0, sizeof sd);
    sd.Width = (UINT)sc->w;
    sd.Height = (UINT)sc->h;
    sd.Format = DXGI_FORMAT_B8G8R8A8_UNORM;
    sd.Stereo = FALSE;
    sd.SampleDesc.Count = 1;
    sd.BufferUsage = DXGI_USAGE_RENDER_TARGET_OUTPUT;
    sd.BufferCount = 2;
    sd.Scaling = DXGI_SCALING_STRETCH;
    sd.SwapEffect = DXGI_SWAP_EFFECT_FLIP_SEQUENTIAL;
    sd.AlphaMode = DXGI_ALPHA_MODE_PREMULTIPLIED;
    HRESULT hr = f2->CreateSwapChainForComposition(g_gfx.d3d.get(), &sd, nullptr, sc->swap.put());
    if (FAILED(hr)) {
        bb_log("ERROR", "scene[%d]: CreateSwapChainForComposition hr=0x%08lx", sc->mon, (unsigned long)hr);
        return false;
    }
    Cm<IDXGISurface> surf;
    hr = sc->swap->GetBuffer(0, __uuidof(IDXGISurface), (void**)surf.put());
    if (FAILED(hr)) {
        bb_log("ERROR", "scene[%d]: GetBuffer hr=0x%08lx", sc->mon, (unsigned long)hr);
        return false;
    }
    D2D1_BITMAP_PROPERTIES1 bp = D2D1::BitmapProperties1(
        D2D1_BITMAP_OPTIONS_TARGET | D2D1_BITMAP_OPTIONS_CANNOT_DRAW,
        D2D1::PixelFormat(DXGI_FORMAT_B8G8R8A8_UNORM, D2D1_ALPHA_MODE_PREMULTIPLIED), 96.0f, 96.0f);
    hr = g_gfx.dc->CreateBitmapFromDxgiSurface(surf.get(), &bp, sc->target.put());
    if (FAILED(hr)) {
        bb_log("ERROR", "scene[%d]: CreateBitmapFromDxgiSurface hr=0x%08lx", sc->mon, (unsigned long)hr);
        return false;
    }
    hr = DCompositionCreateDevice(g_gfx.dxgi.get(), __uuidof(IDCompositionDevice), (void**)sc->comp.put());
    if (FAILED(hr)) {
        bb_log("ERROR", "scene[%d]: DCompositionCreateDevice hr=0x%08lx", sc->mon, (unsigned long)hr);
        return false;
    }
    hr = sc->comp->CreateTargetForHwnd(sc->hwnd, TRUE, sc->comp_target.put());
    if (FAILED(hr)) {
        bb_log("ERROR", "scene[%d]: CreateTargetForHwnd hr=0x%08lx", sc->mon, (unsigned long)hr);
        return false;
    }
    hr = sc->comp->CreateVisual(sc->visual.put());
    if (FAILED(hr)) {
        bb_log("ERROR", "scene[%d]: CreateVisual hr=0x%08lx", sc->mon, (unsigned long)hr);
        return false;
    }
    hr = sc->comp->CreateEffectGroup(sc->fx_group.put());
    if (FAILED(hr)) {
        bb_log("ERROR", "scene[%d]: CreateEffectGroup hr=0x%08lx", sc->mon, (unsigned long)hr);
        return false;
    }
    hr = sc->fx_group->SetOpacity((float)sc->reveal);
    if (FAILED(hr)) return false;
    hr = sc->visual->SetEffect(sc->fx_group.get());
    if (FAILED(hr)) return false;
    hr = sc->visual->SetContent(sc->swap.get());
    if (FAILED(hr)) return false;
    hr = sc->comp_target->SetRoot(sc->visual.get());
    if (FAILED(hr)) return false;
    hr = sc->comp->Commit();
    if (FAILED(hr)) return false;
    return true;
}

static void release_scene_graphics(Scene* sc) {
    if (g_gfx.dc) g_gfx.dc->SetTarget(nullptr);
    sc->fx_group.reset();
    sc->visual.reset();
    sc->comp_target.reset();
    sc->comp.reset();
    sc->target.reset();
    sc->scratch.reset();
    sc->swap.reset();
}

static void destroy_scene_windows(Scene* sc) {
    if (sc->input) {
        DestroyWindow(sc->input);
        sc->input = nullptr;
    }
    if (sc->hwnd) {
        DestroyWindow(sc->hwnd);
        sc->hwnd = nullptr;
    }
}

static void scene_paint_one(Scene* sc) {
    if (!sc || !sc->active || sc->hidden || !g_gfx.dc || !sc->target || !sc->swap) return;
    int wall = 0;
    HRESULT hr;
    if (sc->bar_ready) {
        hr = paint_bar_frame(g_gfx.dc.get(), sc->target.get(), sc->scratch, sc, &sc->strip, L_BAR_ALL, &wall);
    } else {
        hr = paint_frame(g_gfx.dc.get(), sc->target.get(), sc->scratch, sc->w, sc->h, g_glass, &sc->strip, L_ALL, &wall);
    }
    if (hr == D2DERR_RECREATE_TARGET || hr == DXGI_ERROR_DEVICE_REMOVED || hr == DXGI_ERROR_DEVICE_RESET) {
        bb_log("WARN", "scene[%d]: device lost during paint hr=0x%08lx, rebuilding", sc->mon, (unsigned long)hr);
        bb_scene_rebuild_all();
        return;
    }
    if (FAILED(hr)) {
        bb_log("ERROR", "scene[%d]: paint failed hr=0x%08lx", sc->mon, (unsigned long)hr);
        return;
    }
    if (sc->fx_group) sc->fx_group->SetOpacity((float)sc->reveal);
    hr = sc->swap->Present(1, 0);
    if (hr == DXGI_ERROR_DEVICE_REMOVED || hr == DXGI_ERROR_DEVICE_RESET) {
        bb_log("WARN", "scene[%d]: device lost during present, rebuilding", sc->mon);
        bb_scene_rebuild_all();
        return;
    }
    if (sc->comp) sc->comp->Commit();
}

static void scene_paint_all(void) {
    for (int i = 0; i < g_scene_count; i++) scene_paint_one(&g_scenes[i]);
}

static void apply_scene_regions(Scene* sc) {
    if (!sc || !sc->active) return;
    if (!sc->bar_ready) {
        if (sc->hwnd) {
            HRGN full = CreateRectRgn(0, 0, sc->w, sc->h);
            if (full) SetWindowRgn(sc->hwnd, full, TRUE);
        }
        if (sc->input) {
            HRGN full = CreateRectRgn(0, 0, sc->w, sc->h);
            if (full) SetWindowRgn(sc->input, full, TRUE);
        }
        return;
    }
    const bb_layout& L = sc->layout;
    float base_r = (float)(g_glass.radius_px < 0 ? 0 : g_glass.radius_px);
    int margin = 6;
    HRGN show = nullptr;
    HRGN input = nullptr;
    if (L.shown > 0 && L.apps_w > 0 && L.apps_h > 0) {
        int x = L.apps_x, y = L.apps_y, w = L.apps_w, h = L.apps_h;
        int r = (int)base_r;
        if (r > w / 2) r = w / 2;
        if (r > h / 2) r = h / 2;
        HRGN a = CreateRoundRectRgn(x - margin, y - margin, x + w + margin, y + h + margin,
                                    (r + margin) * 2, (r + margin) * 2);
        HRGN b = CreateRectRgn(x, y, x + w, y + h);
        if (a) {
            if (!show) show = a; else { CombineRgn(show, show, a, RGN_OR); DeleteObject(a); }
        }
        if (b) {
            if (!input) input = b; else { CombineRgn(input, input, b, RGN_OR); DeleteObject(b); }
        }
    }
    if (L.clock_w > 0 && L.clock_h > 0) {
        int x = L.clock_x, y = L.clock_y, w = L.clock_w, h = L.clock_h;
        int r = (int)base_r;
        if (r > w / 2) r = w / 2;
        if (r > h / 2) r = h / 2;
        HRGN a = CreateRoundRectRgn(x - margin, y - margin, x + w + margin, y + h + margin,
                                    (r + margin) * 2, (r + margin) * 2);
        HRGN b = CreateRectRgn(x, y, x + w, y + h);
        if (a) {
            if (!show) show = a; else { CombineRgn(show, show, a, RGN_OR); DeleteObject(a); }
        }
        if (b) {
            if (!input) input = b; else { CombineRgn(input, input, b, RGN_OR); DeleteObject(b); }
        }
    }
    if (!show) show = CreateRectRgn(0, 0, sc->w, sc->h);
    if (!input) input = CreateRectRgn(0, 0, sc->w, sc->h);
    if (sc->hwnd) SetWindowRgn(sc->hwnd, show, TRUE); else if (show) DeleteObject(show);
    if (sc->input) {
        SetWindowRgn(sc->input, input, TRUE);
        if (!IsWindowVisible(sc->input)) ShowWindow(sc->input, SW_SHOWNOACTIVATE);
    } else if (input) {
        DeleteObject(input);
    }
}

static void set_scenes_visible(bool visible) {
    for (int i = 0; i < g_scene_count; i++) {
        Scene* sc = &g_scenes[i];
        if (!sc->active) continue;
        sc->hidden = !visible;
        if (sc->hwnd) {
            if (visible) {
                ShowWindow(sc->hwnd, SW_SHOWNOACTIVATE);
                SetWindowPos(sc->hwnd, HWND_TOPMOST, sc->strip.left, sc->strip.top, sc->w, sc->h,
                             SWP_NOACTIVATE | SWP_SHOWWINDOW);
            } else {
                ShowWindow(sc->hwnd, SW_HIDE);
            }
        }
        if (sc->input) {
            if (visible) ShowWindow(sc->input, SW_SHOWNOACTIVATE);
            else ShowWindow(sc->input, SW_HIDE);
        }
        if (visible) scene_paint_one(sc);
    }
}

static bool create_scene(int mon, const RECT& monrect, const RECT& strip, int dpi) {
    if (g_scene_count >= MAX_SCENES) return false;
    Scene* sc = &g_scenes[g_scene_count];
    sc->mon = mon;
    sc->monrect = monrect;
    sc->strip = strip;
    sc->dpi = dpi;
    sc->w = (int)(strip.right - strip.left);
    sc->h = (int)(strip.bottom - strip.top);
    sc->bar_ready = false;
    sc->hidden = false;
    sc->active = false;
    sc->reveal = g_last_reveal;
    memset(&sc->layout, 0, sizeof sc->layout);
    memset(sc->hover, 0, sizeof sc->hover);
    memset(sc->order, 0, sizeof sc->order);
    sc->order_n = 0;
    sc->clock_time[0] = 0;
    sc->clock_date[0] = 0;
    if (sc->w <= 0 || sc->h <= 0) return false;

    HINSTANCE hi = GetModuleHandleW(NULL);
    DWORD ex_show = WS_EX_TOOLWINDOW | WS_EX_NOACTIVATE | WS_EX_TRANSPARENT | WS_EX_NOREDIRECTIONBITMAP | WS_EX_TOPMOST;
    sc->hwnd = CreateWindowExW(ex_show, BB_SHOW_CLASS_NAME, L"BloodBar", WS_POPUP, strip.left, strip.top,
                               sc->w, sc->h, nullptr, nullptr, hi, nullptr);
    if (!sc->hwnd) {
        bb_log("ERROR", "scene[%d]: show window failed err=%lu", mon, (unsigned long)GetLastError());
        return false;
    }
    DWORD ex_in = WS_EX_TOOLWINDOW | WS_EX_NOACTIVATE | WS_EX_TOPMOST | WS_EX_LAYERED;
    sc->input = CreateWindowExW(ex_in, BB_INPUT_CLASS_NAME, L"BloodBar Input", WS_POPUP, strip.left, strip.top,
                                sc->w, sc->h, nullptr, nullptr, hi, nullptr);
    if (sc->input) {
        SetPropW(sc->input, L"bb_mon", (HANDLE)(intptr_t)(mon + 1));
        SetLayeredWindowAttributes(sc->input, 0, 1, LWA_ALPHA);
        HRGN rgn = CreateRectRgn(0, 0, sc->w, sc->h);
        if (rgn) SetWindowRgn(sc->input, rgn, TRUE);
    } else {
        bb_log("WARN", "scene[%d]: input window failed err=%lu", mon, (unsigned long)GetLastError());
    }
    int acr = enable_acrylic(sc->hwnd, 0x00000000u);
    bb_log("INFO", "scene[%d] acrylic=%d", mon, acr);
    if (!scene_create_targets(sc)) {
        release_scene_graphics(sc);
        destroy_scene_windows(sc);
        return false;
    }
    sc->active = true;
    g_scene_count++;
    apply_scene_regions(sc);
    scene_paint_one(sc);
    ShowWindow(sc->hwnd, SW_SHOWNOACTIVATE);
    SetWindowPos(sc->hwnd, HWND_TOPMOST, strip.left, strip.top, sc->w, sc->h, SWP_NOACTIVATE | SWP_SHOWWINDOW);
    return true;
}

/* ------------------------------------------------------------------------ */
/* Auto-hide and monitor helpers                                             */

static bool pt_in_rect(POINT p, const RECT& r) {
    return p.x >= r.left && p.x < r.right && p.y >= r.top && p.y < r.bottom;
}

static int monitor_at_point(POINT p) {
    int n = bb_monitor_count();
    for (int i = 0; i < n; i++) {
        RECT r;
        if (bb_monitor_rect_at(i, &r) && pt_in_rect(p, r)) return i;
    }
    return -1;
}

static Scene* scene_for_monitor(int mon) {
    for (int i = 0; i < g_scene_count; i++) {
        if (g_scenes[i].mon == mon) return &g_scenes[i];
    }
    return nullptr;
}

static bool foreground_fullscreen_on(int mon) {
    HWND fg = GetForegroundWindow();
    if (fg == nullptr || !IsWindowVisible(fg)) return false;
    WCHAR cls[128];
    if (GetClassNameW(fg, cls, 128) <= 0) return false;
    if (wcscmp(cls, BB_MSG_CLASS_NAME) == 0 || wcscmp(cls, BB_SHOW_CLASS_NAME) == 0 ||
        wcscmp(cls, BB_INPUT_CLASS_NAME) == 0 || wcscmp(cls, L"Progman") == 0 ||
        wcscmp(cls, L"WorkerW") == 0 || wcscmp(cls, L"Shell_TrayWnd") == 0 ||
        wcscmp(cls, L"Shell_SecondaryTrayWnd") == 0)
        return false;
    DWORD pid = 0;
    GetWindowThreadProcessId(fg, &pid);
    if (pid == GetCurrentProcessId()) return false;
    RECT mr;
    if (mon < 0 || !bb_monitor_rect_at(mon, &mr)) return false;
    RECT wr;
    if (!GetWindowRect(fg, &wr)) return false;
    return wr.left <= mr.left && wr.top <= mr.top && wr.right >= mr.right && wr.bottom >= mr.bottom;
}

void bb_scene_edge_tick(void) {
    if (!g_cfg_auto_hide || g_scene_count == 0) return;
    POINT p;
    if (!GetCursorPos(&p)) return;
    bool btn_down = (GetAsyncKeyState(VK_LBUTTON) & 0x8000) != 0;
    int mon = monitor_at_point(p);
    Scene* sc = scene_for_monitor(mon);
    if (g_auto_hidden) {
        if (btn_down) return;
        if (sc != nullptr) {
            int edge = sc->strip.top <= sc->monrect.top + 4 ? 1 : 0;
            int band = 2;
            bool at_edge = edge ? (p.y <= sc->monrect.top + band) : (p.y >= sc->monrect.bottom - band);
            if (at_edge && !foreground_fullscreen_on(mon)) {
                set_scenes_visible(true);
                g_auto_hidden = false;
                bb_log("INFO", "auto-hide: show");
            }
        }
        return;
    }
    if (btn_down) return;
    if (sc == nullptr) {
        if (mon >= 0) {
            set_scenes_visible(false);
            g_auto_hidden = true;
            bb_log("INFO", "auto-hide: hide (cursor left bar monitor)");
        }
        return;
    }
    if (foreground_fullscreen_on(mon)) {
        set_scenes_visible(false);
        g_auto_hidden = true;
        bb_log("INFO", "auto-hide: hide (fullscreen)");
        return;
    }
    int threshold = (int)(80 * sc->dpi / 96);
    if (threshold < 24) threshold = 24;
    bool at_top = sc->strip.top <= sc->monrect.top + 4;
    int dist = at_top ? p.y - sc->strip.bottom : sc->strip.top - p.y;
    if (dist > threshold) {
        set_scenes_visible(false);
        g_auto_hidden = true;
        bb_log("INFO", "auto-hide: hide (cursor far from bar)");
    }
}

void bb_scene_rebuild_all(void) {
    if (g_scene_count == 0) return;
    bb_log("INFO", "scene rebuild: all");
    double rev = g_last_reveal;
    bb_scene_stop();
    if (bb_scene_start() == BB_OK) bb_scene_reveal(rev);
}

/* ------------------------------------------------------------------------ */
/* Public C ABI                                                              */

int32_t bb_scene_apply(int32_t backdrop, int32_t blur_px, uint32_t tint,
                       uint32_t rim, int32_t rim_width_px, uint32_t shadow,
                       int32_t shadow_blur_px, int32_t shadow_dy_px,
                       int32_t radius_px, int32_t inset_px) {
    if (backdrop != BB_BACKDROP_SOLID && backdrop != BB_BACKDROP_WALLPAPER && backdrop != BB_BACKDROP_LIVE) {
        bb_log("ERROR", "scene apply: invalid backdrop %d", (int)backdrop);
        return BB_ERR_GENERIC;
    }
    if (blur_px < 0) blur_px = 0;
    if (blur_px > 128) blur_px = 128;
    if (rim_width_px < 0) rim_width_px = 0;
    if (rim_width_px > 64) rim_width_px = 64;
    if (shadow_blur_px < 0) shadow_blur_px = 0;
    if (shadow_blur_px > 128) shadow_blur_px = 128;
    if (shadow_dy_px < -128) shadow_dy_px = -128;
    if (shadow_dy_px > 128) shadow_dy_px = 128;
    if (radius_px < 0) radius_px = 0;
    if (radius_px > 1024) radius_px = 1024;
    if (inset_px < 0) inset_px = 0;
    if (inset_px > 1024) inset_px = 1024;
    g_glass.backdrop = backdrop;
    g_glass.blur_px = blur_px;
    g_glass.tint = tint;
    g_glass.rim = rim;
    g_glass.rim_width_px = rim_width_px;
    g_glass.shadow = shadow;
    g_glass.shadow_blur_px = shadow_blur_px;
    g_glass.shadow_dy_px = shadow_dy_px;
    g_glass.radius_px = radius_px;
    g_glass.inset_px = inset_px;
    if (g_scene_count > 0) {
        for (int i = 0; i < g_scene_count; i++) apply_scene_regions(&g_scenes[i]);
        scene_paint_all();
    }
    return BB_OK;
}

int32_t bb_scene_label(const char* left_utf8, const char* right_utf8) {
    if (left_utf8 != nullptr) {
        strncpy(g_label_left, left_utf8, sizeof g_label_left - 1);
        g_label_left[sizeof g_label_left - 1] = 0;
    }
    if (right_utf8 != nullptr) {
        strncpy(g_label_right, right_utf8, sizeof g_label_right - 1);
        g_label_right[sizeof g_label_right - 1] = 0;
    }
    for (int i = 0; i < g_scene_count; i++) {
        if (!g_scenes[i].bar_ready) scene_paint_one(&g_scenes[i]);
    }
    return BB_OK;
}

int32_t bb_scene_reveal(double reveal) {
    if (reveal < 0.0) reveal = 0.0;
    if (reveal > 1.0) reveal = 1.0;
    g_last_reveal = reveal;
    for (int i = 0; i < g_scene_count; i++) {
        Scene* sc = &g_scenes[i];
        sc->reveal = reveal;
        if (sc->active && sc->fx_group && sc->comp) {
            sc->fx_group->SetOpacity((float)reveal);
            sc->comp->Commit();
        }
    }
    return BB_OK;
}

int32_t bb_scene_start(void) {
    if (g_scene_count > 0) return BB_OK;
    if (!register_classes()) {
        bb_log("ERROR", "scene: class registration failed");
        return BB_ERR_GENERIC;
    }
    if (gfx_init() != BB_OK) {
        bb_log("ERROR", "scene: graphics init failed");
        return BB_ERR_GENERIC;
    }
    int mcount = bb_monitor_count();
    if (mcount <= 0) {
        bb_log("WARN", "scene: no monitors");
        gfx_release();
        return BB_NOTHING;
    }
    RECT tray;
    int have_tray = bb_tray_capture_rect(&tray) ? 1 : 0;
    int edge_top = 1;
    if (g_cfg_pos == 2) {
        edge_top = 0;
    } else if (g_cfg_pos == 1) {
        edge_top = 1;
    } else if (have_tray) {
        POINT tc;
        tc.x = (tray.left + tray.right) / 2;
        tc.y = (tray.top + tray.bottom) / 2;
        int tmon = monitor_at_point(tc);
        RECT mr;
        if (tmon >= 0 && bb_monitor_rect_at(tmon, &mr)) edge_top = tray.top <= mr.top + 4 ? 1 : 0;
    }
    int base_dpi = 96;
    int base_h = 0;
    for (int i = 0; i < mcount; i++) {
        bb_metrics m;
        if (bb_monitor_metrics(i, &m) == BB_OK && m.primary) {
            base_dpi = m.dpi;
            break;
        }
        if (i == mcount - 1) {
            bb_metrics m2;
            if (bb_monitor_metrics(0, &m2) == BB_OK) base_dpi = m2.dpi;
        }
    }
    if (base_dpi < 48) base_dpi = 96;
    if (have_tray) {
        int th = (int)(tray.bottom - tray.top);
        if (th >= 20 && th <= 200) base_h = th;
    }
    if (base_h <= 0) base_h = 48 * base_dpi / 96;

    for (int i = 0; i < mcount; i++) {
        bb_metrics m;
        if (bb_monitor_metrics(i, &m) != BB_OK) continue;
        if (!g_cfg_all_mon && !m.primary) continue;
        RECT mr;
        if (!bb_monitor_rect_at(i, &mr)) continue;
        int h = base_h * m.dpi / base_dpi;
        if (h < 24) h = 24;
        if (h > 200) h = 200;
        RECT strip;
        strip.left = mr.left;
        strip.right = mr.right;
        if (edge_top) {
            strip.top = mr.top;
            strip.bottom = mr.top + h;
        } else {
            strip.bottom = mr.bottom;
            strip.top = mr.bottom - h;
        }
        int eff_dpi = h * 96 / 48;
        if (eff_dpi < 96) eff_dpi = 96;
        if (!create_scene(i, mr, strip, eff_dpi)) {
            bb_log("WARN", "scene: monitor %d failed", i);
        }
    }
    if (g_scene_count == 0) {
        bb_log("ERROR", "scene: no scene created");
        gfx_release();
        return BB_ERR_GENERIC;
    }
    bb_apps_init(bb_winmsg_hwnd());
    bb_log("INFO", "scene started scenes=%d edge=%s base_h=%d base_dpi=%d align=%d auto_hide=%d all_monitors=%d",
           g_scene_count, edge_top ? "top" : "bottom", base_h, base_dpi, (int)g_cfg_align, (int)g_cfg_auto_hide,
           (int)g_cfg_all_mon);
    if (g_cfg_auto_hide) {
        bb_winmsg_set_timer(BB_TIMER_EDGE, 30);
        g_auto_hidden = true;
        set_scenes_visible(false);
    }
    return BB_OK;
}

int32_t bb_scene_stop(void) {
    bb_winmsg_kill_timer(BB_TIMER_EDGE);
    for (int i = 0; i < g_scene_count; i++) {
        Scene* sc = &g_scenes[i];
        release_scene_graphics(sc);
        destroy_scene_windows(sc);
        sc->active = false;
        sc->bar_ready = false;
        sc->hidden = false;
    }
    g_scene_count = 0;
    g_auto_hidden = false;
    icon_cache_clear();
    bb_apps_shutdown();
    gfx_release();
    return BB_OK;
}

int32_t bb_scene_config(int32_t align, int32_t position, int32_t auto_hide, int32_t all_monitors) {
    if (align != 0 && align != 1) align = 1;
    if (position < 0 || position > 2) position = 0;
    auto_hide = auto_hide ? 1 : 0;
    all_monitors = all_monitors ? 1 : 0;
    bool changed = align != g_cfg_align || position != g_cfg_pos || auto_hide != g_cfg_auto_hide ||
                   all_monitors != g_cfg_all_mon;
    g_cfg_align = align;
    g_cfg_pos = position;
    g_cfg_auto_hide = auto_hide;
    g_cfg_all_mon = all_monitors;
    if (changed && g_scene_count > 0) {
        double rev = g_last_reveal;
        bb_scene_stop();
        if (bb_scene_start() == BB_OK) bb_scene_reveal(rev);
    }
    return BB_OK;
}

int32_t bb_scene_bar(int32_t mon, const bb_layout* layout,
                     const double* hover, size_t hover_count,
                     const uint64_t* order, size_t order_count) {
    if (layout == nullptr) return BB_ERR_GENERIC;
    Scene* sc = scene_for_monitor(mon);
    if (sc == nullptr) return BB_ERR_GENERIC;
    sc->layout = *layout;
    memset(sc->hover, 0, sizeof sc->hover);
    if (hover != nullptr) {
        size_t n = hover_count < 24 ? hover_count : 24;
        for (size_t i = 0; i < n; i++) sc->hover[i] = hover[i];
    }
    memset(sc->order, 0, sizeof sc->order);
    sc->order_n = 0;
    if (order != nullptr) {
        size_t n = order_count < 24 ? order_count : 24;
        for (size_t i = 0; i < n; i++) sc->order[i] = order[i];
        sc->order_n = (int)n;
    }
    sc->bar_ready = true;
    apply_scene_regions(sc);
    scene_paint_one(sc);
    return BB_OK;
}

int32_t bb_scene_clock(const char* time_utf8, const char* date_utf8) {
    WCHAR wt[16], wd[40];
    wt[0] = 0;
    wd[0] = 0;
    if (time_utf8 != nullptr) bb_utf8_to_utf16(time_utf8, wt, 16);
    if (date_utf8 != nullptr) bb_utf8_to_utf16(date_utf8, wd, 40);
    for (int i = 0; i < g_scene_count; i++) {
        wcsncpy(g_scenes[i].clock_time, wt, 15);
        g_scenes[i].clock_time[15] = 0;
        wcsncpy(g_scenes[i].clock_date, wd, 39);
        g_scenes[i].clock_date[39] = 0;
        if (g_scenes[i].bar_ready) scene_paint_one(&g_scenes[i]);
    }
    return BB_OK;
}

int32_t bb_monitor_bar_h(int32_t index) {
    Scene* sc = scene_for_monitor(index);
    return sc != nullptr ? sc->h : 0;
}

int32_t bb_gfx_cleanup(void) {
    /* Device-bound render objects must go before bb_scene_stop releases the
       device and graphics core. */
    g_render.target.reset();
    g_render.scratch.reset();
    g_render.tex.reset();
    g_render.staging.reset();
    g_render.surf.reset();
    g_render.wic_bitmap.reset();
    g_render.inited = false;
    bb_scene_stop();
    gfx_release();
    return BB_OK;
}

static int render_prepare(void) {
    if (g_render.inited) return 1;
    if (gfx_init() != BB_OK) return 0;
    if (!g_gfx.wic) {
        bb_log("ERROR", "render: WIC unavailable");
        return 0;
    }
    HRESULT hr = g_gfx.wic->CreateBitmap(RENDER_W, RENDER_H, GUID_WICPixelFormat32bppPBGRA,
                                         WICBitmapCacheOnLoad, g_render.wic_bitmap.put());
    if (FAILED(hr)) {
        bb_log("ERROR", "render: WIC CreateBitmap hr=0x%08lx", (unsigned long)hr);
        return 0;
    }
    D2D1_SIZE_U sz;
    sz.width = RENDER_W;
    sz.height = RENDER_H;
    D2D1_BITMAP_PROPERTIES1 bp = D2D1::BitmapProperties1(
        D2D1_BITMAP_OPTIONS_TARGET,
        D2D1::PixelFormat(DXGI_FORMAT_B8G8R8A8_UNORM, D2D1_ALPHA_MODE_PREMULTIPLIED), 96.0f, 96.0f);
    hr = g_gfx.dc->CreateBitmap(sz, nullptr, 0, &bp, g_render.target.put());
    if (FAILED(hr)) {
        bb_log("ERROR", "render: target bitmap hr=0x%08lx", (unsigned long)hr);
        return 0;
    }
    hr = g_render.target->GetSurface(g_render.surf.put());
    if (FAILED(hr)) {
        bb_log("ERROR", "render: target surface hr=0x%08lx", (unsigned long)hr);
        return 0;
    }
    hr = g_render.surf->QueryInterface(__uuidof(ID3D11Texture2D), (void**)g_render.tex.put());
    if (FAILED(hr)) {
        bb_log("ERROR", "render: target texture hr=0x%08lx", (unsigned long)hr);
        return 0;
    }
    D3D11_TEXTURE2D_DESC td;
    memset(&td, 0, sizeof td);
    td.Width = RENDER_W;
    td.Height = RENDER_H;
    td.MipLevels = 1;
    td.ArraySize = 1;
    td.Format = DXGI_FORMAT_B8G8R8A8_UNORM;
    td.SampleDesc.Count = 1;
    td.Usage = D3D11_USAGE_STAGING;
    td.CPUAccessFlags = D3D11_CPU_ACCESS_READ;
    hr = g_gfx.d3d->CreateTexture2D(&td, nullptr, g_render.staging.put());
    if (FAILED(hr)) {
        bb_log("ERROR", "render: staging texture hr=0x%08lx", (unsigned long)hr);
        return 0;
    }
    g_render.inited = true;
    return 1;
}

/* <out without .png>.layers */
static int layers_dir(const char* out_utf8, WCHAR* dir, size_t cap) {
    WCHAR wpath[BB_MAX_PATH];
    if (!bb_utf8_to_utf16(out_utf8, wpath, BB_MAX_PATH)) return 0;
    size_t n = wcslen(wpath);
    if (n >= 4 && _wcsnicmp(wpath + n - 4, L".png", 4) == 0) n -= 4;
    wpath[n] = 0;
    bb_wappend(wpath, BB_MAX_PATH, L".layers");
    CreateDirectoryW(wpath, nullptr);
    if (GetFileAttributesW(wpath) == INVALID_FILE_ATTRIBUTES) return 0;
    if (wcslen(wpath) + 1 >= cap) return 0;
    wcscpy(dir, wpath);
    return 1;
}

int32_t bb_render_view(int32_t view, const char* path_utf8, int32_t layers) {
    if (view != BB_VIEW_BAR) {
        bb_log("ERROR", "render: unknown view %d", (int)view);
        return BB_ERR_GENERIC;
    }
    if (path_utf8 == nullptr || path_utf8[0] == 0) {
        bb_log("ERROR", "render: empty output path");
        return BB_ERR_GENERIC;
    }
    if (!render_prepare()) {
        bb_gfx_cleanup();
        return BB_ERR_GENERIC;
    }
    int wall = 0;
    HRESULT hr = paint_frame(g_gfx.dc.get(), g_render.target.get(), g_render.scratch, RENDER_W, RENDER_H,
                             g_glass, nullptr, L_ALL, &wall);
    if (FAILED(hr)) {
        bb_log("ERROR", "render: paint hr=0x%08lx", (unsigned long)hr);
        return BB_ERR_IO;
    }
    if (!readback_to_wic()) {
        bb_log("ERROR", "render: readback failed");
        return BB_ERR_IO;
    }
    if (!save_png(g_gfx.wic.get(), g_render.wic_bitmap.get(), path_utf8)) {
        bb_log("ERROR", "render: save failed");
        return BB_ERR_IO;
    }
    printf("view=bar\n");
    printf("size=%dx%d\n", RENDER_W, RENDER_H);
    const char* bn = g_glass.backdrop == BB_BACKDROP_WALLPAPER ? "wallpaper"
                      : (g_glass.backdrop == BB_BACKDROP_LIVE ? "live" : "solid");
    printf("backdrop=%s\n", bn);
    printf("wallpaper=%s\n", g_glass.backdrop == BB_BACKDROP_WALLPAPER ? (wall == 1 ? "loaded" : "missing") : "unused");
    printf("out=%s\n", path_utf8);
    if ((layers & L_ALL) != 0) {
        static const char* names[5] = { "shadow", "backdrop", "tint", "rim", "text" };
        static const unsigned bits[5] = { L_SHADOW, L_BACKDROP, L_TINT, L_RIM, L_TEXT };
        WCHAR dir[BB_MAX_PATH];
        if (!layers_dir(path_utf8, dir, BB_MAX_PATH)) {
            bb_log("ERROR", "render: cannot create layers directory");
            return BB_ERR_IO;
        }
        char dir_u8[BB_MAX_PATH * 3];
        bb_utf16_to_utf8(dir, dir_u8, (int)sizeof dir_u8);
        printf("layers_dir=%s\n", dir_u8);
        int emitted = 0;
        for (int i = 0; i < 5; i++) {
            if (((unsigned)layers & bits[i]) == 0) continue;
            int lw = 0;
            hr = paint_frame(g_gfx.dc.get(), g_render.target.get(), g_render.scratch, RENDER_W, RENDER_H,
                             g_glass, nullptr, bits[i], &lw);
            if (FAILED(hr)) {
                bb_log("ERROR", "render: layer %s paint hr=0x%08lx", names[i], (unsigned long)hr);
                return BB_ERR_IO;
            }
            if (!readback_to_wic()) {
                bb_log("ERROR", "render: layer %s readback failed", names[i]);
                return BB_ERR_IO;
            }
            WCHAR lp[MAX_PATH * 2];
            wcscpy(lp, dir);
            bb_wappend(lp, MAX_PATH * 2, L"\\");
            WCHAR wn[32];
            size_t ni = 0;
            for (const char* c = names[i]; *c && ni + 1 < 32; c++) wn[ni++] = (WCHAR)(unsigned char)*c;
            wn[ni] = 0;
            bb_wappend(lp, MAX_PATH * 2, wn);
            bb_wappend(lp, MAX_PATH * 2, L".png");
            char lp_u8[BB_MAX_PATH * 3];
            bb_utf16_to_utf8(lp, lp_u8, (int)sizeof lp_u8);
            if (!save_png(g_gfx.wic.get(), g_render.wic_bitmap.get(), lp_u8)) {
                bb_log("ERROR", "render: layer %s save failed", names[i]);
                return BB_ERR_IO;
            }
            printf("layer=%s\n", names[i]);
            emitted++;
        }
        printf("layers=%d\n", emitted);
    }
    fflush(stdout);
    return BB_OK;
}
