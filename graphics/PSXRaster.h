#ifndef W3D_PSX_RASTER_H
#define W3D_PSX_RASTER_H

class Mesh;
class Vector3;
struct PSXPointShadows {
    bool (*blocked)(const Vector3& surface, const Vector3& lamp);
    float transmission[3], start, end, fadeStart;
    int resolution;
};
extern PSXPointShadows W3dPSXPointShadows;
struct PSXShadowMask {
    unsigned texture;
    int width, height;
    const unsigned char* pixels;
    float depth[4], range[4]; // projection z/w coefficients and camera-space near/fade/far
    float row[3][4]; // local position -> u, v, homogeneous denominator
};
extern bool (*W3dPSXShadowForMesh)(Mesh*, PSXShadowMask&);
void W3dPreparePSXShader(bool pixel);

// Published only while rendering a scene with a live GPU shadow atlas.
inline unsigned& W3dPSXAtlasTexture() { static unsigned id = 0; return id; }
extern const float* W3dPSXAtlasData;
bool W3dPSXAtlasShaderReady(bool smooth);

// One material draw. Six vec4s per lamp, up to the eight scene light slots.
struct PSXPixelUniforms {
    float localShadow[8][4], localOptions[8][4];
    const float* atlas;
    const float* eyePositions;
    float eyeFromClip[16], surface[4], transmission[4], lamps[8][6][4];
};
#define W3D_PSX_PIXEL_VARYINGS \
    "#if defined(GL_ES) && defined(GL_FRAGMENT_PRECISION_HIGH)\nprecision highp float;\n#endif\n" \
    "varying vec3 psxEye, psxNormal, psxTexQ; varying vec4 psxAlbedo; varying vec2 psxFaceShadow;\n"
#define W3D_PSX_PIXEL_VERTEX \
    W3D_PSX_PIXEL_VARYINGS \
    "#ifdef W3D_PSX_COMPACT_FACES\nvarying vec2 psxLampFaces;\n#endif\n" \
    "#ifdef W3D_PSX_EXPLICIT_EYE\nattribute vec3 w3d_psxEye;\n#endif\n" \
    "uniform mat4 psxEyeFromClip;\n" \
    "void psxVertex(vec4 clip,vec3 n,vec2 uv,vec4 packedColor,float affine) { " \
    "vec2 bits=packedColor.rg*16777216.0; " \
    "psxAlbedo=vec4(mod(bits.x,256.0),mod(floor(bits.x/256.0),256.0),mod(bits.y,256.0),mod(floor(bits.y/256.0),256.0))/255.0; " \
    "psxFaceShadow=floor(bits/65536.0)*vec2(1.0,1.0/255.0); " \
    "\n#ifdef W3D_PSX_COMPACT_FACES\npsxLampFaces=packedColor.ba;\n#endif\n" \
    "\n#ifdef W3D_PSX_EXPLICIT_EYE\n psxEye=w3d_psxEye;\n#else\n" \
    "vec2 eyeXY=packedColor.ba*2.0-1.0; psxEye=(psxEyeFromClip*clip).xyz; " \
    "psxEye.xy=eyeXY/max(vec2(0.0000001),1.0-abs(eyeXY)); if(psxEyeFromClip[2].w!=0.0) psxEye.z=-clip.w;\n#endif\n psxNormal=n; " \
    "psxTexQ=vec3(uv,1.0)*mix(1.0,clip.w,affine); }\n"
