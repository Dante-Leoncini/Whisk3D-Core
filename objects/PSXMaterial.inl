// Included by Mesh.cpp so the fixed-function targets use the same rasterizer.
// Geometry and colors stay in the mesh. Only the covered samples are submitted,
// in bounded batches, to the current viewport's real depth and blend buffers.
#include "graphics/w3dTexture.h"
#include "render/RenderOptions.h"

namespace psx {
namespace gfx = w3dEngine;
static float Unit(float x) { return x < 0 ? 0 : x > 1 ? 1 : x; }

struct Image {
    const unsigned char* pixels;
    int width, height;
    bool hasAlpha;
    Image() : pixels(NULL), width(0), height(0), hasAlpha(false) {}
    void Load(Texture* t) {
        if (!t || !t->iID) return;
        if (t->psxImageId != t->iID) {
            t->psxPixels.clear();
            if (!W3dPSXReadEditedPixels || !W3dPSXReadEditedPixels(t)) {
                unsigned char* data = NULL;
                if (gfx::DecodeImage(t->path.c_str(), &data, &t->psxWidth, &t->psxHeight) && data)
                    t->psxPixels.assign(data, data + (size_t)t->psxWidth * t->psxHeight * 4);
                gfx::FreeImage(data);
            }
            t->psxHasAlpha = false;
            for (size_t i = 3; i < t->psxPixels.size(); i += 4)
                if (t->psxPixels[i] != 255) {
                    t->psxHasAlpha = true;
                    break;
                }
            t->psxImageId = t->iID;
        }
        if (!t->psxPixels.empty()) {
            pixels = &t->psxPixels[0];
            width = t->psxWidth;
            height = t->psxHeight;
            hasAlpha = t->psxHasAlpha;
        }
    }
    const unsigned char* Sample(float u, float v, bool repeat) const {
        if (repeat) {
            u -= floorf(u);
            v -= floorf(v);
        } else {
            u = Unit(u);
            v = Unit(v);
        }
        const int x = (std::min)((int)(u * width), width - 1);
        const int y = (std::min)((int)(v * height), height - 1);
        return pixels + 4 * ((size_t)y * width + x);
    }
};

struct Lamp {
    Vector3 position, direction;
    const float *diffuse, *specular, *ambient;
    float energy, att[3], cutoff, exponent;
    bool directional;
};
static Vector3 TransformDirection(const Matrix4& m, const Vector3& v) {
    return m * v - Vector3(m.m[12], m.m[13], m.m[14]);
}
// Lights and normals are evaluated in eye space before projection and snapping.
static void Lamps(const Matrix4& view, std::vector<Lamp>& result) {
    Lamp l = Lamp();
    if (!w3dRenderLights) {
        l.position =
            Vector3(MaterialPreviewPosition[0], MaterialPreviewPosition[1], MaterialPreviewPosition[2]).Normalized();
        l.directional = true;
        l.energy = 1;
        l.ambient = MaterialPreviewAmbient;
        l.diffuse = MaterialPreviewDiffuse;
        l.specular = MaterialPreviewSpecular;
        result.push_back(l);
        return;
    }
    for (size_t i = 0; i < Lights.size(); ++i) {
        Light* light = Lights[i];
        if (!light) continue;
        int slot = (int)light->LightID - GL_LIGHT0;
        if (slot < 0 || slot >= MAX_LIGHTS || !(g_w3dLightsOnScene & (1u << slot)) || !light->visible) continue;
        Matrix4 world;
        light->GetWorldMatrix(world);
        Matrix4 eye = view * world;
        l.directional = light->directional;
        l.position = l.directional ? TransformDirection(eye, Vector3(0, 1, 0)).Normalized()
                                   : eye * Vector3(light->position[0], light->position[1], light->position[2]);
        l.direction = TransformDirection(eye, Vector3(0, 0, -1)).Normalized();
        l.diffuse = light->diffuse;
        l.specular = light->specular;
        l.ambient = light->ambient;
        l.energy = (std::max)(0.0f, light->intensity);
        l.att[0] = light->attConstant;
        l.att[1] = light->attLinear;
        l.att[2] = light->attQuadratic;
        l.cutoff = cosf(light->spotCutoff * 0.017453293f);
        l.exponent = light->spotExponent;
        if (light->area && !l.directional) {
            W3dLightAreaAsSpot(light, TransformDirection(world, Vector3(1, 0, 0)).Length(),
                               TransformDirection(world, Vector3(0, 1, 0)).Length(), l.att);
            l.cutoff = 0;
            l.exponent = 1;
        }
        result.push_back(l);
    }
}

struct Vertex {
    float x, y, z, w;
    float uv[4], color[4];
};
static void Shade(Vertex& v, const Material& m, const Vector3& eye, const Vector3& normal, const float tint[3],
                  const GLubyte* color, const std::vector<Lamp>& lamps, bool lit) {
    const Vector3 viewer = (-eye).Normalized();
    float base[3];
    for (int k = 0; k < 3; ++k) {
        base[k] = m.diffuse[k] * tint[k] * (color ? color[k] / 255.f : 1.f);
        v.color[k] = lit ? m.ambient[k] * 0.2f * tint[k] : base[k];
    }
    v.color[3] = m.diffuse[3] * (color ? color[3] / 255.f : 1.f) * (g_xray ? 0.5f : 1.f);
    if (!lit) return;
    for (size_t i = 0; i < lamps.size(); ++i) {
        const Lamp& l = lamps[i];
        Vector3 dir = l.position;
        float power = l.energy;
        if (!l.directional) {
            dir -= eye;
            const float dist = dir.Length();
            if (dist <= 1e-7f) continue;
            dir = dir * (1.f / dist);
            const float den = l.att[0] + dist * (l.att[1] + dist * l.att[2]);
            if (den > 0) power /= den;
            if (l.cutoff > -0.9999f) {
                const float cone = -dir.Dot(l.direction);
                if (cone < l.cutoff) continue;
                power *= powf((std::max)(0.f, cone), l.exponent);
            }
        }
        const float ndl = (std::max)(0.f, normal.Dot(dir));
        const float spec =
            ndl > 0 ? powf(Unit(normal.Dot((dir + viewer).Normalized())), (std::max)(1.f, m.shininess)) : 0;
        for (int k = 0; k < 3; ++k)
            v.color[k] += power * (m.ambient[k] * l.ambient[k] + ndl * base[k] * l.diffuse[k] +
                                   spec * m.specular[k] * l.specular[k]);
    }
    for (int k = 0; k < 3; ++k)
        v.color[k] = Unit(v.color[k]);
}

static Vertex Between(const Vertex& a, const Vertex& b, float t) {
    Vertex v;
    v.x = a.x + (b.x - a.x) * t;
    v.y = a.y + (b.y - a.y) * t;
    v.z = a.z + (b.z - a.z) * t;
    v.w = a.w + (b.w - a.w) * t;
    for (int k = 0; k < 4; ++k) {
        v.uv[k] = a.uv[k] + (b.uv[k] - a.uv[k]) * t;
        v.color[k] = a.color[k] + (b.color[k] - a.color[k]) * t;
    }
    return v;
}
// Clip in homogeneous space before dividing by W. The side planes are handled
// by the raster bounds, so UVs stay affine even as a corner leaves the screen.
static int ClipDepth(const Vertex* src, int n, Vertex* out, float sign) {
    int count = 0;
    for (int i = 0; i < n; ++i) {
        const Vertex& a = src[(i + n - 1) % n];
        const Vertex& b = src[i];
        const float da = a.w + sign * a.z, db = b.w + sign * b.z;
        if ((da < 0) != (db < 0)) out[count++] = Between(a, b, da / (da - db));
        if (db >= 0) out[count++] = b;
    }
    return count;
}

struct Samples {
    enum { Capacity = 1024 };
    float positions[3 * Capacity];
    unsigned char colors[4 * Capacity];
    int count;
    Samples() : count(0) {}
    void Flush() {
        if (!count) return;
        gfx::VertexPointer3f(0, &positions[0]);
        gfx::ColorPointer4ub(&colors[0]);
        gfx::DrawPoints(count);
        count = 0;
    }
};
// Opposite orientations give complementary coverage on shared triangle edges.
struct Edge {
    double dx, dy, c;
    bool inclusive;
    Edge(const Vertex& a, const Vertex& b)
        : dx(b.x - a.x), dy(b.y - a.y), c((double)a.x * b.y - (double)b.x * a.y),
          inclusive(dy > 0 || (dy == 0 && dx < 0)) {}
    double At(double x, double y) const { return dx * y - dy * x + c; }
    bool Covers(double e) const { return e > 0 || (e == 0 && inclusive); }
};
static unsigned char Dither(float channel, int offset) {
    const int eight = (int)(Unit(channel) * 255.f + 0.5f);
    const int five = (std::max)(0, (std::min)(255, eight + offset)) >> 3;
    return (unsigned char)((five << 3) | (five >> 2));
}
static void Triangle(const Vertex& a, const Vertex& b, const Vertex& c, const Image& base, const Image& mask,
                     const Material& mat, int width, int height, int step, Samples& out) {
    const Edge ab(a, b), bc(b, c), ca(c, a);
    const double area = ab.At(c.x, c.y);
    if (area <= 0) return;
    if ((std::min)(a.x, (std::min)(b.x, c.x)) > width || (std::max)(a.x, (std::max)(b.x, c.x)) < 0 ||
        (std::min)(a.y, (std::min)(b.y, c.y)) > height || (std::max)(a.y, (std::max)(b.y, c.y)) < 0)
        return;
    const int x0 = (int)ceil((std::max)(0.f, (std::min)(a.x, (std::min)(b.x, c.x)) / step - 0.5f));
    const int y0 = (int)ceil((std::max)(0.f, (std::min)(a.y, (std::min)(b.y, c.y)) / step - 0.5f));
    const int x1 = (int)floor((std::min)((float)((width - 1) / step), (std::max)(a.x, (std::max)(b.x, c.x)) / step));
    const int y1 = (int)floor((std::min)((float)((height - 1) / step), (std::max)(a.y, (std::max)(b.y, c.y)) / step));
    static const int offsets[4][4] = {{-4, 0, -3, 1}, {2, -2, 3, -1}, {-3, 1, -4, 0}, {3, -1, 2, -2}};
    for (int y = y0; y <= y1; ++y) {
        const float sy = (std::min)((y + 0.5f) * step, height - 0.5f);
        for (int x = x0; x <= x1; ++x) {
            const float sx = (std::min)((x + 0.5f) * step, width - 0.5f);
            const double e0 = bc.At(sx, sy), e1 = ca.At(sx, sy), e2 = ab.At(sx, sy);
            if (!bc.Covers(e0) || !ca.Covers(e1) || !ab.Covers(e2)) continue;
            const float f = (float)(e0 / area), g = (float)(e1 / area), h = (float)(e2 / area);
            float rgba[4];
            for (int k = 0; k < 4; ++k)
                rgba[k] = f * a.color[k] + g * b.color[k] + h * c.color[k];
            if (base.pixels) {
                const unsigned char* t = base.Sample(f * a.uv[0] + g * b.uv[0] + h * c.uv[0],
                                                     f * a.uv[1] + g * b.uv[1] + h * c.uv[1], mat.repeat);
                for (int k = 0; k < 4; ++k)
                    rgba[k] *= t[k] / 255.f;
            }
            if (mask.pixels) {
                const unsigned char* t = mask.Sample(f * a.uv[2] + g * b.uv[2] + h * c.uv[2],
                                                     f * a.uv[3] + g * b.uv[3] + h * c.uv[3], mat.repeat);
                rgba[3] *= (mask.hasAlpha ? t[3] : t[0]) / 255.f;
            }
            if (rgba[3] <= mat.alphaTest) continue;
            float* position = out.positions + 3 * out.count;
            position[0] = 2.f * sx / width - 1.f;
            position[1] = 2.f * sy / height - 1.f;
            position[2] = f * a.z + g * b.z + h * c.z;
            const int offset = offsets[(int)((height - sy) * 240.f / height) & 3][(int)(sx * 240.f / height) & 3];
            unsigned char* color = out.colors + 4 * out.count;
            for (int k = 0; k < 3; ++k)
                color[k] = Dither(rgba[k], offset);
            color[3] = (unsigned char)(Unit(rgba[3]) * 255.f + 0.5f);
            if (++out.count == Samples::Capacity) out.Flush();
        }
    }
}

static void Draw(Mesh& mesh, const Material& m, const MeshIndex* indices, int count, bool generated, bool lighting,
                 const GLfloat* pos, const GLbyte* nor) {
    if (!indices || count < 3 || !pos) return;
    int vp[4];
    gfx::GetViewport(vp);
    const int width = vp[2], height = vp[3];
    if (width <= 0 || height <= 0) return;
    Matrix4 model, projection, inverse, world;
    gfx::GetMatrix(gfx::ModelView, model.m);
    gfx::GetMatrix(gfx::Projection, projection.m);
    Matrix4::InvertAffine(model, inverse);
    mesh.GetWorldMatrix(world);
    std::vector<Lamp> lamps;
    const bool lit = lighting && m.lighting && nor;
    if (lit) Lamps(model * world.Inverse(), lamps);
    const bool mirror =
        Vector3::Cross(Vector3(model.m[0], model.m[1], model.m[2]), Vector3(model.m[4], model.m[5], model.m[6]))
            .Dot(Vector3(model.m[8], model.m[9], model.m[10])) < 0;
    const GLubyte* colors = generated ? mesh.genColor : mesh.vertexColor;
    const float* uv = generated ? mesh.genUV : mesh.UVOfMap(&m, W3D_MAP_BASE);
    const float* alphaUV = generated ? mesh.genUV : mesh.UVOfMap(&m, W3D_MAP_ALPHA);
    if (!generated && !uv) uv = mesh.uv;
    if (!generated && !alphaUV) alphaUV = mesh.uv;
    Image texture, mask;
    if (uv && m.textureOn) texture.Load(m.texture);
    if (alphaUV && m.mapWithTexture[W3D_MAP_ALPHA]) mask.Load(m.mapTex[W3D_MAP_ALPHA]);
    // One point per virtual pixel when it tiles the viewport exactly. Partial
    // viewports use smaller points to preserve coverage and alpha at their borders.
    int step = (std::max)(1, height / 240);
    while (width % step || height % step)
        --step;
    const float snap = height / 240.f * (std::min)(32.f, (std::max)(0.f, m.psxSnap));
    gfx::MixTexturesOff();
    gfx::MaterialMaps(0, 0, 0, 0, 0);
    gfx::ShadowReceive(0);
    gfx::Disable(gfx::Lighting);
    gfx::Disable(gfx::ColorMaterial);
    gfx::Disable(gfx::Texture2D);
    gfx::DisableArray(gfx::NormalArray);
    gfx::DisableArray(gfx::TexCoordArray);
    gfx::EnableArray(gfx::VertexArray);
    gfx::EnableArray(gfx::ColorArray);
    gfx::Color4f(1, 1, 1, 1);
    if (m.diffuse[3] < 1.f || texture.hasAlpha || mask.pixels) {
        gfx::Enable(gfx::Blend);
        if (m.mix)
            gfx::SetMix(m.mix);
        else
            gfx::BlendAlpha();
    }
    gfx::MatrixMode(gfx::Projection);
    gfx::PushMatrix();
    gfx::LoadIdentity();
    gfx::MatrixMode(gfx::ModelView);
    gfx::PushMatrix();
    gfx::LoadIdentity();
    const bool fog = gfx::IsEnabled(gfx::Fog);
    if (fog) gfx::Disable(gfx::Fog);
    gfx::PointSize((float)step);
    // A small vertex cache is enough for adjacent triangles and bounds scratch
    // memory independently of mesh size on ES 1.1 phones.
    static Vertex cache[64];
    int keys[64];
    std::fill(keys, keys + 64, -1);
    static Samples out;
    for (int i = 0; i + 2 < count; i += 3) {
        Vertex tri[3], clipped[8], polygon[8];
        for (int j = 0; j < 3; ++j) {
            const int id = indices[i + j], slot = id & 63;
            Vertex& v = cache[slot];
            if (keys[slot] != id) {
                keys[slot] = id;
                const Vector3 eye = model * Vector3(pos[3 * id], pos[3 * id + 1], pos[3 * id + 2]);
                const Vector3 clip = projection * eye;
                v.x = clip.x;
                v.y = clip.y;
                v.z = clip.z;
                v.w = projection.m[3] * eye.x + projection.m[7] * eye.y + projection.m[11] * eye.z + projection.m[15];
                Vector3 n;
                if (lit) {
                    for (int k = 0; k < 3; ++k)
                        n[k] = inverse.m[4 * k] * nor[3 * id] + inverse.m[4 * k + 1] * nor[3 * id + 1] +
                               inverse.m[4 * k + 2] * nor[3 * id + 2];
                    n = n.Normalized();
                }
                Shade(v, m, eye, n, mesh.tint, colors && m.vertexColor ? colors + 4 * id : NULL, lamps, lit);
                for (int k = 0; k < 2; ++k) {
                    v.uv[k] = (uv ? uv[id * 2 + k] : 0) + m.textureOffset[k];
                    v.uv[k + 2] = alphaUV ? alphaUV[id * 2 + k] : 0;
                }
            }
            tri[j] = v;
        }
        int n = ClipDepth(tri, 3, clipped, 1);
        n = ClipDepth(clipped, n, polygon, -1);
        for (int j = 0; j < n; ++j) {
            Vertex& v = polygon[j];
            if (!(v.w > 0)) {
                n = 0;
                break;
            }
            v.x = (v.x / v.w + 1.f) * (width * 0.5f);
            v.y = (v.y / v.w + 1.f) * (height * 0.5f);
            v.z /= v.w;
            if (snap > 0.0001f) {
                v.x = floorf(v.x / snap + 0.5f) * snap;
                v.y = floorf(v.y / snap + 0.5f) * snap;
            }
        }
        for (int j = 1; j + 1 < n; ++j) {
            const Vertex& a = polygon[0];
            const Vertex& b = polygon[j];
            const Vertex& c = polygon[j + 1];
            const double area = Edge(a, b).At(c.x, c.y);
            if (m.culling && (mirror ? area >= 0 : area <= 0)) continue;
            if (area > 0)
                Triangle(a, b, c, texture, mask, m, width, height, step, out);
            else if (area < 0)
                Triangle(a, c, b, texture, mask, m, width, height, step, out);
        }
    }
    out.Flush();
    if (fog) gfx::Enable(gfx::Fog);
    gfx::PointSize(1);
    gfx::DisableArray(gfx::ColorArray);
    gfx::MatrixMode(gfx::Projection);
    gfx::PopMatrix();
    gfx::MatrixMode(gfx::ModelView);
    gfx::PopMatrix();
    gfx::VertexPointer3f(0, pos);
    if (nor) gfx::NormalPointer3b(nor);
    if (colors) gfx::ColorPointer4ub(colors);
    if (uv) gfx::TexCoordPointer2f(0, uv);
}
} // namespace psx
