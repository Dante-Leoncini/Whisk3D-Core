#pragma once
// Cube faces and the camera inset use the same depth encoding and atlas on all shader backends.
// Grow the blocker search and disk sample counts with their projected footprints in texels.
// Opposite pairs keep the disk centered; fractional weights introduce new taps continuously.
// Compare the depth samples on the receiver plane so a sloping floor cannot shadow itself as the filter widens.
#define W3D_POINT_SHADOW_FUNCTIONS \
 "LS_HP vec3 pointDepths(LS_HP vec2 uv){LS_HP vec4 d=texture2D(LS_TEXTURE,uv); LS_HP float moving=dot(d.ba,vec2(1.0,1.0/255.0)); LS_HP float fixedZ=dot(d.rg,vec2(1.0,1.0/255.0)); return vec3(min(fixedZ,moving),moving,fixedZ);}\n" \
 "LS_HP float pointLayer(LS_HP vec3 v,float layer){return layer<0.5 ? v.x : (layer<1.5 ? v.y : v.z);}\n" \
 "LS_HP float pointDepth(LS_HP vec2 uv,float layer){return pointLayer(pointDepths(uv),layer);}\n" \
 "vec3 pointDepthTest(LS_HP vec2 uv, LS_HP float z){return step(vec3(z),pointDepths(uv));}\n" \
 "vec3 pointPlaneTest(LS_HP vec2 tap,LS_HP vec2 uv,LS_HP vec2 slope,LS_HP float z){LS_HP float dz=dot((floor(tap*LS_RANGE.xy)+0.5)/LS_RANGE.xy-uv,slope);return pointDepthTest(tap,min(1.0,z+dz));}\n" \
 "LS_HP float pointPlaneDepth(LS_HP vec2 tap,LS_HP vec2 uv,LS_HP vec2 slope,float layer){LS_HP float stored=pointDepth(tap,layer);return stored>=1.0 ? stored : stored-dot((floor(tap*LS_RANGE.xy)+0.5)/LS_RANGE.xy-uv,slope);}\n" \
"LS_HP vec3 pointTile(LS_HP float tile) {\n" \
"    LS_HP vec2 grid=LS_GRID.xy;\n" \
"    LS_HP float inset=LS_GRID.w-1.0, width=LS_GRID.z;\n" \
"    if (inset>=0.0) {\n" \
"        if (tile==inset) return vec3(0.0,0.0,width);\n" \
"        if (tile>inset) tile-=1.0;\n" \
"        LS_HP float side=grid.x-width;\n" \
"        if (tile<width*side) return vec3(mod(tile,side)+width,floor(tile/side),1.0);\n" \
"        tile+=width*width;\n" \
"    }\n" \
"    return vec3(mod(tile,grid.x),floor(tile/grid.x),1.0);\n" \
"}\n" \
"LS_HP float pointDistance(LS_HP float z,LS_HP vec4 light){return light.y*light.z/max(light.y,light.z-z*(light.z-light.y));}\n" \
"vec3 pointVisibilityAt(LS_HP float tile, LS_HP vec2 direction, LS_HP float span,\n" \
"                        LS_HP float distanceZ, LS_HP vec4 light, LS_HP vec4 settings, LS_HP vec2 raySlope, float incidence) {\n" \
"    LS_HP vec3 cell=pointTile(tile);\n" \
"    LS_HP vec2 texel=1.0/LS_RANGE.xy, grid=LS_GRID.xy;\n" \
"    LS_HP vec2 lo=cell.xy/grid+0.5*texel, hi=(cell.xy+cell.z)/grid-0.5*texel;\n" \
"    LS_HP vec2 uv=(cell.xy+cell.z*(0.5+0.5*direction))/grid;\n" \
"    LS_HP float footprint=2.0*distanceZ*texel.x*grid.x*span/cell.z;\n" \
"    LS_HP float depth=max(light.y,distanceZ-max(0.0001,footprint)*light.w/max(0.25,incidence));\n" \
"    LS_HP float z=light.z*(1.0-light.y/depth)/(light.z-light.y)-0.00002;\n" \
 "    LS_HP vec2 slope=raySlope*(2.0*span*grid/cell.z);\n" \
