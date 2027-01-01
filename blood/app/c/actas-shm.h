// Wayland compositor buffers for Actas primitives. ui 0.0.29 already does layout,
// HarfBuzz shaping, FreeType rasterization, scale, input and frame scheduling.
#define _GNU_SOURCE
#include "ui_linux.h"
#include "ui_clips.h"
#include <wayland-client.h>
#include <cairo/cairo.h>
#include <pixman.h>
#include <sys/mman.h>
#include <unistd.h>
#include <stdlib.h>
#include <time.h>

// The host requests the frame callback and flushes the display. Keep each buffer
// untouched until the compositor releases it, including across resizes.
typedef struct {
    struct wl_buffer *buffer;
    void *pixels;
    size_t bytes;
    bool busy;
} Page;

typedef struct {
    UiGpu *hardware;
    UiText *text;
    struct wl_shm *shm;
    struct wl_surface *surface;
    uint32_t width, height;
    float scale;
    Page pages[3];
    ClipRect *clips;
    GlyphInst *glyphs;
} Presenter;

// The two windows draw on the same thread. Reuse the font atlas at one scale.
static _Thread_local UiText *shared_text;
static _Thread_local unsigned readers;

static UiText *window_text(Presenter *p) {
    if (p->hardware) return ui_gpu_text(p->hardware);
    ui_text_set_scale(p->text, p->scale);
    return p->text;
}

static void release_page(void *data, struct wl_buffer *buffer) { ((Page *)data)->busy = false; }

static void discard_page(Page *page) {
    if (page->buffer) wl_buffer_destroy(page->buffer);
    if (page->pixels) munmap(page->pixels, page->bytes);
    *page = (Page){0};
}

static bool create_page(Presenter *p, Page *page) {
    static const struct wl_buffer_listener events = {release_page};
    size_t bytes = (size_t)p->width * p->height * 4;
    if (!bytes || bytes > INT32_MAX) return false;
    int fd = memfd_create("actas", MFD_CLOEXEC);
    if (fd < 0) return false;
    void *pixels = ftruncate(fd, bytes) ? MAP_FAILED : mmap(NULL, bytes, PROT_READ | PROT_WRITE, MAP_SHARED, fd, 0);
    struct wl_shm_pool *pool = pixels == MAP_FAILED ? NULL : wl_shm_create_pool(p->shm, fd, bytes);
    close(fd);
    if (pixels == MAP_FAILED) return false;
    page->bytes = bytes;
    page->pixels = pixels;
    if (pool) {
        page->buffer = wl_shm_pool_create_buffer(pool, 0, p->width, p->height, p->width * 4, WL_SHM_FORMAT_ARGB8888);
        wl_shm_pool_destroy(pool);
    }
    if (!page->buffer || wl_buffer_add_listener(page->buffer, &events, page)) {
        discard_page(page);
        return false;
    }
    return true;
}

static void resize_presenter(Presenter *p, uint32_t w, uint32_t h, uint32_t pw, uint32_t ph, float scale) {
    if (p->hardware) return ui_gpu_resize_px(p->hardware, w, h, pw, ph, scale);
    if (!pw) pw = lroundf(w * scale);
    if (!ph) ph = lroundf(h * scale);
    if (pw != p->width || ph != p->height)
        for (unsigned i = 0; i < 3; i++) discard_page(&p->pages[i]);
    p->width = pw;
    p->height = ph;
    p->scale = scale;
}

static void bind_shm(void *data, struct wl_registry *registry, uint32_t id, const char *name, uint32_t version) {
    Presenter *p = data;
    if (!p->shm && !strcmp(name, wl_shm_interface.name))
        p->shm = wl_registry_bind(registry, id, &wl_shm_interface, 1);
}

static void unbind_shm(void *data, struct wl_registry *registry, uint32_t id) {}

static void close_presenter(Presenter *p) {
    if (!p) return;
    for (unsigned i = 0; i < 3; i++) discard_page(&p->pages[i]);
    if (p->shm) wl_shm_destroy(p->shm);
    if (p->text && --readers == 0) { ui_text_destroy(shared_text); shared_text = NULL; }
    if (p->hardware) ui_gpu_destroy(p->hardware);
    free(p->clips);
    free(p->glyphs);
    free(p);
}

