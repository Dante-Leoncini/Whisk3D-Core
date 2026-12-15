// ============================================================================
//  PostProcess.cpp - la pila de efectos de postprocesado (ver PostProcess.h): por GPU con shaders, por CPU sin ellos.
// ============================================================================
#include "render/PostProcess.h"
#include "render/MotionVectors.h"   // W3dMotionBlur (el de la CPU)
#include "objects/Camera.h"         // el foco de la camara activa
#include "graphics/w3dGraphics.h"
#include "graphics/w3dTexture.h"              // ReserveScreen / CopyScreen
#include <algorithm>
#include <math.h>
#include <string.h>
#include "base/W3dNoNearFar.h"   // (Windows: windows.h define near/far como macros vacias)

static float Unit(float v) { return v >= 0.0f ? (std::min)(v, 1.0f) : 0.0f; }

static W3dPostOptions gEmptyPost;
static const W3dPostOptions* gPostCur = &gEmptyPost;
void W3dPostUse(const W3dPostOptions* o) { gPostCur = o ? o : &gEmptyPost; }
const W3dPostOptions& W3dCurrentPost() { return *gPostCur; }
#define g_post (*gPostCur)

const char* W3dPostName(int type) {
    static const char* const names[] = { "Film grain", "Depth of field", "Motion blur", "Bloom",
        "RGB Curve", "Color Ramp", "Invert Colors", "Black and White" };
    return type >= 0 && type < W3dPostTypes ? names[type] : "?";
}
int W3dPostNumbers(int type) { return W3dPostColor(type) ? 1 : type == W3dPostBloom ? 6 : 4; }
void W3dPostDefaults(W3dPostEffect& e, int type) {
    e.type = type; e.active = true; e.opt = (type == W3dPostFocus || type == W3dPostBloom);
    for (int k = 0; k < 8; k++) e.v[k] = 0.0f;
    e.col[0] = e.col[1] = e.col[2] = e.col[3] = 1.0f;
    if (type == W3dPostGrain)           { e.v[0] = 0.12f; e.v[1] = 1.0f; }
    else if (type == W3dPostBloom)      { e.v[0] = 1.0f; e.v[1] = 0.8f; e.v[2] = 0.5f; e.v[3] = 1.0f; e.v[4] = 5.0f; e.v[5] = 0.0f; }
    else if (type == W3dPostFocus)       { e.v[0] = 5.0f; e.v[1] = 1.0f; e.v[2] = 1.5f; }
    else if (type == W3dPostMotion) { e.v[0] = 0.5f; }
    else if (W3dPostColor(type)) { e.v[0] = 1.0f; }
    e.mapping = W3dColorMapping(type == W3dPostColorCurve ? 4 : type == W3dPostColorRamp ? 1 : 0);
}
// tildado y que HACE algo: el desenfoque de campo con el foco de la camara y la camara sin profundidad de campo no
// cuenta (ni copia la pantalla ni pide el pase de profundidad)
static bool Live(const W3dPostEffect& e) {
    if (!e.active) return false;
    if (e.type == W3dPostFocus && e.opt && !(CameraActive && CameraActive->dof)) return false;
    if (W3dPostColor(e.type) && !(e.v[0] > 0.0f)) return false;
    return true;
}
bool W3dPostHas() {
    if (!g_post.on) return false;
    for (size_t i = 0; i < g_post.effects.size(); i++) if (Live(g_post.effects[i])) return true;
    return false;
}
static bool HasFrom(int type) {
    if (!g_post.on) return false;
    for (size_t i = 0; i < g_post.effects.size(); i++) if (Live(g_post.effects[i]) && g_post.effects[i].type == type) return true;
    return false;
}
bool W3dPostNeedsDepth() { return HasFrom(W3dPostFocus); }
bool W3dPostNeedsMotion() { return HasFrom(W3dPostMotion); }
bool W3dPostByCPU() { return !w3dEngine::PassesWithShader(); }
float W3dPostDistanceFocus(const W3dPostEffect& e) {
    if (e.opt && CameraActive && CameraActive->dof) return CameraActive->DistanceFocus();
    return e.v[0] > 0.01f ? e.v[0] : 0.01f;
}
bool W3dPostFocusNumbers(const W3dPostEffect& e, int h, float& focus, float& range, float& radiusMax) {
    range = e.v[1];
    radiusMax = e.v[2] * 0.01f * (float)h;
    if (!e.opt) { focus = W3dPostDistanceFocus(e); return radiusMax > 0.5f; }
    if (!CameraActive || !CameraActive->dof) return false;   // la camara es un agujerito: todo nitido
    focus = CameraActive->DistanceFocus();
    // el circulo de confusion de lo que esta en el infinito: la lente vista desde el foco, en la pantalla
    const float lens = CameraActive->LensRadius();
    const float t = tanf(CameraActive->fov * 0.5f * 3.14159265f / 180.0f);
    if (lens <= 0.0f || t < 1e-4f) return false;
    radiusMax = lens / (focus * t) * 0.5f * (float)h;
    if (radiusMax > 0.2f * (float)h) radiusMax = 0.2f * (float)h;   // (un tope: el disco de muestras no da para mas)
    return radiusMax > 0.5f;
}

