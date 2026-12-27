// Mesh.cpp shares clipping, vertex lighting and snapping across backends.
// Programmable hardware draws triangles, while fixed-function targets draw pixel batches.
#include "base/w3dlog.h"
#include "graphics/w3dTexture.h"
#include "graphics/PSXRaster.h"
#include "render/RenderOptions.h"
#include "render/ScreenShaderFrame.h"

bool (*W3dPSXShadowForMesh)(Mesh*, PSXShadowMask&) = NULL;

PSXPointShadows W3dPSXPointShadows = {};
const float* W3dPSXAtlasData = NULL;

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

// Layer UVs refer to the original three corners even after clipping and adaptive subdivision.
struct LayerSample {
    const TexLayer* settings;
    const float* uv;
    Image image;
    void Read(const Vector3& weights, const MeshIndex* ids, bool repeat, float out[4]) const {
        float u=0.f, v=0.f;
        for (int k=0;k<3;++k) {
            u += weights[k]*uv[2*ids[k]];
            v += weights[k]*uv[2*ids[k]+1];
        }
        if (!settings->baked && !settings->shadowmask) {
            const unsigned char* p = image.Sample(u,v,repeat);
            for (int k=0;k<4;++k) out[k] = p[k]/255.f;
            return;
        }
        // Reconstruct continuous irradiance at texel centers. Albedo keeps its nearest PSX sampling.
        const float x=u*image.width-0.5f, y=v*image.height-0.5f;
        const float ix=floorf(x), iy=floorf(y), fx=x-ix, fy=y-iy;
        std::fill(out,out+4,0.f);
        for (int j=0;j<2;++j) for (int i=0;i<2;++i) {
            const unsigned char* p=image.Sample((ix+i+0.5f)/image.width,(iy+j+0.5f)/image.height,repeat);
            const float w=(i ? fx : 1.f-fx)*(j ? fy : 1.f-fy)/255.f;
            for (int k=0;k<4;++k) out[k]+=w*p[k];
        }
    }
};
struct Layers {
    std::vector<LayerSample> samples;
    const MeshIndex* ids;
    bool baked;
    Layers() : ids(NULL), baked(false) {}
    void Load(Mesh& mesh, const Material& mat, bool generated, const float* baseUV) {
        for (size_t i=0;i<mat.layers.size();++i) {
            const TexLayer& layer=mat.layers[i];
            if (!layer.on || !layer.tex || layer.force<=0) continue;
            LayerSample s;
            s.settings=&layer;
            s.uv=generated ? mesh.genUV : mesh.UVOfLayer(layer.uvMap);
            if (!s.uv) s.uv=baseUV;
            s.image.Load(layer.tex);
            if (s.uv && s.image.pixels) {
                samples.push_back(s);
                baked |= layer.baked || layer.shadowmask;
            }
        }
        // Apply illumination to the base before compositing detail textures in stack order.
        std::stable_partition(samples.begin(), samples.end(), IsLightMap);
    }
    static bool IsLightMap(const LayerSample& sample) {
        return sample.settings->baked || sample.settings->shadowmask;
    }
};

struct Lamp {
    Vector3 position, direction;
    const float *diffuse, *specular, *ambient;
    float energy, att[3], cutoff, exponent;
    bool directional, casts, projectedSun;
    Vector3 worldPosition;
    float distance, shadowStrength;
    int slot;
};
static Vector3 TransformDirection(const Matrix4& m, const Vector3& v) {
    return m * v - Vector3(m.m[12], m.m[13], m.m[14]);
}
static int ActiveLampSlot(const Light* light) {
    const int slot = light ? (int)light->LightID - GL_LIGHT0 : -1;
    return slot >= 0 && slot < MAX_LIGHTS && light->visible && (g_w3dLightsOnScene & (1u << slot)) ? slot : -1;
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
    int sunSlot = MAX_LIGHTS;
    size_t sunIndex = 0;
    for (size_t i = 0; i < Lights.size(); ++i) {
        Light* light = Lights[i];
        const int slot = ActiveLampSlot(light);
        if (slot < 0) continue;
        Matrix4 world;
        light->GetWorldMatrix(world);
        Matrix4 eye = view * world;
        l.slot = slot;
        l.directional = light->directional;
        l.casts = light->projectsShadow;
        l.distance = light->distance;
        l.shadowStrength=light->shadowStrength;
        l.worldPosition = world * Vector3(light->position[0], light->position[1], light->position[2]);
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
        if (l.directional && l.casts && l.energy > 0 && slot < sunSlot) {
            sunSlot = slot;
            sunIndex = result.size();
        }
        result.push_back(l);
    }
    if (sunSlot < MAX_LIGHTS) result[sunIndex].projectedSun = true;
}