static Presenter *open_presenter(const UiSurface *s, uint32_t w, uint32_t h, float scale) {
    Presenter *p = calloc(1, sizeof(*p));
    if (!p) return NULL;
    if (s && s->kind == UI_SURFACE_WAYLAND && !getenv("ACTAS_WGPU")) {
        static const struct wl_registry_listener listener = {bind_shm, unbind_shm};
        struct wl_registry *registry = wl_display_get_registry(s->display);
        if (registry) {
            wl_registry_add_listener(registry, &listener, p);
            wl_display_roundtrip(s->display);
            wl_registry_destroy(registry);
        }
        if (p->shm) {
            p->surface = s->wl_surface;
            if (!shared_text) shared_text = ui_text_create(scale);
            p->text = shared_text;
            if (p->text) readers++;
            p->glyphs = calloc(32768, sizeof(GlyphInst));
            p->clips = calloc(UI_CLIP_CAP, sizeof(ClipRect));
            if (p->text && p->glyphs && p->clips) {
                resize_presenter(p, w, h, 0, 0, scale);
                return p;
            }
        }
    }
    p->hardware = ui_gpu_create(s, w, h, scale);
    if (p->hardware) return p;
    close_presenter(p);
    return NULL;
}

static float srgb(float x) { return x < 0.0031308f ? 12.92f*x : 1.055f * powf(x, 1.0f/2.4f) - 0.055f; }

// theme.blood supplies premultiplied linear values. Cairo composites in sRGB.
static void ink(cairo_t *cr, blood_f16x4 c, blood_f16x4 bg) {
    float a = c[3];
    if (a <= 0) { cairo_set_source_rgba(cr, 0, 0, 0, 0); return; }
    float rgb[3], base[3];
    float coverage = a;
    for (int i = 0; i < 3; i++) {
        base[i] = srgb(bg[i]);
        rgb[i] = srgb(c[i] + bg[i]*(1-a));
        if (rgb[i] > base[i] && base[i] < 1)
            coverage = fmaxf(coverage, (rgb[i] - base[i]) / (1 - base[i]));
    }
    for (int i = 0; i < 3; i++) {
        float premul = rgb[i] - base[i]*(1-coverage);
        rgb[i] = roundf(premul*255) / (255*coverage);
    }
    a = coverage;
    cairo_set_source_rgba(cr, rgb[0], rgb[1], rgb[2], a);
}

static void box(cairo_t *cr, blood_f32x4 rect, blood_f32x4 radii, float inset) {
    float x = rect[0] + inset, y = rect[1] + inset, w = rect[2] - 2*inset, h = rect[3] - 2*inset;
    if (!(radii[0] || radii[1] || radii[2] || radii[3])) { cairo_rectangle(cr, x, y, w, h); return; }
    for (int i = 0; i < 4; i++) {
        float r = fmaxf(0, fminf(radii[i] - inset, fminf(w, h) * .5f));
        cairo_arc(cr, x + (i == 1 || i == 2 ? w-r : r), y + (i < 2 ? r : h-r), r,
                  (i-2)*M_PI_2, (i-1)*M_PI_2);
    }
    cairo_close_path(cr);
}

static void clip_box(cairo_t *cr, ClipRect clip) {
    blood_f32x4 r = clip.rect;
    if (!(r[0] || r[1] || r[2] || r[3])) return;
    box(cr, r, clip.radii, 0);
    cairo_clip(cr);
}

static void paint_quad(cairo_t *cr, const QuadInst *q, const ClipRect *clips, uint32_t count, blood_f16x4 bg) {
    cairo_save(cr);
    if (q->flags & UI_FLAG_CLIP_INDEX) {
        if ((q->flags >> 16) < count) clip_box(cr, clips[q->flags >> 16]);
    } else clip_box(cr, (ClipRect){.rect=q->clip});
    blood_f32x4 r = __builtin_convertvector(q->radii, blood_f32x4);
    if (q->shadow[0] > 0 && q->shadow[3] > 0) {
        blood_f32x4 shadow = q->rect;
        shadow[1] += q->shadow[1];
        for (int j = 1; j <= 12; j++) {
            box(cr, shadow, r, -j * q->shadow[0] / 12);
            cairo_set_source_rgba(cr, 0, 0, 0, q->shadow[3] * (13-j) / 78);
            cairo_fill(cr);
        }
    }
    box(cr, q->rect, r, 0);
    ink(cr, q->fill, bg);
    cairo_fill(cr);
    if (q->border[0] > 0 && q->second_ink[3] > 0) {
        box(cr, q->rect, r, q->border[0]*.5f);
        ink(cr, q->second_ink, bg);
        cairo_set_line_width(cr, q->border[0]);
        cairo_stroke(cr);
    }
    cairo_restore(cr);
}