// ---------------------------------------------------------------------------
//  POR CPU
// ---------------------------------------------------------------------------
static inline unsigned Hash(unsigned x, unsigned y, unsigned s) {
    unsigned h = x * 374761393u + y * 668265263u + s * 2246822519u;
    h = (h ^ (h >> 13)) * 1274126177u;
    return h ^ (h >> 16);
}
static void GrainCPU(unsigned char* rgba, int w, int h, const W3dPostEffect& e, unsigned seed) {
    const int size = (e.v[1] >= 1.0f) ? (int)(e.v[1] + 0.5f) : 1;
    const int k = (int)(e.v[0] * 255.0f);
    const bool color = e.opt;
    for (int y = 0; y < h; y++) for (int x = 0; x < w; x++) {
        const unsigned gx = (unsigned)(x / size), gy = (unsigned)(y / size);
        unsigned char* p = &rgba[((size_t)y * w + x) * 4];
        for (int c = 0; c < 3; c++) {
            const unsigned n = Hash(gx, gy, seed + (color ? (unsigned)c * 977u : 0u)) & 255u;
            int v = (int)p[c] + (((int)n - 128) * k) / 255;
            p[c] = (unsigned char)(v < 0 ? 0 : (v > 255 ? 255 : v));
        }
    }
}
// el radio del circulo de confusion (px) a esa distancia
static inline float RadiusCoC(float z, float focus, float range, float rmax) {
    float r = (fabsf(z - focus) - range * 0.5f) / (range > 0.01f ? range : 0.01f);
    if (r < 0.0f) r = 0.0f; if (r > 1.0f) r = 1.0f;
    return r * rmax;
}
static void FocusCPU(unsigned char* rgba, int w, int h, const float* prof, const W3dPostEffect& e) {
    if (!prof) return;
    static const float kDisk[16][2] = { {1,0}, {-1,0}, {0,1}, {0,-1}, {0.707f,0.707f}, {-0.707f,0.707f}, {0.707f,-0.707f},
        {-0.707f,-0.707f}, {0.5f,0}, {-0.5f,0}, {0,0.5f}, {0,-0.5f}, {0.92f,0.38f}, {-0.38f,0.92f}, {-0.92f,-0.38f}, {0.38f,-0.92f} };
    float focus, range, rmax;
    if (!W3dPostFocusNumbers(e, h, focus, range, rmax)) return;
    std::vector<unsigned char> src(rgba, rgba + (size_t)w * h * 4);
    for (int y = 0; y < h; y++) for (int x = 0; x < w; x++) {
        const float z = prof[(size_t)y * w + x];
        const float r = RadiusCoC(z, focus, range, rmax);
        if (r <= 0.5f) continue;
        const unsigned char* c0 = &src[((size_t)y * w + x) * 4];
        int acc[3] = { c0[0], c0[1], c0[2] }, n = 1;
        for (int s = 0; s < 16; s++) {
            int sx = x + (int)(kDisk[s][0] * r), sy = y + (int)(kDisk[s][1] * r);
            if (sx < 0) sx = 0; if (sx >= w) sx = w - 1; if (sy < 0) sy = 0; if (sy >= h) sy = h - 1;
            const float zs = prof[(size_t)sy * w + sx];
            // (lo que esta delante y nitido no se desparrama sobre lo desenfocado de atras)
            if (zs < z - 0.05f && RadiusCoC(zs, focus, range, rmax) < r * 0.5f) continue;
            const unsigned char* c = &src[((size_t)sy * w + sx) * 4];
            acc[0] += c[0]; acc[1] += c[1]; acc[2] += c[2]; n++;
        }
        unsigned char* p = &rgba[((size_t)y * w + x) * 4];
        p[0] = (unsigned char)(acc[0] / n); p[1] = (unsigned char)(acc[1] / n); p[2] = (unsigned char)(acc[2] / n);
    }
}
// ---- BLOOM ----
// One radius per axis, in full-resolution pixels. Downsample the brightness
// before blurring if the radius would otherwise leave gaps between samples.
static void BloomRadii(const W3dPostEffect& e, int h, float (&radii)[2]) {
    const float radius = h * 0.015f * std::max(0.1f, std::min(e.v[4], 10.0f));
    const float anamorphic = std::max(-1.0f, std::min(e.v[5], 1.0f));
    radii[0] = radius * (1.0f + anamorphic);
    radii[1] = radius * (1.0f - anamorphic);
}
static int BloomScale(float radius, bool simplify, int maxTapsPerSide) {
    int scale = simplify && radius >= 6.0f ? 2 : 1;
    const int taps = simplify ? maxTapsPerSide / 2 : maxTapsPerSide;
    while (radius > scale * taps) scale *= 2;
    return scale;
}
// lo que BRILLA de un color (0..1): recortado al tope, por encima del umbral con la rodilla suave (cuadratica)
static inline void BloomBrightness(float* c, float threshold, float knee, float limit) {
    for (int k = 0; k < 3; k++) if (c[k] > limit) c[k] = limit;
    const float br = c[0] > c[1] ? (c[0] > c[2] ? c[0] : c[2]) : (c[1] > c[2] ? c[1] : c[2]);
    float rq = br - threshold + knee;
    if (rq < 0.0f) rq = 0.0f; if (rq > 2.0f * knee) rq = 2.0f * knee;
    rq = (knee > 0.0f) ? rq * rq / (4.0f * knee + 0.0001f) : 0.0f;
    float f = br - threshold; if (rq > f) f = rq;
    f = (br > 0.0001f) ? f / br : 0.0f; if (f < 0.0f) f = 0.0f;
    for (int k = 0; k < 3; k++) c[k] *= f;
}
static void BlurBloomAxis(const std::vector<float>& src, std::vector<float>& dst, int w, int h,
                          int axis, float radius) {
    const int taps = (int)floorf(radius);
    if (taps == 0) { dst = src; return; }
    const float sigma2 = radius * radius * 0.5f;
    std::vector<float> weights(taps + 1, 1.0f);
    float total = 1.0f;
    for (int i = 1; i <= taps; ++i) {
        weights[i] = expf(-(float)(i * i) / sigma2);
        total += 2.0f * weights[i];
    }
    for (int i = 0; i <= taps; ++i) weights[i] /= total;
    const int length = axis == 0 ? w : h;
    const int stride = axis == 0 ? 3 : w * 3;
    for (int y = 0; y < h; ++y) for (int x = 0; x < w; ++x) {
        const int coord = axis == 0 ? x : y;
        const size_t index = ((size_t)y * w + x) * 3;
        const float* center = &src[index];
        float rgb[3] = { center[0] * weights[0], center[1] * weights[0], center[2] * weights[0] };
        for (int i = 1; i <= taps; ++i) {
            const float* lo = center - std::min(i, coord) * stride;
            const float* hi = center + std::min(i, length - 1 - coord) * stride;
            for (int c = 0; c < 3; ++c) rgb[c] += (lo[c] + hi[c]) * weights[i];
        }
        for (int c = 0; c < 3; ++c) dst[index + c] = rgb[c];
    }
}
static void BloomCPU(unsigned char* rgba, int w, int h, const W3dPostEffect& e, bool simplify) {
    if (e.v[0] <= 0.0f) return;
    float radius[2]; BloomRadii(e, h, radius);
    const int sx = BloomScale(radius[0], simplify, 32), sy = BloomScale(radius[1], simplify, 32);
    const int bw = (w + sx - 1) / sx, bh = (h + sy - 1) / sy;
    std::vector<float> a((size_t)bw * bh * 3, 0.0f), b(a.size());
    const float knee = e.v[1] * e.v[2];
    // Average the extracted highlights over each reduction cell. Extracting
    // before averaging keeps small, bright sources from disappearing.
    for (int by = 0; by < bh; ++by) for (int bx = 0; bx < bw; ++bx) {
        float* out = &a[((size_t)by * bw + bx) * 3];
        const int xEnd = std::min((bx + 1) * sx, w), yEnd = std::min((by + 1) * sy, h);
        for (int y = by * sy; y < yEnd; ++y) for (int x = bx * sx; x < xEnd; ++x) {
            const unsigned char* p = &rgba[((size_t)y * w + x) * 4];
            float c[3] = { p[0] / 255.0f, p[1] / 255.0f, p[2] / 255.0f };
            BloomBrightness(c, e.v[1], knee, e.v[3]);
            for (int k = 0; k < 3; ++k) out[k] += c[k];
        }
        const float area = (float)((xEnd - bx * sx) * (yEnd - by * sy));
        for (int k = 0; k < 3; ++k) out[k] /= area;
    }
    BlurBloomAxis(a, b, bw, bh, 0, radius[0] / sx);
    BlurBloomAxis(b, a, bw, bh, 1, radius[1] / sy);
    const float gain[3] = { e.v[0] * e.col[0] * 255.0f, e.v[0] * e.col[1] * 255.0f, e.v[0] * e.col[2] * 255.0f };
    for (int y = 0; y < h; ++y) {
        const float fy = std::max(0.0f, std::min((y + 0.5f) / sy - 0.5f, float(bh - 1)));
        const int y0 = (int)fy, y1 = std::min(y0 + 1, bh - 1);
        const float dy = fy - y0;
        for (int x = 0; x < w; ++x) {
            const float fx = std::max(0.0f, std::min((x + 0.5f) / sx - 0.5f, float(bw - 1)));
            const int x0 = (int)fx, x1 = std::min(x0 + 1, bw - 1);
            const float dx = fx - x0;
            const float* tl = &a[((size_t)y0 * bw + x0) * 3];
            const float* tr = &a[((size_t)y0 * bw + x1) * 3];
            const float* bl = &a[((size_t)y1 * bw + x0) * 3];
            const float* br = &a[((size_t)y1 * bw + x1) * 3];
            unsigned char* out = &rgba[((size_t)y * w + x) * 4];
            // Stable sub-byte dithering for the float-to-8-bit composite.
            const float rounding = (Hash((unsigned)x, (unsigned)y, 919u) & 255u) / 256.0f;
            for (int c = 0; c < 3; ++c) {
                const float top = tl[c] + (tr[c] - tl[c]) * dx;
                const float bottom = bl[c] + (br[c] - bl[c]) * dx;
                const float light = (top + (bottom - top) * dy) * gain[c];
                out[c] = (unsigned char)std::min(255.0f, std::max(0.0f, out[c] + light + rounding));
            }
        }
    }
}
static unsigned char ColorByte(float value) { return (unsigned char)(Unit(value) * 255.0f + 0.5f); }
static void PostColorCPU(unsigned char* rgba, size_t count, const W3dPostEffect& e, const unsigned char* matte) {
    float table[256][4];
    if (W3dPostUsesMapping(e.type)) W3dColorTable(e.mapping, e.type == W3dPostColorCurve, table);
    const float factor = Unit(e.v[0]);
    for (size_t i = 0; i < count; ++i, rgba += 4) {
        const unsigned a = matte ? matte[i * 4] : 255;
        if (!a) continue;
        unsigned char src[3] = { rgba[0], rgba[1], rgba[2] };
        if (a < 255)
            for (int c = 0; c < 3; ++c)
                src[c] = (unsigned char)(std::min)(255u, (rgba[c] * 255u + a / 2u) / a);
        const float luma = (0.2126f * src[0] + 0.7152f * src[1] + 0.0722f * src[2]) / 255.0f;
        const float* ramp = e.type == W3dPostColorRamp ? table[ColorByte(luma)] : NULL;
        const float mix = ramp ? factor * ramp[3] : factor;
        for (int c = 0; c < 3; ++c) {
            const float old = src[c] / 255.0f;
            float value = luma;
            if (ramp) value = ramp[c];
            else if (e.type == W3dPostColorCurve) value = table[src[c]][c];
            else if (e.type == W3dPostInvert) value = 1.0f - old;
            rgba[c] = ColorByte((old + (Unit(value) - old) * mix) * (a / 255.0f));
        }
    }
}