struct Vertex {
    float x, y, z, w;
    float uv[4], color[4];
    Vector3 eye, world, normal, albedo, sun, ambient, bary;
};
struct LightingState {
    const Material& material;
    const std::vector<Lamp>& lamps;
    const float* tint;
    bool lit, pointShadows;
    Vector3 face;
    Image ao, normalMap;
    const float *aoUV, *normalUV;
    const MeshIndex* ids;
    Vector3 tangent, bitangent;
    const unsigned char* Texel(const Image& image,const float* uv,const Vector3& bary) const {
        float u=0,v=0;
        for (int k=0;k<3;++k) { u+=bary[k]*uv[2*ids[k]]; v+=bary[k]*uv[2*ids[k]+1]; }
        return image.Sample(u+material.textureOffset[0],v+material.textureOffset[1],material.repeat);
    }
    float Occlusion(const Vertex& v, const Lamp& l) const {
        if (!pointShadows || !l.casts || l.directional || -v.eye.z < W3dPSXPointShadows.start ||
            -v.eye.z > W3dPSXPointShadows.end || !W3dPSXPointShadows.blocked(v.world,l.worldPosition)) return 0.f;
        const float f = Unit((W3dPSXPointShadows.end + v.eye.z) /
                             (W3dPSXPointShadows.end - W3dPSXPointShadows.fadeStart));
        return l.shadowStrength*f*f*(3.f-2.f*f);
    }
    void Shade(Vertex& v) const {
        const Material& m = material;
        const Vector3 viewer = (-v.eye).Normalized();
        Vector3 normal = v.normal.Normalized();
        if (normal.Dot(face) < 0.f) normal = -normal;
        float access=1.f;
        if (ao.pixels && aoUV) access+=m.occlusionStrength*(Texel(ao,aoUV,v.bary)[0]/255.f-1.f);
        if (normalMap.pixels && normalUV && tangent.Dot(tangent)>0.f) {
            const unsigned char* rgb=Texel(normalMap,normalUV,v.bary);
            Vector3 t=(tangent-normal*tangent.Dot(normal)).Normalized();
            Vector3 b=Vector3::Cross(normal,t);
            if (b.Dot(bitangent)<0.f) b=-b;
            Vector3 mapped=(t*(rgb[0]*2.f/255.f-1.f)+b*(rgb[1]*2.f/255.f-1.f))*m.normalScale+normal*(rgb[2]*2.f/255.f-1.f);
            if (mapped.Dot(mapped)>1e-12f) normal=mapped.Normalized();
        }
        v.sun = Vector3();
        for (int k = 0; k < 3; ++k) {
            v.ambient[k] = lit ? access*m.ambient[k]*0.2f*tint[k] : 0.f;
            v.color[k] = lit ? v.ambient[k] : v.albedo[k];
        }
        if (!lit) return;
        for (size_t i = 0; i < lamps.size(); ++i) {
            const Lamp& l = lamps[i];
            Vector3 dir = l.position;
            float power = l.energy;
            if (!l.directional) {
                dir -= v.eye;
                const float dist = dir.Length();
                if (dist <= 1e-7f || (l.distance > 0 && dist >= l.distance)) continue;
                dir = dir * (1.f / dist);
                const float den = l.att[0] + dist * (l.att[1] + dist * l.att[2]);
                if (den > 0) power /= den;
                if (l.cutoff > -0.9999f) {
                    const float cone = -dir.Dot(l.direction);
                    if (cone < l.cutoff) continue;
                    power *= powf((std::max)(0.f, cone), l.exponent);
                }
            }
            const float ndl = face.Dot(dir) > 0.f ? (std::max)(0.f, normal.Dot(dir)) : 0.f;
            const float spec = ndl > 0 ? powf(Unit(normal.Dot((dir + viewer).Normalized())), (std::max)(1.f,m.shininess)) : 0.f;
            const float occlusion = ndl > 0.f ? Occlusion(v,l) : 0.f;
            for (int k = 0; k < 3; ++k) {
                const float ambient = access*power*m.ambient[k]*l.ambient[k];
                v.ambient[k] += ambient;
                v.color[k] += ambient;
                const float direct = power*(ndl*v.albedo[k]*l.diffuse[k]+spec*m.specular[k]*l.specular[k]);
                if (l.projectedSun) v.sun[k] += direct;
                else v.color[k] += direct*(1.f-occlusion*(1.f-W3dPSXPointShadows.transmission[k]));
            }
        }
    }
};

static Vertex Between(const Vertex& a, const Vertex& b, float t) {
    Vertex v;
    v.x = a.x + (b.x - a.x) * t;
    v.y = a.y + (b.y - a.y) * t;
    v.z = a.z + (b.z - a.z) * t;
    v.w = a.w + (b.w - a.w) * t;
    v.eye = a.eye + (b.eye-a.eye)*t;
    v.world = a.world + (b.world-a.world)*t;
    v.normal = a.normal + (b.normal-a.normal)*t;
    v.albedo = a.albedo + (b.albedo-a.albedo)*t;
    v.bary = a.bary + (b.bary-a.bary)*t;
    v.sun = a.sun + (b.sun-a.sun)*t;
    v.ambient = a.ambient + (b.ambient-a.ambient)*t;
    for (int k = 0; k < 4; ++k) {
        v.uv[k] = a.uv[k] + (b.uv[k] - a.uv[k]) * t;
        v.color[k] = a.color[k] + (b.color[k] - a.color[k]) * t;
    }
    return v;
}
// Full-image pixel coordinates keep clipping, subdivision, snapping and the Bayer
// pattern identical when the output is rendered in tiles.
struct RasterFrame {
    float width, height, left, bottom;
    RasterFrame(int w, int h) {
        const float* region = g_w3dScreenShaderFrame.region;
        width = w / region[2];
        height = h / region[3];
        left = region[0] * width;
        bottom = region[1] * height;
    }
};

static float PlaneDistance(const Vertex& v, int plane) {
    const float component = plane < 2 ? v.z : (plane < 4 ? v.x : v.y);
    return (plane & 1) ? v.w - component : v.w + component;
}
static int ClipTriangle(Vertex* polygon, Vertex* scratch) {
    unsigned outside = 0, common = 63;
    for (int i = 0; i < 3; ++i) {
        unsigned code = 0;
        for (int p = 0; p < 6; ++p)
            if (PlaneDistance(polygon[i], p) < 0) code |= 1u << p;
        outside |= code;
        common &= code;
    }
    if (common) return 0;
    int count = 3;
    Vertex* in = polygon;
    Vertex* out = scratch;
    for (int p = 0; p < 6 && count; ++p) {
        if (!(outside & (1u << p))) continue;
        int next = 0;
        Vertex a = in[count - 1];
        float da = PlaneDistance(a, p);
        for (int i = 0; i < count; ++i) {
            const Vertex& b = in[i];
            const float db = PlaneDistance(b, p);
            if ((da < 0 && db > 0) || (da > 0 && db < 0))
                out[next++] = Between(a, b, da / (da - db));
            if (db >= 0) out[next++] = b;
            a = b;
            da = db;
        }
        count = next;
        std::swap(in, out);
    }
    if (in != polygon) std::copy(in, in + count, polygon);
    return count;
}