"#define POINT_DEPTH_AT(offset) pointPlaneDepth(clamp(uv+(offset),lo,hi),uv,slope,settings.z)\n" \
"#ifdef W3D_PSX_SINGLE_TAP\n" \
"    return pointDepthTest(clamp(uv,lo,hi),z);\n" \
"#elif defined(W3D_PSX_FIXED_LIGHTS)\n" \
"    if(settings.x<=0.0) return pointDepthTest(clamp(uv,lo,hi),z);\n" \
"    vec2 search=min(vec2(settings.x*cell.z/(2.0*distanceZ*span))/grid,(hi-lo)*0.18);\n" \
"    float blocker=pointDepth(clamp(uv,lo,hi),settings.z);\n" \
"    float blockerZ=pointDistance(blocker,light);\n" \
"    vec2 radius=max(texel*0.5,clamp((distanceZ-blockerZ)/max(blockerZ,light.y),0.0,1.0)*search);\n" \
"    vec2 dir=radius*vec2(0.7071,0.7071);\n" \
"    return 0.5*(pointPlaneTest(clamp(uv-dir,lo,hi),uv,slope,z)+pointPlaneTest(clamp(uv+dir,lo,hi),uv,slope,z));\n" \
"#else\n" \
"    if(LS_OPTIONS.w>0.5 && settings.x>0.0){\n" \
"        LS_HP vec2 search=min(vec2(settings.x*cell.z/(2.0*distanceZ*span))/grid,(hi-lo)*0.18);\n" \
"        LS_HP float width=search.x/texel.x;\n" \
"        if(width>1.0){\n" \
"            LS_HP float center=POINT_DEPTH_AT(vec2(0.0));\n" \
"            LS_HP float blockers=0.0, distanceSum=0.0;\n" \
"            if(center<z){distanceSum=pointDistance(center,light); blockers=1.0;}\n" \
"            vec2 axis=vec2(0.92388,0.38268);\n" \
"            for(int i=0;i<8;i++){\n" \
"                float weight=clamp(2.0+width*0.125-float(i),0.0,1.0);\n" \
"                if(weight<=0.0) break;\n" \
"                LS_HP vec2 diskOffset=axis*sqrt(fract(0.25+float(i)*0.618034))*search;\n" \
"                LS_HP float a=POINT_DEPTH_AT(diskOffset), b=POINT_DEPTH_AT(-diskOffset);\n" \
"                if(a<z){distanceSum+=weight*pointDistance(a,light); blockers+=weight;}\n" \
"                if(b<z){distanceSum+=weight*pointDistance(b,light); blockers+=weight;}\n" \
"                axis=mat2(0.362375,0.932032,-0.932032,0.362375)*axis;\n" \
"            }\n" \
"            if(blockers>0.0){\n" \
"                LS_HP float blockerZ=distanceSum/blockers;\n" \
"                LS_HP vec2 radius=min(max(distanceZ-blockerZ,0.0)/max(blockerZ,light.y)*search,(hi-lo)*0.18);\n" \
"                float reach=radius.x/texel.x;\n" \
"                if(reach>1.0){\n" \
"                    float pairs=clamp(4.0+reach,4.0,32.0);\n" \
"                    vec3 sum=vec3(0.0);\n" \
"                    axis=vec2(0.980785,0.195090);\n" \
"                    for(int i=0;i<32;i++){\n" \
"                        float weight=clamp(pairs-float(i),0.0,1.0);\n" \
"                        if(weight<=0.0) break;\n" \
"                        LS_HP vec2 diskOffset=axis*sqrt(fract(0.5+float(i)*0.618034))*radius;\n" \
"                        sum+=weight*(pointPlaneTest(clamp(uv+diskOffset,lo,hi),uv,slope,z)+pointPlaneTest(clamp(uv-diskOffset,lo,hi),uv,slope,z));\n" \
"                        axis=mat2(0.362375,0.932032,-0.932032,0.362375)*axis;\n" \
"                    }\n" \
"                    return sum/(2.0*pairs);\n" \
"                }\n" \
"            }\n" \
"        }\n" \
"    }\n" \
"    LS_HP vec2 t=uv*LS_RANGE.xy-0.5, f=fract(t), base=(floor(t)+0.5)*texel;\n" \
"    vec3 a=pointDepthTest(clamp(base,lo,hi),z), b=pointDepthTest(clamp(base+vec2(texel.x,0.0),lo,hi),z);\n" \
"    vec3 c=pointDepthTest(clamp(base+vec2(0.0,texel.y),lo,hi),z), d=pointDepthTest(clamp(base+texel,lo,hi),z);\n" \
"    vec3 v=mix(mix(a,b,f.x),mix(c,d,f.x),f.y);\n" \
"    return LS_OPTIONS.w>0.5 ? v : smoothstep(0.30,0.70,v);\n" \
"#endif\n" \
"}\n" \
"LS_HP vec3 pointFace(LS_HP vec3 d,float face) {\n" \
"    if (face<1.5) return face<0.5 ? vec3(-d.z,d.y,d.x) : vec3(d.z,d.y,-d.x);\n" \
"    if (face<3.5) return face<2.5 ? vec3(d.x,-d.z,d.y) : vec3(d.x,d.z,-d.y);\n" \
"    return face<4.5 ? vec3(d.x,d.y,d.z) : vec3(-d.x,d.y,-d.z);\n" \
"}\n" \
"vec3 pointShadowLayers(LS_HP vec3 delta,LS_HP vec4 light,LS_HP vec4 settings,LS_HP float cameraZ,LS_HP vec3 eyeNormal,float incidence) {\n" \
"    if (cameraZ<LS_OPTIONS.z || cameraZ>=LS_RANGE.w) return vec3(1.0);\n" \
"    LS_HP vec3 d=mat3(LS_WORLD)*delta;\n" \
 "    LS_HP vec3 worldNormal=mat3(LS_WORLD)*eyeNormal; LS_HP float plane=dot(worldNormal,d);\n" \