void W3dPostFilterCPU(unsigned char* rgba, int w, int h, const W3dPostEffect& e, unsigned seed,
                      bool viewport, const unsigned char* matte) {
    if (e.type == W3dPostGrain) GrainCPU(rgba, w, h, e, seed);
    else if (e.type == W3dPostBloom) BloomCPU(rgba, w, h, e, viewport && e.opt);
    else if (W3dPostColor(e.type)) PostColorCPU(rgba, (size_t)w * h, e, matte);
}

void W3dPostCPU(unsigned char* rgba, int w, int h, const float* prof, const unsigned char* vec, unsigned seed,
                bool viewport, const unsigned char* premultipliedMatte) {
    if (!rgba || w <= 0 || h <= 0 || !g_post.on) return;
    std::vector<unsigned char> tmp;
    for (size_t i = 0; i < g_post.effects.size(); i++) {
        const W3dPostEffect& e = g_post.effects[i];
        if (!e.active) continue;
        if (e.type == W3dPostFocus) FocusCPU(rgba, w, h, prof, e);
        else if (e.type != W3dPostMotion)
            W3dPostFilterCPU(rgba, w, h, e, seed + (unsigned)i * 131u, viewport, premultipliedMatte);
        else if (e.type == W3dPostMotion && vec && e.v[0] > 0.0f) {
            tmp.resize((size_t)w * h * 4);
            W3dMotionBlur(rgba, vec, w, h, e.v[0], 12, &tmp[0]);
            memcpy(rgba, &tmp[0], tmp.size());
        }
    }
}