static void PixelUniforms(PSXPixelUniforms& u,const LightingState& state,const Matrix4& projection,const float* atlas) {
    u.atlas=atlas;
    const Matrix4 inv=projection.Inverse();
    std::copy(inv.m,inv.m+16,u.eyeFromClip);
    const Material& m=state.material;
    for (int k=0;k<3;++k) {
        u.surface[k]=0.2f*m.ambient[k]*state.tint[k];
        u.transmission[k]=atlas ? 1.f-atlas[96]*(1.f-atlas[101+k]) : W3dPSXPointShadows.transmission[k];
    }
    u.surface[3]=(float)state.lamps.size();
    for (size_t i=0;i<state.lamps.size();++i) {
        const Lamp& l=state.lamps[i];
        float (*d)[4]=u.lamps[i];
        for (int k=0;k<3;++k) {
            d[0][k]=l.position[k]; d[1][k]=l.direction[k]; d[2][k]=l.att[k];
            d[3][k]=l.energy*l.ambient[k]*m.ambient[k];
            d[4][k]=l.energy*l.diffuse[k];
            d[5][k]=l.energy*l.specular[k]*m.specular[k];
        }
        d[0][3]=l.directional ? (l.projectedSun ? 1.f : 0.f) : (l.casts && state.pointShadows ? 3.f : 2.f);
        if (atlas && l.casts) {
            if (l.directional) d[4][3]=(l.projectedSun && atlas[100]==(float)l.slot) ? 1.f : 0.f;
            else {
                const float* local=atlas+gfx::ShadowLocal+4*l.slot;
                std::copy(local,local+4,u.localShadow[i]);
                const float* options=atlas+gfx::ShadowLocalOptions+4*l.slot;
                std::copy(options,options+4,u.localOptions[i]);
                d[4][3]=local[0]>0.f ? 2.f : 0.f;
            }
        }
        d[1][3]=l.cutoff; d[2][3]=l.exponent; d[3][3]=l.distance; d[5][3]=(std::max)(1.f,m.shininess);
    }
}
// Older GLES2 compilers require constant fragment-uniform indices. Compile only the slots used by the draw.
static int rasterPrograms[4][13][4] = {};
static int PrepareRaster(bool pixel=false, bool atlas=false, int lamps=1, int pointSlot=-1, bool hard=false, int maps=0) {
    const bool fixedLights=pixel && gfx::GpuLimited();
    const int slot=fixedLights ? (pointSlot<0 ? 1+lamps : lamps==1 ? 10 : 11+pointSlot) : 0;
    const bool singleTap=atlas && fixedLights && hard;
    int& writtenRaster = rasterPrograms[atlas ? (singleTap ? 3 : 2) : (int)pixel][slot][maps];
#ifdef W3D_PSX_DESKTOP_GL
    if (gfx::ActiveBackend() == gfx::BackendOpenGL) return gfx::gl::PreparePSXRaster(pixel,atlas);
#endif
    if (!gfx::ShadersWritten()) return false;
    if (!writtenRaster) {
        const char* vertex =
            "uniform vec4 w3d_public2, w3d_public3, w3d_public4; varying vec3 psxUVQ; varying vec3 psxSun;\n"
            "void Vertex(inout vec3 p,inout vec3 n){ vec4 v=w3d_position; psxSun=aNrm;"
            "psxUVQ=vec3(dot(w3d_public2,v),dot(w3d_public3,v),dot(w3d_public4,v)); }";
        const char* fragment = "uniform vec4 w3d_public0; uniform vec4 w3d_public1;\n"
            "uniform sampler2D w3d_publicTex0; varying vec3 psxUVQ; varying vec3 psxSun;\n"
            "uniform vec4 w3d_public5, w3d_public6;\n"
            W3D_PSX_SHADOW_FADE
            W3D_PSX_FRAGMENT
            "vec4 Fragment(){ vec2 p=gl_FragCoord.xy-w3d_view.xy; p.y=w3d_public1.z-p.y-w3d_public1.y; p.x+=w3d_public1.x;"
            "vec4 c=w3d_vertexColor; vec3 visibility=vec3(1.0);"
            "if(w3d_public0.y>0.5) visibility=mix(vec3(1.0),texture2D(w3d_publicTex0,psxUVQ.xy/psxUVQ.z).rgb,psxShadowWeight(gl_FragCoord.z*2.0-1.0,w3d_public5,w3d_public6)); c.rgb+=psxSun*visibility; c*=w3d_Texture(psxBaseUV(w3d_uv,w3d_public0.w));"
            "return psxColor(c,p*(240.0/w3d_public1.z),w3d_public0.x,w3d_public1.w); }";
        if (pixel) {
            vertex = W3D_PSX_PIXEL_VERTEX
                "uniform vec4 w3d_public7; uniform vec4 w3d_public2,w3d_public3,w3d_public4; varying vec3 psxUVQ;\n"
                "void Vertex(inout vec3 p,inout vec3 n){vec4 v=w3d_position; psxVertex(v,n,aUV.xy,aCol,w3d_public7.x); "
                "psxUVQ=vec3(dot(w3d_public2,v),dot(w3d_public3,v),dot(w3d_public4,v));}";
            fragment = "#define psxAtlas w3d_publicTex1\n" W3D_PSX_PIXEL_FRAGMENT W3D_PSX_SHADOW_FADE W3D_PSX_FRAGMENT
                "uniform vec4 w3d_public0,w3d_public1,w3d_public5,w3d_public6; uniform sampler2D w3d_publicTex0; varying vec3 psxUVQ;\n"
                "vec4 Fragment(){vec3 shadow=vec3(1.0); if(w3d_public0.y>0.5) shadow=mix(shadow,texture2D(w3d_publicTex0,psxUVQ.xy/psxUVQ.z).rgb,"
                "psxShadowWeight(gl_FragCoord.z*2.0-1.0,w3d_public5,w3d_public6)); "
                "vec2 p=gl_FragCoord.xy-w3d_view.xy; p.y=w3d_public1.z-p.y-w3d_public1.y; p.x+=w3d_public1.x; "
                "return psxColor(psxIlluminate(shadow)*w3d_Texture(psxBaseUV(psxTexQ.xy/psxTexQ.z,w3d_public0.w)),p*(240.0/w3d_public1.z),w3d_public0.x,w3d_public1.w);}";
        }
        char log[512];
        std::string source;
        if (fixedLights) {
            char counts[80];
            snprintf(counts,sizeof(counts),"#define W3D_PSX_FIXED_LIGHTS\n#define W3D_PSX_LIGHT_COUNT %d\n",lamps);
            source=counts;
            if (pointSlot>=0) {
                source+=pointSlot ? "#define PSX_POINT_SLOT 1\n" : "#define PSX_POINT_SLOT 0\n";
                if (lamps==2) source+=pointSlot ? "#define PSX_SUN_SLOT 0\n" : "#define PSX_SUN_SLOT 1\n";
            }
        }
        if (maps&1) source+="#define PSX_OCCLUSION\n";
        if (maps&2) source+="#define PSX_NORMAL\n";
        if (singleTap) source+="#define W3D_PSX_SINGLE_TAP\n";
        if (atlas) source+="#define W3D_PSX_ATLAS\n";
        source+=fragment;
        std::string vertexSource=fixedLights ? "#define W3D_PSX_EXPLICIT_EYE\n" : "";
        if (fixedLights && pointSlot>=0) vertexSource+="#define W3D_PSX_COMPACT_FACES\n";
        vertexSource+=vertex;
        writtenRaster = gfx::WrittenShaderCompile(vertexSource.c_str(), source.c_str(), log, sizeof(log));
        if (!writtenRaster) { w3dLogfW("[PSX] %s: %s",pixel ? "per pixel" : "per vertex",log); writtenRaster = -1; }
    }
    return writtenRaster > 0 ? writtenRaster : 0;
}
static void UseRaster(bool on, const int vp[4], bool textured, float cutoff, const RasterFrame& frame, const PSXShadowMask& shadow, const PSXPixelUniforms* pixel, bool panorama, int program, const Material& material, int maps) {
    const float grid[4] = {frame.left, frame.bottom, frame.height, g_render.psxDithering ? 1.f : 0.f};
#ifdef W3D_PSX_DESKTOP_GL
    if (gfx::ActiveBackend() == gfx::BackendOpenGL) {
        gfx::gl::UsePSXRaster(on, vp, textured, cutoff, grid, shadow,pixel,g_render.psxAffineTextures,panorama);
        return;
    }
#endif
    gfx::WrittenShaderParams params = {};
    params.psxLighting = pixel;
    params.values[7][1]=material.occlusionStrength; params.values[7][2]=material.normalScale;
    if (maps&1) params.textures[2]=material.mapTex[W3D_MAP_OCCLUSION]->iID;
    if (maps&2) params.textures[3]=material.normalTexture->iID;
    params.values[0][3] = panorama ? 1.f : 0.f;
    params.values[7][0] = g_render.psxAffineTextures ? 1.f : 0.f;
    params.values[0][0] = cutoff;
    std::copy(grid, grid + 4, params.values[1]);
    params.values[0][1] = shadow.texture ? 1.f : 0.f;
    params.textures[0] = shadow.texture;
    if (pixel && pixel->atlas) params.textures[1]=W3dPSXAtlasTexture();
    std::copy(shadow.depth,shadow.depth+4,params.values[5]);
    std::copy(shadow.range,shadow.range+4,params.values[6]);
    for (int k = 0; k < 3; ++k) std::copy(shadow.row[k], shadow.row[k] + 4, params.values[k + 2]);
    gfx::WrittenShaderUse(on ? program : 0, &params);
}