static uint16_t channel(float value) {
    return (uint16_t)(roundf(255 * fminf(1, fmaxf(0, srgb(value)))) * 257);
}

// Pixel-aligned glyphs fully inside their clip can use Cairo's compositor directly.
static bool inside(Presenter *p, uint32_t slot, uint32_t nc, float x, float y, float w, float h) {
    if (!(x >= 0 && y >= 0 && x+w <= p->width && y+h <= p->height)) return false;
    if (slot >= nc) return true;
    ClipRect clip = p->clips[slot];
    blood_f32x4 r = clip.rect;
    if (!(r[0] || r[1] || r[2] || r[3])) return true;
    blood_f32x4 corner = clip.radii;
    float inset = fmaxf(fmaxf(corner[0], corner[1]), fmaxf(corner[2], corner[3]));
    return x >= (r[0]+inset)*p->scale && x+w <= (r[0]+r[2]-inset)*p->scale &&
           y >= r[1]*p->scale && y+h <= (r[1]+r[3])*p->scale;
}

static void glyphs(Presenter *p, cairo_t *cr, uint32_t ng, uint32_t nc, blood_f16x4 bg) {
    if (!ng) return;
    cairo_surface_t *mask = cairo_image_surface_create_for_data((uint8_t *)ui_text_atlas(p->text),
        CAIRO_FORMAT_A8, UI_ATLAS_DIM, UI_ATLAS_DIM, UI_ATLAS_DIM);
    cairo_surface_t *emoji = NULL;
    cairo_surface_t *target = cairo_get_target(cr);
    pixman_image_t *dst = pixman_image_create_bits(PIXMAN_a8r8g8b8, p->width, p->height,
                         (uint32_t *)cairo_image_surface_get_data(target), cairo_image_surface_get_stride(target));
    pixman_image_t *atlas = pixman_image_create_bits(PIXMAN_a8, UI_ATLAS_DIM, UI_ATLAS_DIM,
                         (uint32_t *)ui_text_atlas(p->text), UI_ATLAS_DIM);
    pixman_image_t *fill = NULL;
    blood_f16x4 tint = {0};
    bool direct = false;
    for (uint32_t i = 0; i < ng; i++) {
        GlyphInst g = p->glyphs[i];
        bool color = g.color[3] < 0;
        int dim = color ? UI_COLOR_ATLAS_DIM : UI_ATLAS_DIM;
        float w = g.uv_size[0] * dim, h = g.uv_size[1] * dim;
        if (!w || !h || g.size[0] <= 0 || g.size[1] <= 0) continue;
        uint32_t slot = g.clip_ix & 0xffff;
        float left = g.pos[0], top = g.pos[1];
        if (dst && atlas && g.color[3] == 1 && g.size[0] == w && g.size[1] == h &&
            left == floorf(left) && top == floorf(top) && inside(p, slot, nc, left, top, w, h)) {
            if (memcmp(&tint, &g.color, sizeof tint)) {
                tint = g.color;
                if (fill) pixman_image_unref(fill);
                pixman_color_t rgb = {channel(tint[0]), channel(tint[1]), channel(tint[2]), 65535};
                fill = pixman_image_create_solid_fill(&rgb);
            }
            if (fill) {
                if (!direct) cairo_surface_flush(target);
                direct = true;
                pixman_image_composite32(PIXMAN_OP_OVER, fill, atlas, dst, 0, 0,
                    g.uv_pos[0]*dim, g.uv_pos[1]*dim, left, top, w, h);
                continue;
            }
        }
        if (direct) { cairo_surface_mark_dirty(target); direct = false; }
        cairo_save(cr);
        if (slot < nc) clip_box(cr, p->clips[slot]);
        cairo_identity_matrix(cr);
        cairo_translate(cr, g.pos[0], g.pos[1]);
        cairo_scale(cr, g.size[0]/w, g.size[1]/h);
        cairo_rectangle(cr, 0, 0, w, h);
        cairo_clip(cr);
        double x = -g.uv_pos[0] * dim, y = -g.uv_pos[1] * dim;
        if (color) {
            if (!emoji) emoji = cairo_image_surface_create_for_data((uint8_t *)ui_text_color_atlas(p->text),
                CAIRO_FORMAT_ARGB32, dim, dim, dim*4);
            cairo_set_source_surface(cr, emoji, x, y);
            cairo_paint_with_alpha(cr, -g.color[3]);
        } else {
            ink(cr, g.color, bg);
            cairo_mask_surface(cr, mask, x, y);
        }
        cairo_restore(cr);
    }
    if (direct) cairo_surface_mark_dirty(target);
    if (fill) pixman_image_unref(fill);
    if (atlas) pixman_image_unref(atlas);
    if (dst) pixman_image_unref(dst);
    cairo_surface_destroy(mask);
    if (emoji) cairo_surface_destroy(emoji);
}