// ---------------------------------------------------------------------------
//  POR GPU: la imagen (y los datos) copiados de la pantalla a texturas; cada efecto, un quad con su shader sobre la
//  pantalla; si sigue otro, la pantalla se vuelve a copiar
// ---------------------------------------------------------------------------
static unsigned gTexImg = 0, gTexProf = 0, gTexVec = 0, gTexBloom = 0;
static int gTexW = 0, gTexH = 0;
static int Pot(int v) { int p = 64; while (p < v) p <<= 1; return p; }
static bool gDataPrevious = false, gPrevProf = false, gPrevMov = false;
static bool ReserveColor(int w, int h) {
    if (w > gTexW || h > gTexH || !gTexImg) {
        gTexW = std::max(gTexW, Pot(w));
        gTexH = std::max(gTexH, Pot(h));
        gTexImg = w3dEngine::ReserveScreen(gTexImg, gTexW, gTexH);
    }
    return gTexImg != 0;
}
static bool ReserveTextures(int w, int h, bool depth, bool motion, bool bloom) {
    namespace gfx = w3dEngine;
    static int dataW = 0, dataH = 0;
    if (!ReserveColor(w, h)) return false;
    if (dataW != gTexW || dataH != gTexH) {
        dataW = gTexW; dataH = gTexH;
        gfx::DeleteTexture(gTexProf);
        gfx::DeleteTexture(gTexVec);
        gfx::DeleteTexture(gTexBloom);
        gTexProf = gTexVec = gTexBloom = 0;
    }
    if (depth && !gTexProf) gTexProf = gfx::ReserveScreen(0, gTexW, gTexH);
    if (motion && !gTexVec) gTexVec = gfx::ReserveScreen(0, gTexW, gTexH);
    if (bloom && !gTexBloom) gTexBloom = gfx::ReserveScreen(0, gTexW, gTexH);
    return true;
}
static void ScreenUV(float* uv, int w, int h) {
    uv[0] = uv[1] = 0.0f;
    uv[2] = (float)w / gTexW;
    uv[3] = (float)h / gTexH;
    if (w3dEngine::CopyScreenFlipped()) std::swap(uv[1], uv[3]);
}
bool W3dFXAAScreen(int x, int y, int w, int h, bool quality) {
    namespace gfx = w3dEngine;
    if (!ReserveColor(w, h)) return false;
    gfx::CopyScreen(gTexImg, x, y, w, h);
    float uv[4]; ScreenUV(uv, w, h);
    const float p[8] = { quality ? 1.0f : 0.0f };
    return gfx::PostEffect(gfx::PostFXAA, gTexImg, 0, gTexW, gTexH, uv, p);
}