#include "PSXAtlasShader.h"
#define W3D_PSX_PIXEL_FRAGMENT \
    W3D_PSX_PIXEL_VARYINGS \
    "#ifndef W3D_PSX_LIGHT_COUNT\n" \
    "#define W3D_PSX_LIGHT_COUNT 8\n" \
    "#endif\n" \
    "uniform vec4 psxSurface,psxTransmission;\n" \
    "#if W3D_PSX_LIGHT_COUNT > 0\n" \
    "uniform vec4 psxLamps[6*W3D_PSX_LIGHT_COUNT];\n" \
    "#endif\n" \
    "#ifdef W3D_PSX_ATLAS\n" \
    W3D_PSX_ATLAS_FRAGMENT \
    "#define PSX_LOCAL(i) psxLocal[i],psxLocalOptions[i]\n" \
    "#else\n" \
    "#define PSX_LOCAL(i) vec4(0.0),vec4(0.0)\n" \
    "#endif\n" \
    "#if defined(PSX_OCCLUSION) || defined(PSX_NORMAL)\n" \
    "uniform vec4 w3d_public7;\n" \
    "#endif\n" \
    "#ifdef PSX_OCCLUSION\n" \
    "uniform sampler2D w3d_publicTex2;\n" \
    "float psxAO(){return mix(1.0,texture2D(w3d_publicTex2,psxTexQ.xy/psxTexQ.z).r,w3d_public7.y);}\n" \
    "#else\n" \
    "#define psxAO() 1.0\n" \
    "#endif\n" \
    "#ifdef PSX_NORMAL\n" \
    "uniform sampler2D w3d_publicTex3;\n" \
    "vec3 psxMappedNormal(){vec2 uv=psxTexQ.xy/psxTexQ.z; vec3 n=normalize(psxNormal);\n" \
    "vec3 q1=dFdx(psxEye),q2=dFdy(psxEye); vec2 a=dFdx(uv),b=dFdy(uv);\n" \
    "vec3 t=cross(q2,n)*a.x+cross(n,q1)*b.x, bt=cross(q2,n)*a.y+cross(n,q1)*b.y;\n" \
    "vec3 sampled=texture2D(w3d_publicTex3,uv).xyz*2.0-1.0; float inv=inversesqrt(max(max(dot(t,t),dot(bt,bt)),1e-12));\n" \
    "return normalize(n*sampled.z+(t*sampled.x+bt*sampled.y)*inv*w3d_public7.z);}\n" \
    "#else\n" \
    "#define psxMappedNormal() normalize(psxNormal)\n" \
    "#endif\n" \
    "vec3 psxLamp(vec4 pos,vec4 cone,vec4 attenuation,vec4 amb,vec4 dif,vec4 gloss,vec4 local,vec4 settings,vec3 n,vec3 viewDir,bool front,vec3 visibility,float access){\n" \
    " vec3 l=pos.xyz; float power=1.0;\n" \
    " if(pos.w>1.5){l-=psxEye; float d=length(l); if(d<0.000001 || (amb.w>0.0 && d>=amb.w)) return vec3(0.0);\n" \
    " l/=d; float den=attenuation.x+d*(attenuation.y+d*attenuation.z); if(den>0.0) power/=den;\n" \
    " if(cone.w>-0.9999){float c=dot(-l,cone.xyz); if(c<cone.w) return vec3(0.0); power*=pow(max(c,0.0),attenuation.w);}}\n" \
    " float diffuse=front ? max(dot(n,l),0.0) : 0.0; if(diffuse<=0.0) return power*amb.rgb*access;\n" \
    " vec3 spec=gloss.rgb*pow(clamp(dot(n,normalize(l+viewDir)),0.0,1.0),gloss.w);\n" \
    " vec3 shadow=pos.w==1.0 ? visibility : pos.w==3.0 ? mix(vec3(1.0),psxTransmission.rgb,psxFaceShadow.y) : vec3(1.0);\n" \
    "#ifdef W3D_PSX_ATLAS\n" \
    " if(dif.w>0.5){float visible=dif.w>1.5 ? pointShadowVisibility(psxEye-pos.xyz,local,settings,-psxEye.z,n,diffuse) : psxSunVisibility(psxEye,n);\n" \
    " shadow=mix(psxTransmission.rgb,vec3(1.0),visible);}\n" \
    "#endif\n" \
    " return power*(amb.rgb*access+shadow*(diffuse*psxAlbedo.rgb*dif.rgb+spec));}\n" \
    "#define PSX_LIGHT(i) psxLamp(psxLamps[(i)*6],psxLamps[(i)*6+1],psxLamps[(i)*6+2],psxLamps[(i)*6+3],psxLamps[(i)*6+4],psxLamps[(i)*6+5],PSX_LOCAL(i),n,viewDir,fract(0.5*faces+0.125)>0.5,visibility,access)\n" \
    "#ifdef PSX_POINT_SLOT\n" \
    "varying vec2 psxLampFaces;\n" \
    "vec4 psxIlluminate(vec3 visibility){float access=psxAO(); vec3 normal=psxMappedNormal(); vec3 delta=psxLamps[PSX_POINT_SLOT*6].xyz-psxEye; float d=length(delta);\n" \
    " vec3 att=psxLamps[PSX_POINT_SLOT*6+2].xyz; float den=dot(att,vec3(1.0,d,d*d));\n" \
    " float power=den>0.0 ? 1.0/den : 1.0; if(d<0.000001 || (psxLamps[PSX_POINT_SLOT*6+3].w>0.0 && d>=psxLamps[PSX_POINT_SLOT*6+3].w)) power=0.0;\n" \
    " float diffuse=psxLampFaces[PSX_POINT_SLOT]*max(dot(normal,delta/max(d,0.000001)),0.0); vec3 shadow=vec3(1.0);\n" \
    "#ifdef W3D_PSX_ATLAS\n" \
    " if(psxLamps[PSX_POINT_SLOT*6+4].w>1.5) shadow=mix(psxTransmission.rgb,vec3(1.0),pointShadowVisibility(-delta,psxLocal[PSX_POINT_SLOT],psxLocalOptions[PSX_POINT_SLOT],-psxEye.z,normal,diffuse));\n" \
    "#else\n" \
    " if(psxLamps[PSX_POINT_SLOT*6+0].w==3.0) shadow=mix(shadow,psxTransmission.rgb,psxFaceShadow.y);\n" \
    "#endif\n" \
    " vec3 result=psxSurface.rgb*access+power*(psxLamps[PSX_POINT_SLOT*6+3].rgb*access+shadow*diffuse*psxAlbedo.rgb*psxLamps[PSX_POINT_SLOT*6+4].rgb);\n" \
    "#ifdef PSX_SUN_SLOT\n" \
    " vec3 direct=psxLamps[6*PSX_SUN_SLOT+4].rgb; float sun=psxLampFaces[PSX_SUN_SLOT]*max(dot(normal,psxLamps[6*PSX_SUN_SLOT].xyz),0.0);\n" \
    "#ifdef W3D_PSX_ATLAS\n" \
    " vec3 sunVisibility=psxLamps[6*PSX_SUN_SLOT+4].w>0.5 ? mix(psxTransmission.rgb,vec3(1.0),psxSunVisibility(psxEye,normal)) : vec3(1.0);\n" \
    "#else\n" \
    " vec3 sunVisibility=psxLamps[6*PSX_SUN_SLOT].w==1.0 ? visibility : vec3(1.0);\n" \
    "#endif\n" \
    " result+=psxLamps[6*PSX_SUN_SLOT+3].rgb*access+sunVisibility*sun*psxAlbedo.rgb*direct;\n" \
    "#endif\n" \
    " return vec4(result,psxAlbedo.a); }\n" \
    "#else\n" \
    "vec4 psxIlluminate(vec3 visibility){float access=psxAO(); vec3 result=psxSurface.rgb*access;\n" \
    "#if W3D_PSX_LIGHT_COUNT > 0\n" \
    " vec3 n=psxMappedNormal(),viewDir=normalize(-psxEye); float faces=floor(psxFaceShadow.x+0.5);\n" \
    "#ifdef W3D_PSX_FIXED_LIGHTS\n" \
    "#if W3D_PSX_LIGHT_COUNT > 0\n" \
    " result+=PSX_LIGHT(0); faces=floor(faces*0.5);\n" \
    "#endif\n" \
    "#if W3D_PSX_LIGHT_COUNT > 1\n" \
    " result+=PSX_LIGHT(1); faces=floor(faces*0.5);\n" \
    "#endif\n" \
    "#if W3D_PSX_LIGHT_COUNT > 2\n" \
    " result+=PSX_LIGHT(2); faces=floor(faces*0.5);\n" \
    "#endif\n" \
    "#if W3D_PSX_LIGHT_COUNT > 3\n" \
    " result+=PSX_LIGHT(3); faces=floor(faces*0.5);\n" \
    "#endif\n" \
    "#if W3D_PSX_LIGHT_COUNT > 4\n" \
    " result+=PSX_LIGHT(4); faces=floor(faces*0.5);\n" \
    "#endif\n" \
    "#if W3D_PSX_LIGHT_COUNT > 5\n" \
    " result+=PSX_LIGHT(5); faces=floor(faces*0.5);\n" \
    "#endif\n" \
    "#if W3D_PSX_LIGHT_COUNT > 6\n" \
    " result+=PSX_LIGHT(6); faces=floor(faces*0.5);\n" \
    "#endif\n" \
    "#if W3D_PSX_LIGHT_COUNT > 7\n" \
    " result+=PSX_LIGHT(7); faces=floor(faces*0.5);\n" \
    "#endif\n" \
    "#else\n" \
    " for(int i=0;i<W3D_PSX_LIGHT_COUNT;++i){if(float(i)>=psxSurface.w) break; result+=PSX_LIGHT(i); faces=floor(faces*0.5);}\n" \
    "#endif\n" \
    "#endif\n" \
    " return vec4(result,psxAlbedo.a);}\n" \
    "#endif\n"