struct Triangles {
    enum { Capacity = 1536 };
    float positions[4 * Capacity], uv[2 * Capacity];
    unsigned char colors[4 * Capacity];
    signed char sun[3 * Capacity];
    float pixelColors[4 * Capacity];
    float eyes[3 * Capacity];
    bool perPixel, explicitEye;
    int faceMask, count;
    Vector3 face;
    Triangles() : perPixel(false), explicitEye(false), faceMask(0), count(0) {}
    void Flush() {
        if (!count) return;
        gfx::VertexPointer4f(0, positions);
        gfx::NormalPointer3b(sun);
        if (perPixel) gfx::ColorPointer4f(0,pixelColors);
        else gfx::ColorPointer4ub(colors);
        gfx::TexCoordPointer2f(0, uv);
        gfx::DrawTrianglesArray(count);
        count = 0;
    }
    void Add(const Vertex& v, float xScale, float yScale) {
        const float w = !perPixel && g_render.psxAffineTextures ? 1.f : v.w;
        positions[4*count] = (v.x*xScale-1.0f)*w;
        positions[4*count+1] = (v.y*yScale-1.0f)*w;
        positions[4*count+2] = v.z*w;
        positions[4*count+3] = w;
        if (perPixel) {
            // Keep the lighting position on the original surface when screen-space snapping
            // moves its silhouette. Each packed channel contains three exact bytes.
            const int red=(int)(Unit(v.albedo.x)*255.f+0.5f), green=(int)(Unit(v.albedo.y)*255.f+0.5f);
            const int blue=(int)(Unit(v.albedo.z)*255.f+0.5f), alpha=(int)(Unit(v.color[3])*255.f+0.5f);
            const int coverage=(int)(Unit(v.color[0])*255.f+0.5f);
            pixelColors[4*count]=(red+256*green+65536*faceMask)/16777216.f;
            pixelColors[4*count+1]=(blue+256*alpha+65536*coverage)/16777216.f;
            if (explicitEye) {
                pixelColors[4*count+2]=(float)(faceMask&1);
                pixelColors[4*count+3]=(float)((faceMask>>1)&1);
                for (int k=0;k<3;++k) eyes[3*count+k]=v.eye[k];
            } else {
                pixelColors[4*count+2]=0.5f+0.5f*v.eye.x/(1.f+fabsf(v.eye.x));
                pixelColors[4*count+3]=0.5f+0.5f*v.eye.y/(1.f+fabsf(v.eye.y));
            }
            const Vector3 n=v.normal.Dot(face)<0 ? -v.normal : v.normal;
            for (int k=0;k<3;++k) sun[3*count+k]=(signed char)(n[k]*127.f);
        } else {
            for (int k = 0; k < 4; ++k) colors[4*count+k] = (unsigned char)(Unit(v.color[k])*255.f+0.5f);
            for (int k=0;k<3;++k) sun[3*count+k]=(signed char)(Unit(v.sun[k])*127.f+0.5f);
        }
        uv[2*count] = v.uv[0];
        uv[2*count+1] = v.uv[1];
        if (++count == Capacity) Flush();
    }
};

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
                     const Material& mat, int width, int height, int step, const RasterFrame& frame, const PSXShadowMask& shadow, const Layers& layers, const LightingState* lighting, Samples& out) {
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
            float u0 = f, u1 = g, u2 = h;
            if (!g_render.psxAffineTextures) {
                u0 /= a.w;
                u1 /= b.w;
                u2 /= c.w;
                const float scale = 1.f / (u0 + u1 + u2);
                u0 *= scale;
                u1 *= scale;
                u2 *= scale;
            }
            float texel[4] = {1,1,1,1};
            if (base.pixels) {
                const bool panorama = mat.chrome && mat.reflectMode == 2;
                float u = u0*a.uv[0] + u1*b.uv[0] + u2*c.uv[0];
                if (panorama) u -= floorf(u);
                const float v = u0*a.uv[1] + u1*b.uv[1] + u2*c.uv[1];
                const unsigned char* t = base.Sample(u,v,mat.repeat && !panorama);
                for (int k = 0; k < 4; ++k)
                    texel[k] = t[k] / 255.f;
            }
            rgba[3] *= texel[3];
            if (mask.pixels) {
                const unsigned char* t = mask.Sample(u0 * a.uv[2] + u1 * b.uv[2] + u2 * c.uv[2],
                                                     u0 * a.uv[3] + u1 * b.uv[3] + u2 * c.uv[3], mat.repeat);
                rgba[3] *= (mask.hasAlpha ? t[3] : t[0]) / 255.f;
            }
            if (rgba[3] <= mat.alphaTest) continue;
            float* position = out.positions + 3 * out.count;
            position[0] = 2.f * sx / width - 1.f;
            position[1] = 2.f * sy / height - 1.f;
            position[2] = f * a.z + g * b.z + h * c.z;
            float visibility[3] = {1,1,1};
            if (shadow.pixels) {
                float coord[3];
                for (int k = 0; k < 3; ++k) {
                    const float* row = shadow.row[k];
                    coord[k] = row[0]*position[0] + row[1]*position[1] + row[2]*position[2] + row[3];
                }
                const float z = position[2];
                const float depth = (shadow.depth[2]-z*shadow.depth[3])/(shadow.depth[0]-z*shadow.depth[1]);
                float weight = Unit((shadow.range[2]-depth)/(shadow.range[2]-shadow.range[1]));
                weight = depth < shadow.range[0] ? 0.f : weight*weight*(3.f-2.f*weight);
                const float x = Unit(coord[0]/coord[2])*shadow.width-0.5f;
                const float y = Unit(coord[1]/coord[2])*shadow.height-0.5f;
                const int ix = (int)floorf(x), iy = (int)floorf(y);
                for (int dy=0;dy<2;++dy) for (int dx=0;dx<2;++dx) {
                    const int sx=(std::max)(0,(std::min)(shadow.width-1,ix+dx));
                    const int sy=(std::max)(0,(std::min)(shadow.height-1,iy+dy));
                    const float w=weight*(dx ? x-ix : 1.f-(x-ix))*(dy ? y-iy : 1.f-(y-iy));
                    const unsigned char* pixel=shadow.pixels+4*(sy*shadow.width+sx);
                    for (int k=0;k<3;++k) visibility[k]-=w*(1.f-pixel[k]/255.f);
                }
            }
            Vector3 sun = a.sun*f + b.sun*g + c.sun*h;
            Vector3 albedo, ambient, precise;
            if (lighting || !layers.samples.empty()) {
                float pa=f/a.w, pb=g/b.w, pc=h/c.w;
                const float scale=1.f/(pa+pb+pc);
                pa*=scale; pb*=scale; pc*=scale;
                albedo=a.albedo*pa+b.albedo*pb+c.albedo*pc;
                if (lighting) {
                    Vertex sample;
                    sample.eye=a.eye*pa+b.eye*pb+c.eye*pc;
                    sample.normal=a.normal*pa+b.normal*pb+c.normal*pc;
                    if (lighting->pointShadows) sample.world=a.world*pa+b.world*pb+c.world*pc;
                    sample.albedo=albedo;
                    sample.bary=a.bary*pa+b.bary*pb+c.bary*pc;
                    lighting->Shade(sample);
                    std::copy(sample.color,sample.color+3,rgba);
                    sun=sample.sun;
                    ambient=sample.ambient;
                } else ambient=a.ambient*f+b.ambient*g+c.ambient*h;
                if (!layers.samples.empty()) precise=a.bary*pa+b.bary*pb+c.bary*pc;
            }
            for (int k=0;k<3;++k) rgba[k] = texel[k]*(rgba[k]+sun[k]*visibility[k]);
            if (!layers.samples.empty()) {
                const Vector3 affine=a.bary*u0+b.bary*u1+c.bary*u2;
                for (size_t i=0;i<layers.samples.size();++i) {
                    const LayerSample& layer=layers.samples[i];
                    const TexLayer& opt=*layer.settings;
                    float t[4]; layer.Read(opt.baked || opt.shadowmask ? precise : affine,layers.ids,mat.repeat,t);
                    const float strength=Unit(opt.force);
                    for (int k=0;k<3;++k) {
                        float& dst=rgba[k];
                        if (opt.shadowmask) {
                            dst += strength*texel[k]*(2.f*albedo[k]*t[k]-ambient[k]-sun[k]*visibility[k]*(1.f-t[3]));
                        } else if (opt.baked) {
                            const float attenuation=1.f-(opt.maskSun ? t[3] : (opt.localDirectLights ? 0.f : 1.f))*(1.f-visibility[k]);
                            const float baked=texel[k]*albedo[k]*t[k]*(opt.blend==W3D_LAYER_MULTIPLY2X ? 2.f : 1.f)*attenuation;
                            dst += strength*(baked-dst);
                        } else {
                            switch (opt.blend) {
                            case W3D_LAYER_MULTIPLY: dst *= 1.f+strength*(t[k]-1.f); break;
                            case W3D_LAYER_MULTIPLY2X: dst *= 1.f+strength*(2.f*t[k]-1.f); break;
                            case W3D_LAYER_ADD: dst += strength*t[k]; break;
                            case W3D_LAYER_SUBTRACT: dst -= strength*t[k]; break;
                            case W3D_LAYER_SCREEN: dst += strength*t[k]*(1.f-dst); break;
                            default: dst += strength*t[3]*(t[k]-dst); break;
                            }
                        }
                    }
                }
            }
            const int offset = g_render.psxDithering ? offsets[(int)((frame.height - frame.bottom - sy) * 240.f / frame.height) & 3]
                [(int)((sx + frame.left) * 240.f / frame.height) & 3] : 0;
            unsigned char* color = out.colors + 4 * out.count;
            for (int k = 0; k < 3; ++k)
                color[k] = layers.baked ? (unsigned char)(Unit(rgba[k])*255.f+0.5f) : Dither(rgba[k], offset);
            color[3] = (unsigned char)(Unit(rgba[3]) * 255.f + 0.5f);
            if (++out.count == Samples::Capacity) out.Flush();
        }
    }
}