void W3dTAAJitter(int sample, float& x, float& y) {
    static const float offsets[W3dTAAJitterSamples][2] = {
        { 0.0f, 0.0f }, { -0.25f, 0.25f }, { 0.25f, -0.25f }, { -0.375f, -0.125f },
        { 0.375f, 0.125f }, { 0.125f, 0.375f }, { -0.125f, -0.375f }, { 0.0f, 0.0f }
    };
    x = offsets[sample % W3dTAAJitterSamples][0];
    y = offsets[sample % W3dTAAJitterSamples][1];
}

W3dTAAScreenHistory::~W3dTAAScreenHistory() {
    w3dEngine::DeleteTexture(color);
    w3dEngine::DeleteTexture(history);
}

bool W3dTAAScreenHistory::Resolve(int x, int y, int w, int h, int samples) {
    namespace gfx = w3dEngine;
    if (texW != Pot(w) || texH != Pot(h) || !color || !history) {
        texW = Pot(w); texH = Pot(h);
        color = gfx::ReserveScreen(color, texW, texH);
        history = gfx::ReserveScreen(history, texW, texH);
        samples = 0;
    }
    if (!color || !history) return false;
    if (samples != 0) {
        gfx::CopyScreen(color, x, y, w, h);
        float uv[4] = { 0.0f, 0.0f, (float)w / texW, (float)h / texH };
        if (gfx::CopyScreenFlipped()) std::swap(uv[1], uv[3]);
        const float p[8] = { (float)samples / (samples + 1) };
        if (!gfx::PostEffect(gfx::PostTemporalAA, color, history, texW, texH, uv, p)) return false;
    }
    gfx::CopyScreen(history, x, y, w, h);
    return true;
}