#define W3D_PSX_SHADOW_FADE \
    "float psxShadowWeight(float z,vec4 proj,vec4 range){ float d=(proj.z-z*proj.w)/(proj.x-z*proj.y); " \
    "return step(range.x,d)*(1.0-smoothstep(range.y,range.z,d)); }\n"
#define W3D_PSX_FRAGMENT \
    "vec2 psxBaseUV(vec2 uv,float panorama){return panorama>0.5 ? vec2(fract(uv.x),clamp(uv.y,0.0,1.0)) : uv;}\n" \
    "vec4 psxColor(vec4 rgba, vec2 pixel, float cutoff, float dither){\n" \
    "  if(rgba.a<=cutoff) discard;\n" \
    "  vec2 low=mod(floor(pixel),2.0), high=mod(floor(pixel*0.5),2.0);\n" \
    "  float offset=4.0*abs(low.x-low.y)+2.0*low.y+abs(high.x-high.y)-4.0;\n" \
    "  vec3 five=floor(clamp(floor(rgba.rgb*255.0+0.5)+offset*dither,0.0,255.0)/8.0);\n" \
    "  return vec4((five*8.0+floor(five/4.0))/255.0,rgba.a);\n" \
    "}\n"

#if defined(W3D_MULTIBACKEND) && defined(__linux__) && !defined(__ANDROID__)
#define W3D_PSX_DESKTOP_GL
namespace w3dEngine { namespace gl {
    bool PreparePSXRaster(bool pixel, bool atlas);
    void UsePSXRaster(bool on, const int viewport[4], bool textured, float cutoff, const float grid[4], const PSXShadowMask& mask, const PSXPixelUniforms* lighting, bool affine, bool panorama);
} }
#endif
#endif