// Bisect the edge where affine interpolation displaces its midpoint the most
// on screen. New vertices stay on the snapped silhouette and interpolate UVs
// in object space. Small or nearly front-facing triangles remain untouched.
struct RasterTarget {
    int width, height, step;
    bool gpu, correctUV, perPixel;
    const Lamp* shadowLamp;
    float shadowSpacing;
    const RasterFrame& frame;
    const Image& texture;
    const Image& mask;
    const PSXShadowMask& shadow;
    const Material& material;
    Triangles& triangles;
    Samples& samples;
    LightingState& lighting;
    const Layers& layers;

    void DrawTriangle(const Vertex& a, const Vertex& b, const Vertex& c, unsigned depth) {
        const bool shadowSubdivision = lighting.pointShadows && (gpu || !perPixel);
        if ((correctUV && depth < 8) || (shadowSubdivision && depth < 20)) {
            const Vertex* v[3] = {&a, &b, &c};
            const float pixel = frame.height / 240.f;
            float threshold = 1.f;
            int edge = -1;
            bool shadowEdge = false;
            for (int i = 0; i < 3; ++i) {
                const Vertex& p = *v[i];
                const Vertex& q = *v[(i + 1) % 3];
                const float span = (std::max)(fabsf(p.x - q.x), fabsf(p.y - q.y));
                const float uvError = correctUV && depth < 8 ? span*fabsf(p.w-q.w)/((p.w+q.w)*3.f*pixel) : 0.f;
                const bool inShadowRange = shadowSubdivision &&
                    (std::min)(p.eye.z, q.eye.z) <= -W3dPSXPointShadows.start &&
                    (std::max)(p.eye.z, q.eye.z) >= -W3dPSXPointShadows.end;
                const float lightingError = inShadowRange ? span / shadowSpacing : 0.f;
                const float error = (std::max)(uvError, lightingError);
                if (error > threshold) { threshold = error; edge = i; shadowEdge = lightingError > uvError; }
            }
            if (edge >= 0) {
                const Vertex& p = *v[edge];
                const Vertex& q = *v[(edge + 1) % 3];
                const Vertex& r = *v[(edge + 2) % 3];
                // Bisect a shadow edge in world space to keep its visibility sample attached
                // to the receiver while orbiting. Balance edges crossing the near plane in screen space.
                const bool worldMid = shadowEdge && (std::max)(p.w,q.w) < 2.f*(std::min)(p.w,q.w);
                const float t = worldMid ? 0.5f : p.w/(p.w+q.w);
                const float screenT = worldMid ? q.w/(p.w+q.w) : 0.5f;
                Vertex mid = Between(p,q,t);
                mid.x = p.x+(q.x-p.x)*screenT;
                mid.y = p.y+(q.y-p.y)*screenT;
                mid.z = p.z+(q.z-p.z)*screenT;
                if (shadowEdge && g_render.psxAffineTextures && !correctUV) {
                    for (int k=0;k<4;++k) mid.uv[k]=p.uv[k]+(q.uv[k]-p.uv[k])*screenT;
                }
                if (gpu && perPixel) mid.color[0]=shadowLamp ? lighting.Occlusion(mid,*shadowLamp) : 0.f;
                else if (shadowSubdivision) lighting.Shade(mid);
                else {
                    for (int k = 0; k < 4; ++k) mid.color[k] = (p.color[k] + q.color[k]) * 0.5f;
                    mid.sun = (p.sun+q.sun)*0.5f;
                }
                DrawTriangle(p, mid, r, depth + 1);
                DrawTriangle(mid, q, r, depth + 1);
                return;
            }
        }
        if (gpu) {
            triangles.Add(a, 2.f / width, 2.f / height);
            triangles.Add(b, 2.f / width, 2.f / height);
            triangles.Add(c, 2.f / width, 2.f / height);
        } else {
            Triangle(a, b, c, texture, mask, material, width, height, step, frame, shadow, layers, perPixel ? &lighting : NULL, samples);
        }
    }
};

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
    bool local = false;
    for (size_t i=0;i<lamps.size();++i) local |= !lamps[i].directional && lamps[i].casts;
    LightingState shading = {m, lamps, mesh.tint, lit, local && gShadowObject && W3dPSXPointShadows.blocked && m.FactorLightBaked()<1.f, Vector3()};
    const bool mirror =
        Vector3::Cross(Vector3(model.m[0], model.m[1], model.m[2]), Vector3(model.m[4], model.m[5], model.m[6]))
            .Dot(Vector3(model.m[8], model.m[9], model.m[10])) < 0;
    const GLubyte* colors = mesh.MaterialColors(&m,generated);
    const float* uv = generated ? mesh.genUV : mesh.UVOfMap(&m, W3D_MAP_BASE);
    const float* alphaUV = generated ? mesh.genUV : mesh.UVOfMap(&m, W3D_MAP_ALPHA);
    if (!generated && !uv) uv = mesh.uv;
    if (!generated && !alphaUV) alphaUV = mesh.uv;
    PSXShadowMask shadow = {};
    if (gShadowObject && lit && W3dPSXShadowForMesh && W3dPSXShadowForMesh(&mesh, shadow)) {
        // Project the same snapped fragment that writes depth into the receiver's
        // shadow mask. The homogeneous divisor also works with affine base UVs.
        const Matrix4 clipToLocal = inverse * projection.Inverse();
        for (int k = 0; k < 3; ++k) {
            float row[4];
            std::copy(shadow.row[k], shadow.row[k]+4, row);
            for (int col = 0; col < 4; ++col) {
                const float* v = &clipToLocal.m[4*col];
                shadow.row[k][col] = row[0]*v[0] + row[1]*v[1] + row[2]*v[2] + row[3]*v[3];
            }
        }
    }
    Image texture, mask;
    const bool separateMask = alphaUV && m.mapWithTexture[W3D_MAP_ALPHA] && m.mapTex[W3D_MAP_ALPHA];
    Layers layers;
    layers.Load(mesh,m,generated,uv);
    const bool perPixel = lit && m.perPixel;
    int shadowLights=0;
    const Lamp* shadowLamp=NULL;
    if (perPixel && shading.pointShadows) for (size_t i=0;i<lamps.size();++i) {
        if (!lamps[i].directional && lamps[i].casts) { ++shadowLights; shadowLamp=&lamps[i]; }
    }
    const bool atlasReceiver = W3dPSXAtlasData && perPixel && !separateMask && layers.samples.empty() && gShadowObject && m.FactorLightBaked()<1.f;
    if (atlasReceiver) { shading.pointShadows=false; shadowLights=0; shadowLamp=NULL; }
    int pointSlot=-1;
    if (perPixel && gfx::GpuLimited() && lamps.size()<=2) {
        bool diffuseOnly=true;
        for (size_t i=0;i<lamps.size();++i) {
            const Lamp& lamp=lamps[i];
            if (!lamp.directional) {
                if (pointSlot>=0 || lamp.cutoff > -0.9999f) diffuseOnly=false;
                pointSlot=(int)i;
            }
            for (int k=0;k<3;++k) if (lamp.specular[k]*m.specular[k]!=0.f) diffuseOnly=false;
        }
        if (!diffuseOnly) pointSlot=-1;
    }
    shading.aoUV=generated ? uv : mesh.UVOfMap(&m,W3D_MAP_OCCLUSION);
    shading.normalUV=generated ? uv : mesh.UVOfMap(&m,W3D_MAP_NORMAL);
    if (!shading.aoUV) shading.aoUV=generated ? mesh.genUV : mesh.uv;
    if (!shading.normalUV) shading.normalUV=generated ? mesh.genUV : mesh.uv;
    const bool hasAO=lit && m.mapWithTexture[W3D_MAP_OCCLUSION] && m.mapTex[W3D_MAP_OCCLUSION] && shading.aoUV;
    const bool hasNormal=lit && m.normalMap && m.normalTexture && m.normalScale!=0 && shading.normalUV;
    const int maps=(hasAO ? 1 : 0) | (hasNormal ? 2 : 0);
    bool gpuMaps=perPixel && maps && !m.chrome && (!hasAO || shading.aoUV==uv) && (!hasNormal || shading.normalUV==uv);