// The file renderer already has its pixels in RAM. Keep the sequence history
// there and clip it against the same five current samples used by the viewport.
void W3dTAAImage(std::vector<unsigned char>& rgba, std::vector<unsigned char>& history,
                 int w, int h, int samples, bool alpha, bool blend) {
    const bool reuse = blend && history.size() == rgba.size();
    if (!reuse) history = rgba;
    if (alpha) {
        // On the first frame, keep the FXAA result intact and premultiply only the history.
        std::vector<unsigned char>& input = reuse ? rgba : history;
        for (size_t i = 0; i < input.size(); i += 4) {
            const unsigned a = input[i + 3];
            for (int c = 0; c < 3; ++c) input[i + c] = (unsigned char)((input[i + c] * a + 127u) / 255u);
        }
    }
    if (!reuse) return;
    {
        const size_t stride = (size_t)w * 4;
        const int channels = alpha ? 4 : 3;
        const float weight = (float)samples / (samples + 1);
        for (int y = 0; y < h; ++y) {
            for (int x = 0; x < w; ++x) {
                const size_t i = (size_t)y * stride + (size_t)x * 4;
                const unsigned char* c = &rgba[i];
                if (memcmp(c, &history[i], 4) == 0) continue;
                const unsigned char* l = x == 0 ? c : c - 4, *r = x == w - 1 ? c : c + 4;
                const unsigned char* u = y == 0 ? c : c - stride, *d = y == h - 1 ? c : c + stride;
                int clipped[4], delta = 0;
                for (int k = 0; k < channels; ++k) {
                    const int lo = std::min(c[k], std::min(std::min(l[k], r[k]), std::min(u[k], d[k])));
                    const int hi = std::max(c[k], std::max(std::max(l[k], r[k]), std::max(u[k], d[k])));
                    clipped[k] = std::max(lo, std::min(hi, (int)history[i + k]));
                    const int diff = (int)history[i + k] - clipped[k];
                    delta = std::max(delta, diff < 0 ? -diff : diff);
                }
                const float reject = std::max(0.0f, std::min(1.0f, (delta - 8.0f) / 43.0f));
                const float mix = weight * (1.0f - reject * reject * (3.0f - 2.0f * reject));
                for (int k = 0; k < channels; ++k)
                    history[i + k] = (unsigned char)(c[k] + (clipped[k] - c[k]) * mix + 0.5f);
                if (!alpha) history[i + 3] = 255;
            }
        }
        memcpy(&rgba[0], &history[0], rgba.size());
    }
    if (alpha) {
        for (size_t i = 0; i < rgba.size(); i += 4) {
            const unsigned a = rgba[i + 3];
            for (int c = 0; c < 3; ++c)
                rgba[i + c] = a ? (unsigned char)std::min(255u, (rgba[i + c] * 255u + a / 2u) / a) : 0;
        }
    }
}