"    LS_HP vec3 gradient=abs(plane)>0.0001 ? -worldNormal*(light.y*light.z/((light.z-light.y)*plane)) : vec3(0.0);\n" \
"    LS_HP vec4 window=LS_WORLD[3];\n" \
 "#ifdef W3D_PSX_FIXED_LIGHTS\n" \
"    LS_HP vec3 a=abs(d); float face=a.x>=a.y && a.x>=a.z ? (d.x>0.0 ? 0.0 : 1.0) : a.y>=a.z ? (d.y>0.0 ? 2.0 : 3.0) : (d.z>0.0 ? 4.0 : 5.0);\n" \
"    LS_HP vec3 q=pointFace(d,face); if(q.z<=light.y || q.z>=light.z) return vec3(1.0);\n" \
"    LS_HP vec2 uv=q.xy/q.z; float tile=light.x-1.0+face, span=1.0;\n" \
"    if(window.w==light.x+face){vec2 crop=(uv-window.xy)/window.z; if(max(abs(crop.x),abs(crop.y))<0.95){uv=crop;tile=LS_GRID.w-1.0;span=window.z;}}\n" \
"    vec3 vis=pointVisibilityAt(tile,uv,span,q.z,light,settings,pointFace(gradient,face).xy,incidence);\n" \
"#else\n" \
"    float weight=0.0, focusFace=window.w-light.x; vec3 vis=vec3(1.0);\n" \
"    if (focusFace>=0.0 && focusFace<6.0) {\n" \
"        LS_HP vec3 q=pointFace(d,focusFace);\n" \
"        if (q.z>light.y && q.z<light.z) {\n" \
"            LS_HP vec2 crop=(q.xy/q.z-window.xy)/window.z;\n" \
"            weight=1.0-smoothstep(0.85,1.0,max(abs(crop.x),abs(crop.y)));\n" \
"            if (weight>0.0) vis=pointVisibilityAt(LS_GRID.w-1.0,crop,window.z,q.z,light,settings,pointFace(gradient,focusFace).xy,incidence);\n" \
"        }\n" \
"    }\n" \
"    if (weight<1.0) {\n" \
"        LS_HP vec3 a=abs(d);\n" \
"        float face=a.x>=a.y && a.x>=a.z ? (d.x>0.0 ? 0.0 : 1.0) :\n" \
"                   a.y>=a.z ? (d.y>0.0 ? 2.0 : 3.0) : (d.z>0.0 ? 4.0 : 5.0);\n" \
"        LS_HP vec3 q=pointFace(d,face);\n" \
"        vec3 base=vec3(1.0);\n" \
"        if(q.z>light.y && q.z<light.z) base=pointVisibilityAt(light.x-1.0+face,q.xy/q.z,1.0,q.z,light,settings,pointFace(gradient,face).xy,incidence);\n" \
"        vis=mix(base,vis,weight);\n" \
"    }\n" \
"#endif\n" \
"    return 1.0-settings.y*(1.0-vis)*(1.0-smoothstep(LS_RANGE.z,LS_RANGE.w,cameraZ));\n" \
"}\n" \
"float pointShadowVisibility(LS_HP vec3 delta,LS_HP vec4 light,LS_HP vec4 settings,LS_HP float cameraZ,LS_HP vec3 eyeNormal,float incidence){return pointLayer(pointShadowLayers(delta,light,settings,cameraZ,eyeNormal,incidence),settings.z);}\n"