// A rectangular background can replace every pixel in one pass. The panel has transparent corners.
static bool covers_window(const QuadInst *q, const Presenter *p) {
    for (int i = 0; i < 4; i++) if (q->radii[i] || q->clip[i]) return false;
    return !q->flags && !q->border[0] && !q->shadow[0] && !q->rect[0] && !q->rect[1] &&
           q->rect[2]*p->scale == p->width && q->rect[3]*p->scale == p->height;
}

static uint64_t present(Presenter *p, const TriInst *ts, uint32_t nt, const QuadInst *qs, uint32_t nq,
    const TextRun *runs, uint32_t nr, const uint8_t *bytes, uint64_t len, const StrokeInst *ss, uint32_t ns,
    const ImageInst *images, uint32_t ni, const ClipRect *clips, uint32_t nc, float sidebar) {
    if (p->hardware)
        return ui_gpu_render_scene(p->hardware, ts, nt, qs, nq, runs, nr, bytes, len, ss, ns, images, ni, clips, nc, sidebar);
    Page *page = NULL;
    for (unsigned i = 0; i < 3; i++) if (!p->pages[i].busy) { page = &p->pages[i]; break; }
    if (!page || nc > UI_CLIP_CAP || (!page->buffer && !create_page(p, page))) return 0;
    struct timespec start, end;
    clock_gettime(CLOCK_MONOTONIC, &start);
    cairo_surface_t *buf = cairo_image_surface_create_for_data(page->pixels, CAIRO_FORMAT_ARGB32,
        p->width, p->height, p->width * 4);
    cairo_t *cr = cairo_create(buf);
    cairo_surface_destroy(buf);
    cairo_scale(cr, p->scale, p->scale);
    blood_f16x4 bg = {0};
    if (nq && covers_window(qs, p)) {
        cairo_set_operator(cr, CAIRO_OPERATOR_SOURCE);
        ink(cr, qs->fill, bg);
        bg = qs->fill;
        qs++;
        nq--;
    } else cairo_set_operator(cr, CAIRO_OPERATOR_CLEAR);
    cairo_paint(cr);
    cairo_set_operator(cr, CAIRO_OPERATOR_OVER);
    ui_text_begin_frame(window_text(p));
    if (nc) memcpy(p->clips, clips, nc * sizeof(ClipRect));
    uint32_t bands[2][8] = {0};
    for (uint32_t i = 0; i < nq; i++) ui_band_mask_set(bands[!!(qs[i].flags & UI_FLAG_OVERLAY)], ui_draw_band(qs[i].flags));
    for (uint32_t i = 0; i < nt; i++) ui_band_mask_set(bands[!!(ts[i].meta[1] & UI_FLAG_OVERLAY)], ui_tri_band(&ts[i]));
    for (uint32_t i = 0; i < ns; i++) ui_band_mask_set(bands[!!(ss[i].meta[2] & UI_FLAG_OVERLAY)], ui_stroke_band(&ss[i]));
    for (uint32_t i = 0; i < nr; i++) ui_band_mask_set(bands[!!(runs[i].align & UI_RUN_OVERLAY)], ui_run_band(&runs[i]));
    for (int layer = 0; layer < 2; layer++) {
        uint32_t *mask = bands[layer];
        for (uint32_t b = ui_band_mask_next(mask, 0); b <= UI_MAX_DRAW_BAND; b = ui_band_mask_next(mask, b+1)) {
            for (uint32_t i = 0; i < nq; i++) {
                const QuadInst *q = &qs[i];
                if (!!(q->flags & UI_FLAG_OVERLAY) != layer || ui_draw_band(q->flags) != b) continue;
                paint_quad(cr, q, clips, nc, bg);
                if (!bg[3]) bg = q->fill;
            }
            for (uint32_t i = 0; i < nt; i++) {
                const TriInst *t = &ts[i];
                if (!!(t->meta[1] & UI_FLAG_OVERLAY) != layer || ui_tri_band(t) != b) continue;
                cairo_save(cr);
                if (t->meta[0] < nc) clip_box(cr, clips[t->meta[0]]);
                ink(cr, t->ink_a, bg);
                cairo_move_to(cr, t->a[0], t->a[1]);
                cairo_line_to(cr, t->b[0], t->b[1]);
                cairo_line_to(cr, t->c[0], t->c[1]);
                cairo_fill(cr);
                cairo_restore(cr);
            }
            for (uint32_t i = 0; i < ns; i++) {
                const StrokeInst *s = &ss[i];
                if (!!(s->meta[2] & UI_FLAG_OVERLAY) != layer || ui_stroke_band(s) != b) continue;
                cairo_save(cr);
                if (s->meta[0] < nc) clip_box(cr, clips[s->meta[0]]);
                ink(cr, s->ink, bg);
                blood_f32x4 a = s->ctrl, z = s->end_w;
                cairo_set_line_width(cr, 2*z[2]);
                cairo_set_line_cap(cr, CAIRO_LINE_CAP_ROUND);
                if (s->meta[3] == 2) cairo_arc(cr, a[0], a[1], z[0], a[2], a[3]);
                else {
                    cairo_move_to(cr, a[0], a[1]);
                    cairo_line_to(cr, z[0], z[1]);
                }
                cairo_stroke(cr);
                cairo_restore(cr);
            }
            uint32_t count = nc;
            uint32_t ng = ui_text_shape_band(p->text, runs, nr, bytes, len, layer,
                            p->glyphs, 0, 32768, p->clips, &count, UI_CLIP_CAP, nc, b);
            glyphs(p, cr, ng, count, bg);
        }
    }
    bool ok = cairo_status(cr) == CAIRO_STATUS_SUCCESS;
    cairo_destroy(cr);
    if (!ok) return 0;
    page->busy = true;
    wl_surface_attach(p->surface, page->buffer, 0, 0);
    wl_surface_damage(p->surface, 0, 0, INT32_MAX, INT32_MAX);
    wl_surface_commit(p->surface);
    clock_gettime(CLOCK_MONOTONIC, &end);
    return 1 + (end.tv_sec-start.tv_sec)*1000000 + (end.tv_nsec-start.tv_nsec)/1000;
}