bool W3dFXAAImage(std::vector<unsigned char>& rgba, std::vector<unsigned char>& scratch,
                  int w, int h, int maxW, int maxH, bool quality) {
    namespace gfx = w3dEngine;
    const int pad = W3dFXAAPadding;
    const int capW = std::min(w, std::max(maxW, 32)), capH = std::min(h, std::max(maxH, 32));
    const int tileW = w <= capW ? w : capW - 2 * pad;
    const int tileH = h <= capH ? h : capH - 2 * pad;
    std::vector<unsigned char> input((size_t)capW * capH * 4);
    std::vector<unsigned char> output((size_t)tileW * tileH * 4);
    scratch.resize(rgba.size());
    const unsigned texture = gfx::UploadRGBA(&input[0], capW, capH, true, false);
    const bool finalBefore = gfx::w3dRenderFinal;
    gfx::w3dRenderFinal = true; // Mobile backends permit offscreen captures during file renders.
    bool ok = texture && gfx::CaptureBegin(capW, capH);
    if (ok) {
        const float p[8] = { quality ? 1.0f : 0.0f, 1.0f };
        for (int y = 0; ok && y < h; y += tileH) {
            for (int x = 0; ok && x < w; x += tileW) {
                const int tw = std::min(tileW, w - x), th = std::min(tileH, h - y);
                const int xs = std::max(0, x - pad), ys = std::max(0, y - pad);
                const int rw = std::min(w, x + tw + pad) - xs;
                const int rh = std::min(h, y + th + pad) - ys;
                // Both coverage and premultiplied color use the same taps to avoid matte fringes.
                for (int row = 0; row < rh; ++row) {
                    const unsigned char* src = &rgba[((size_t)(ys + row) * w + xs) * 4];
                    unsigned char* dst = &input[(size_t)row * rw * 4];
                    for (int col = 0; col < rw; ++col, src += 4, dst += 4) {
                        const unsigned a = src[3];
                        for (int c = 0; c < 3; ++c) dst[c] = (src[c] * a + 127u) / 255u;
                        dst[3] = (unsigned char)a;
                    }
                }
                const float uv[4] = { 0.0f, 0.0f, (float)rw / capW, (float)rh / capH };
                gfx::Viewport(0, 0, rw, rh);
                ok = gfx::UpdateRGBA(texture, 0, 0, rw, rh, &input[0], false) &&
                     gfx::PostEffect(gfx::PostFXAA, texture, 0, capW, capH, uv, p);
                if (!ok) break;
                gfx::ReadPixelsRGBA(x - xs, y - ys, tw, th, &output[0]);
                for (int row = 0; row < th; ++row)
                    memcpy(&scratch[((size_t)(y + row) * w + x) * 4],
                           &output[(size_t)row * tw * 4], (size_t)tw * 4);
            }
        }
        gfx::CaptureFinish();
    }
    gfx::w3dRenderFinal = finalBefore;
    gfx::DeleteTexture(texture);
    if (ok) rgba.swap(scratch);
    return ok;
}
bool W3dPostDataPrevious(int x, int y, int w, int h, void (*drawData)(void*, bool), void* ctx, bool prof, bool mov) {
    namespace gfx = w3dEngine;
    gDataPrevious = false;
    if (!gfx::PassesWithShader() || w <= 0 || h <= 0 || !drawData || !ReserveTextures(w, h, prof, mov, false)) return false;
    gPrevProf = prof && gTexProf; gPrevMov = mov && gTexVec;
    if (gPrevProf) { drawData(ctx, true); gfx::CopyScreen(gTexProf, x, y, w, h); }
    if (gPrevMov) { drawData(ctx, false); gfx::CopyScreen(gTexVec, x, y, w, h); }
    gDataPrevious = true;
    return true;
}
void W3dPostDataForget() { gDataPrevious = false; }
static bool BloomGPU(int x, int y, int w, int h, const W3dPostEffect& e, const float* fullUV, float* mix) {
    namespace gfx = w3dEngine;
    float radius[2]; BloomRadii(e, h, radius);
    const int sx = BloomScale(radius[0], e.opt, 24), sy = BloomScale(radius[1], e.opt, 24);
    int bw = w, bh = h;
    float uv[4]; memcpy(uv, fullUV, sizeof uv);
    unsigned src = gTexImg;
    int scaleX = 1, scaleY = 1;
    bool ok = true;
    do {
        // Four-to-one reductions save a screen copy in the simplified path.
        const int limit = e.opt ? 4 : 2;
        const int stepX = bw > 1 ? std::min(limit, sx / scaleX) : 1;
        const int stepY = bh > 1 ? std::min(limit, sy / scaleY) : 1;
        const int dw = (bw + stepX - 1) / stepX, dh = (bh + stepY - 1) / stepY;
        const float p[8] = { e.v[1], e.v[1] * e.v[2], e.v[3], src == gTexImg ? 1.0f : 0.0f,
                             (float)stepX, (float)stepY, 0.0f, 0.0f };
        gfx::Viewport(x, y, dw, dh);
        ok = gfx::PostEffect(gfx::PostBloomReduce, src, 0, gTexW, gTexH, uv, p);
        if (!ok) break;
        gfx::CopyScreen(gTexBloom, x, y, dw, dh);
        src = gTexBloom;
        bw = dw; bh = dh;
        const float us = (float)bw / w, vs = (float)bh / h;
        uv[0] = fullUV[0] * us; uv[2] = fullUV[2] * us;
        uv[1] = fullUV[1] * vs; uv[3] = fullUV[3] * vs;
        scaleX *= stepX; scaleY *= stepY;
    } while ((scaleX < sx && bw > 1) || (scaleY < sy && bh > 1));

    for (int axis = 0; ok && axis < 2; ++axis) {
        // Sample contiguous texels in the reduced brightness buffer.
        const float r = radius[axis] * (axis == 0 ? (float)bw / w : (float)bh / h);
        if (r < 1.0f || (axis == 0 ? bw : bh) == 1) continue;
        const float p[8] = { r, 0.0f, 0.0f, 0.0f, axis == 0 ? 1.0f : 0.0f, axis == 1 ? 1.0f : 0.0f, 0.0f, 0.0f };
        ok = gfx::PostEffect(gfx::PostBloomBlur, gTexBloom, 0, gTexW, gTexH, uv, p);
        if (ok) gfx::CopyScreen(gTexBloom, x, y, bw, bh);
    }
    gfx::Viewport(x, y, w, h);
    if (!ok) {
        gfx::PostEffect(gfx::PostCopy, gTexImg, 0, gTexW, gTexH, fullUV, NULL);
        return false;
    }
    mix[0] = e.v[0]; mix[1] = (float)bw / w; mix[2] = (float)bh / h;
    mix[4] = e.col[0]; mix[5] = e.col[1]; mix[6] = e.col[2];
    return true;
}
static unsigned PostColorLUT(const W3dPostEffect& e) {
    namespace gfx = w3dEngine;
    static unsigned texture = 0;
    static unsigned char uploaded[256 * 4];
    unsigned char pixels[256 * 4];
    float table[256][4];
    W3dColorTable(e.mapping, e.type == W3dPostColorCurve, table);
    for (int i = 0; i < 256; ++i)
        for (int c = 0; c < 4; ++c) pixels[4 * i + c] = ColorByte(table[i][c]);
    if (!texture) texture = gfx::UploadRGBA(pixels, 256, 1, false, false);
    else if (memcmp(pixels, uploaded, sizeof(pixels)) != 0 &&
             !gfx::UpdateRGBA(texture, 0, 0, 256, 1, pixels, false)) return 0;
    if (texture) memcpy(uploaded, pixels, sizeof(pixels));
    return texture;
}

