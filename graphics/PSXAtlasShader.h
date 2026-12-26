#include "PointShadowShader.h"
// Shared shadow depth atlas lookup for PSX per-pixel lighting.
#define W3D_PSX_ATLAS_FRAGMENT \
"uniform sampler2D psxAtlas;\n" \
"uniform mat4 psxWorld, psxCascade[4];\n" \
"uniform vec4 psxBoxes[4], psxCuts, psxOffset, psxGrid, psxRange, psxOptions, psxLocal[8], psxLocalOptions[8];\n" \
"float psxSunCompare(vec2 uv,float z){\n" \
"    vec4 d=texture2D(psxAtlas,uv);\n" \
"    return step(z,dot(d.rg,vec2(1.0,1.0/255.0)));\n" \
"}\n" \
"float psxSunFilter(vec2 uv,float z,vec2 lo,vec2 hi){\n" \
"    if(psxOptions.w<0.5) return psxSunCompare(clamp(uv,lo,hi),z);\n" \
"    vec2 texel=1.0/psxRange.xy, t=uv*psxRange.xy-0.5, f=fract(t), b=(floor(t)+0.5)*texel;\n" \
"    return mix(mix(psxSunCompare(clamp(b,lo,hi),z),psxSunCompare(clamp(b+vec2(texel.x,0.0),lo,hi),z),f.x),\n" \
"               mix(psxSunCompare(clamp(b+vec2(0.0,texel.y),lo,hi),z),psxSunCompare(clamp(b+texel,lo,hi),z),f.x),f.y);\n" \
"}\n" \
"float psxFade(float s,float dz){return mix(s,1.0,smoothstep(psxRange.z,psxRange.w,dz));}\n" \
"float psxSunVisibility(vec3 eye,vec3 n){\n" \
"    float dz=-eye.z; if(dz<psxOptions.z || dz>=psxRange.w) return 1.0;\n" \
"    int i=dz<psxCuts.x ? 0 : dz<psxCuts.y ? 1 : dz<psxCuts.z ? 2 : 3;\n" \
"    vec3 q; vec4 box;\n" \
"#ifdef W3D_PSX_FIXED_LIGHTS\n" \
"#define PSX_CASCADE(j) {q=(psxCascade[j]*vec4(eye+n*psxOffset[j],1.0)).xyz; box=psxBoxes[j];}\n" \
"    if(i==0) PSX_CASCADE(0) else if(i==1) PSX_CASCADE(1) else if(i==2) PSX_CASCADE(2) else PSX_CASCADE(3)\n" \
"#else\n" \
"    q=(psxCascade[i]*vec4(eye+n*psxOffset[i],1.0)).xyz; box=psxBoxes[i];\n" \
"#endif\n" \
"    vec2 pad=0.5/psxRange.xy;\n" \
"    return psxFade(psxSunFilter(q.xy,q.z,box.xy+pad,box.zw-pad),dz);\n" \
"}\n" \
"#define LS_HP \n" \
"#define LS_TEXTURE psxAtlas\n" \
"#define LS_GRID psxGrid\n" \
"#define LS_RANGE psxRange\n" \
"#define LS_OPTIONS psxOptions\n" \
"#define LS_WORLD psxWorld\n" \
W3D_POINT_SHADOW_FUNCTIONS