// shortcut: Actas draws shapes and glyphs, use ACTAS_WGPU=1 for image uploads or readback.
// Only the ui Linux shell includes this header. Leave its X11 and offscreen GPU paths intact.
#define UiGpu Presenter
#define ui_gpu_create open_presenter
#define ui_gpu_destroy close_presenter
#define ui_gpu_render_scene present
#define ui_gpu_resize_px resize_presenter
#define ui_gpu_resize(p,w,h,s) resize_presenter(p,w,h,0,0,s)
#define ui_gpu_max_dim(p) ((p) && (p)->hardware ? ui_gpu_max_dim((p)->hardware) : UI_MAX_IMAGE_DIM)
#define ui_gpu_text(p) ((p) ? window_text(p) : NULL)
#define ui_gpu_register_face(p,...) ((p)->hardware ? ui_gpu_register_face((p)->hardware,__VA_ARGS__) : ui_text_register_face((p)->text,__VA_ARGS__))
#define ui_gpu_enable_transparency(p) ((p)->hardware ? ui_gpu_enable_transparency((p)->hardware) : (void)0)
#define ui_gpu_retire_swapchain(p) ((p)->hardware ? ui_gpu_retire_swapchain((p)->hardware) : (void)0)
#define ui_gpu_set_icon_run_prefix(p,n) ((p)->hardware ? ui_gpu_set_icon_run_prefix((p)->hardware,n) : (void)0)
#define ui_gpu_set_theme(p,l) ((p)->hardware ? ui_gpu_set_theme((p)->hardware,l) : (void)0)
#define ui_gpu_upload_image(p,...) ((p)->hardware ? ui_gpu_upload_image((p)->hardware,__VA_ARGS__) : 0)
#define ui_gpu_release_image(p,i) ((p)->hardware ? ui_gpu_release_image((p)->hardware,i) : (void)0)
#define ui_gpu_read_pixels(p,...) ((p)->hardware ? ui_gpu_read_pixels((p)->hardware,__VA_ARGS__) : 0)
#define ui_gpu_save_png(p,f) ((p)->hardware && ui_gpu_save_png((p)->hardware,f))
#define ui_gpu_post_next(p,...) ((p)->hardware && ui_gpu_post_next((p)->hardware,__VA_ARGS__))