bool W3dPostGPU(int x, int y, int w, int h, void (*drawData)(void*, bool), void* ctx, float far, unsigned seed) {
    namespace gfx = w3dEngine;
    if (!gfx::PassesWithShader() || w <= 0 || h <= 0 || !W3dPostHas()) return false;
    if (!ReserveTextures(w, h, W3dPostNeedsDepth(), W3dPostNeedsMotion(), HasFrom(W3dPostBloom))) return false;
    gfx::CopyScreen(gTexImg, x, y, w, h);
    // los DATOS que piden los efectos: la profundidad y el movimiento, cada uno en su pase (en 8 bits por canal, sin
    // alfa: la pantalla puede no tenerlo)
    // (dibujados DE ANTEMANO, antes de la escena: W3dPostDataPrevious; si no, aca)
    const bool prof = W3dPostNeedsDepth() && gTexProf && (gDataPrevious ? gPrevProf : drawData != 0);
    const bool mov = W3dPostNeedsMotion() && gTexVec && (gDataPrevious ? gPrevMov : drawData != 0);
    if (prof && !gDataPrevious) { drawData(ctx, true); gfx::CopyScreen(gTexProf, x, y, w, h); }
    if (mov && !gDataPrevious) { drawData(ctx, false); gfx::CopyScreen(gTexVec, x, y, w, h); }
    const bool data = (prof || mov) && !gDataPrevious;
    float uv[4]; ScreenUV(uv, w, h);
    // el ultimo efecto activo (despues de el no hace falta volver a copiar la pantalla)
    int last = -1;
    for (size_t i = 0; i < g_post.effects.size(); i++) if (Live(g_post.effects[i])) last = (int)i;
    // la imagen de nuevo en la pantalla (el pase de datos la piso)
    if (data) gfx::PostEffect(gfx::PostCopy, gTexImg, 0, gTexW, gTexH, uv, NULL);
    for (int i = 0; i <= last; i++) {
        const W3dPostEffect& e = g_post.effects[(size_t)i];
        if (!Live(e)) continue;
        float p[8] = { 0, 0, 0, 0, 0, 0, 0, 0 };
        int ef = -1;
        if (e.type == W3dPostGrain) { ef = gfx::PostGrain; p[0] = e.v[0]; p[1] = e.v[1]; p[2] = (float)((seed + (unsigned)i * 131u) % 997u); p[3] = e.opt ? 1.0f : 0.0f; }
        unsigned dat = 0;
        if (e.type == W3dPostFocus && prof) {
            if (!W3dPostFocusNumbers(e, h, p[0], p[1], p[2])) continue;
            ef = gfx::PostFocus; dat = gTexProf; p[3] = far;
        }
        else if (e.type == W3dPostMotion && mov) { ef = gfx::PostMotion; dat = gTexVec; p[0] = e.v[0]; }
        else if (W3dPostColor(e.type)) {
            ef = gfx::PostColorGrade;
            p[0] = (float)(e.type - W3dPostColorCurve);
            p[1] = Unit(e.v[0]);
            if (W3dPostUsesMapping(e.type)) {
                dat = PostColorLUT(e);
                if (!dat) return false;
            }
        }
        else if (e.type == W3dPostBloom && gTexBloom && e.v[0] > 0.0f) {
            if (!BloomGPU(x, y, w, h, e, uv, p)) return false;
            ef = gfx::PostBloomMix; dat = gTexBloom;
        }
        if (ef < 0) continue;
        if (!gfx::PostEffect(ef, gTexImg, dat, gTexW, gTexH, uv, p)) return false;
        if (i < last) gfx::CopyScreen(gTexImg, x, y, w, h);
    }
    return true;
}