#ifdef W3D_PSX_DESKTOP_GL
    gpuMaps=gpuMaps && gfx::ActiveBackend()!=gfx::BackendOpenGL;
#endif
    const bool representable=(!perPixel || !maps || gpuMaps) && !separateMask && layers.samples.empty() && (!perPixel || (shadowLights<=1 && lamps.size()<=8));
    const int program=representable ? PrepareRaster(perPixel,atlasReceiver,(int)lamps.size(),pointSlot,atlasReceiver && W3dPSXAtlasData[99]==0.f,gpuMaps ? maps : 0) : 0;
    const bool gpu=program!=0;
    if (!gpuMaps || !gpu) {
        if (hasAO) shading.ao.Load(m.mapTex[W3D_MAP_OCCLUSION]);
        if (hasNormal) shading.normalMap.Load(m.normalTexture);
    }
    PSXPixelUniforms uniforms = {};
    if (gpu && perPixel) PixelUniforms(uniforms,shading,projection,atlasReceiver ? W3dPSXAtlasData : NULL);
    const bool projectColor = m.chrome && nor && m.textureOn && m.texture;
    const bool equirect = projectColor && m.reflectMode == 2;
    Matrix4 cameraWorld = {};
    if (projectColor) cameraWorld = world * inverse;
    const Vector3 camera(cameraWorld.m[12],cameraWorld.m[13],cameraWorld.m[14]);
    const Vector3 right(cameraWorld.m[0],cameraWorld.m[1],cameraWorld.m[2]);
    const Vector3 up(cameraWorld.m[4],cameraWorld.m[5],cameraWorld.m[6]);
    const Vector3 forward(-cameraWorld.m[8],-cameraWorld.m[9],-cameraWorld.m[10]);
    const unsigned baseId = (uv || projectColor) && m.textureOn && m.texture ? m.texture->iID : 0;
    if (!gpu && baseId) texture.Load(m.texture);
    if (alphaUV && m.mapWithTexture[W3D_MAP_ALPHA]) mask.Load(m.mapTex[W3D_MAP_ALPHA]);
    // One point per virtual pixel when it tiles the viewport exactly. Partial
    // viewports use smaller points to preserve coverage and alpha at their borders.
    const RasterFrame frame(width, height);
    int step = (std::max)(1, (int)(frame.height / 240));
    while (width % step || height % step)
        --step;
    const float snap = frame.height / 240.f * (std::min)(32.f, (std::max)(0.f, g_render.psxSnap));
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
    if (m.diffuse[3] < 1.f || texture.hasAlpha || mask.pixels || (gpu && baseId)) {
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
    bool poleCache[64];
    int keys[64];
    std::fill(keys, keys + 64, -1);
    static Samples out;
    static Triangles triangles;
    // At 1024 the reference edge spans 12 pixels of the 240-line PSX grid.
    // Use the full camera height (also for tiled renders). Projected edges grow
    // as the camera approaches, so nearby receivers get more world-space samples.
    const float shadowSpacing = shading.pointShadows ?
        (std::max)(1.f, frame.height*(12.f/240.f)*1024.f/W3dPSXPointShadows.resolution) : 1.f;
    RasterTarget target = {width, height, step, gpu, g_render.psxAffineTextures && g_render.psxTextureCorrection && (baseId || separateMask || maps), perPixel, shadowLamp, shadowSpacing,
                           frame, texture, mask, shadow, m, triangles, out, shading, layers};
    const float offsetX = (width + 2.f * frame.left) / frame.width - 1.f;
    const float offsetY = (height + 2.f * frame.bottom) / frame.height - 1.f;
    const bool culling = gpu && gfx::IsEnabled(gfx::CullFace);
    if (gpu) {
        triangles.perPixel=perPixel;
        triangles.explicitEye=perPixel && gfx::GpuLimited();
        if (triangles.explicitEye) uniforms.eyePositions=triangles.eyes;
        gfx::EnableArray(gfx::NormalArray);
        if (culling) gfx::Disable(gfx::CullFace); // facing is tested below, including mirrored transforms
        if (baseId || gpuMaps) gfx::EnableArray(gfx::TexCoordArray);
        if (baseId) {
            gfx::Enable(gfx::Texture2D);
            gfx::BindTexture(baseId);
            gfx::TexFilter(false);
            gfx::TexWrap(m.repeat && !equirect);
        }
        UseRaster(true, vp, baseId != 0, m.alphaTest, frame, shadow,perPixel ? &uniforms : NULL,equirect,program,m,gpuMaps ? maps : 0);
    }
    for (int i = 0; i + 2 < count; i += 3) {
        shading.ids=layers.ids = indices+i;
        Vertex polygon[10], scratch[10]; // a clipped triangle gains at most one vertex per plane
        bool poles[3];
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
                v.x = v.x * (width / frame.width) + offsetX * v.w;
                v.y = v.y * (height / frame.height) + offsetY * v.w;
                Vector3 n;
                if (lit || projectColor) {
                    for (int k = 0; k < 3; ++k)
                        n[k] = inverse.m[4 * k] * nor[3 * id] + inverse.m[4 * k + 1] * nor[3 * id + 1] +
                               inverse.m[4 * k + 2] * nor[3 * id + 2];
                    n = n.Normalized();
                }
                v.eye = eye; v.normal = n;
                v.world = world * Vector3(pos[3*id],pos[3*id+1],pos[3*id+2]);
                const GLubyte* tint = colors && m.vertexColor ? colors+4*id : NULL;
                for (int k=0;k<3;++k) {
                    v.color[k] = 0;
                    v.albedo[k] = m.diffuse[k]*mesh.tint[k]*(tint ? tint[k]/255.f : 1.f);
                }
                v.color[3] = m.diffuse[3]*(tint ? tint[3]/255.f : 1.f)*(g_xray ? 0.5f : 1.f);
                for (int k = 0; k < 2; ++k) {
                    v.uv[k] = (uv ? uv[id * 2 + k] : 0) + m.textureOffset[k];
                    v.uv[k + 2] = alphaUV ? alphaUV[id * 2 + k] : 0;
                }
                if (projectColor) {
                    const Vector3 wn = (right*n.x + up*n.y - forward*n.z).Normalized();
                    ProjectSurfaceUV(v.world,wn,camera,right,up,forward,equirect,false,v.uv[0],v.uv[1],poleCache[slot]);
                }
            }
            if (equirect) poles[j] = poleCache[slot];
            polygon[j] = v;
            polygon[j].bary = Vector3(j==0,j==1,j==2);
        }
        if (projectColor) {
            float u[3] = {polygon[0].uv[0],polygon[1].uv[0],polygon[2].uv[0]};
            if (equirect) ChromeSeamPole(u,poles);
            for (int j=0;j<3;++j) {
                polygon[j].uv[0] = u[j]+m.textureOffset[0];
                polygon[j].uv[1] += m.textureOffset[1];
            }
        }
        Vector3 facing = Vector3::Cross(polygon[1].eye-polygon[0].eye,polygon[2].eye-polygon[0].eye);
        const Vector3 towardCamera = projection.m[15] == 0.f ? -polygon[0].eye : Vector3(0,0,1);
        if (facing.Dot(towardCamera)<0) facing = -facing;
        shading.face = facing;
        if (shading.normalMap.pixels) {
            const float* uvN=shading.normalUV;
            int a=indices[i]*2,b=indices[i+1]*2,c=indices[i+2]*2;
            float ux=uvN[b]-uvN[a], uy=uvN[c]-uvN[a], vx=uvN[b+1]-uvN[a+1], vy=uvN[c+1]-uvN[a+1];
            float det=ux*vy-uy*vx;
            const Vector3 e1=polygon[1].eye-polygon[0].eye, e2=polygon[2].eye-polygon[0].eye;
            shading.tangent=fabsf(det)>1e-12f ? (e1*vy-e2*vx)*(1.f/det) : Vector3();
            shading.bitangent=(e2*ux-e1*uy)*(det<0 ? -1.f : 1.f);
        }
        int n = ClipTriangle(polygon, scratch);
        for (int j = 0; j < n; ++j) {
            Vertex& v = polygon[j];
            if (!(v.w > 0)) {
                n = 0;
                break;
            }
            v.x = (v.x / v.w + 1.f) * (frame.width * 0.5f);
            v.y = (v.y / v.w + 1.f) * (frame.height * 0.5f);
            v.z /= v.w;
        }
        if (n < 3) continue;
        if (snap > 0.0001f) {
            // Keep the unsnapped depth plane. Moving XY while leaving Z at the
            // old position can put the inside of a thin shell in front of its lid.
            const Vertex& a = polygon[0];
            double area = 0, dzdx = 0, dzdy = 0;
            float minZ = a.z, maxZ = a.z;
            for (int j = 1; j < n; ++j) {
                const Vertex& b = polygon[j];
                minZ = (std::min)(minZ, b.z);
                maxZ = (std::max)(maxZ, b.z);
                if (j + 1 >= n) break;
                const Vertex& c = polygon[j+1];
                const double bx = b.x-a.x, by = b.y-a.y, cx = c.x-a.x, cy = c.y-a.y;
                const double det = bx*cy - by*cx;
                if (fabs(det) <= fabs(area)) continue;
                area = det;
                dzdx = ((b.z-a.z)*cy - (c.z-a.z)*by)/det;
                dzdy = (bx*(c.z-a.z) - cx*(b.z-a.z))/det;
            }
            if (!area || (m.culling && (mirror ? area > 0 : area < 0))) continue;
            for (int j = 0; j < n; ++j) {
                Vertex& v = polygon[j];
                const float sx = floorf(v.x/snap + 0.5f)*snap;
                const float sy = floorf(v.y/snap + 0.5f)*snap;
                v.z = (std::max)(minZ, (std::min)(maxZ, (float)(v.z + (sx-v.x)*dzdx + (sy-v.y)*dzdy)));
                v.x = sx;
                v.y = sy;
            }
        }
        for (int j = 0; j < n; ++j) {
            polygon[j].x -= frame.left;
            polygon[j].y -= frame.bottom;
        }
        if (gpu && perPixel) {
            triangles.face=facing;
            triangles.faceMask=0;
            for (size_t l=0;l<lamps.size();++l) {
                const Vector3 dir=lamps[l].directional ? lamps[l].position : lamps[l].position-polygon[0].eye;
                if (facing.Dot(dir)>0) triangles.faceMask|=1<<l;
            }
            // The fragment shader suppresses direct light on back-facing triangles.
            // Keep the UV subdivision identical but avoid redundant visibility tests.
            target.shadowLamp = shadowLamp && (triangles.faceMask & (1 << (shadowLamp - &lamps[0]))) ? shadowLamp : NULL;
            for (int j=0;j<n;++j) polygon[j].color[0]=target.shadowLamp ? shading.Occlusion(polygon[j],*target.shadowLamp) : 0.f;
        }
        if (!perPixel) for (int j=0;j<n;++j) shading.Shade(polygon[j]);
        for (int j = 1; j + 1 < n; ++j) {
            const Vertex& a = polygon[0];
            const Vertex& b = polygon[j];
            const Vertex& c = polygon[j + 1];
            const double area = Edge(a, b).At(c.x, c.y);
            if (m.culling && (mirror ? area >= 0 : area <= 0)) continue;
            if (area > 0) target.DrawTriangle(a, b, c, 0);
            else if (area < 0) target.DrawTriangle(a, c, b, 0);
        }
    }
    if (gpu) {
        triangles.Flush();
        gfx::DisableArray(gfx::NormalArray);
        UseRaster(false, vp, false, 0, frame, shadow,perPixel ? &uniforms : NULL,equirect,program,m,gpuMaps ? maps : 0);
        if (culling) gfx::Enable(gfx::CullFace);
    } else out.Flush();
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

bool W3dPSXAtlasShaderReady(bool smooth) {
    int count=0;
    if (psx::gfx::GpuLimited())
        for (size_t i=0;i<Lights.size();++i)
            if (psx::ActiveLampSlot(Lights[i])>=0) ++count;
    return count<=8 && psx::PrepareRaster(true,true,count,-1,!smooth);
}
