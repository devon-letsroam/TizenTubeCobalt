// SPDX-License-Identifier: LGPL-2.1-or-later
#version 450
layout(binding=5) uniform sampler2D src;
layout(location=0) out vec4 color;
// The viewport is cropped to the visible frame. Chroma interpolation
// must clamp there too, before normalization by the padded texture size.
layout(constant_id=0) const int visibleWidth=0;
layout(constant_id=1) const float scaleX=0.5/3840.0;
layout(constant_id=2) const float scaleY=1.0/6480.0;
layout(constant_id=3) const float lastX=3839.0;
layout(constant_id=4) const float lastY=2159.0;
// Gather the four unfiltered 10-bit codes and mix them with exact
// quarter-pixel weights. At the visible edge both endpoints coincide,
// so the adjacent padding or chroma plane contributes zero weight.
float chromaCode(vec2 uv,vec2 weight) {
    vec4 q=round(textureGather(src,uv).wzxy*65535.0);
    return mix(mix(q.x,q.y,weight.x),mix(q.z,q.w,weight.x),weight.y);
}

vec2 previewChroma(ivec2 p,int visible,ivec2 size) {
    ivec2 center=p>>1;
    ivec2 other=clamp(center+2*(p&ivec2(1))-1,ivec2(0),ivec2(visible,size.y)/2-1);
    vec2 weight=0.25*vec2(notEqual(center,other))+0.5*vec2(greaterThan(center,other));
    vec2 uv=vec2(min(center,other)+ivec2(1,size.y+1))/vec2(size.x,size.y*3/2);
    return vec2(chromaCode(uv,weight),chromaCode(uv+vec2(0.5,0.0),weight));
}

void main() {
    ivec2 p=ivec2(gl_FragCoord.xy);
    float y=texelFetch(src,p,0).r;
    if (visibleWidth>0) {
        ivec2 size=textureSize(src,0);
        size.y=size.y*2/3;
        float Y=(round(y*65535.0)-64.0)/876.0;
        vec2 C=(previewChroma(p,visibleWidth,size)-512.0)/896.0;
        vec3 rgb=vec3(Y+1.4746*C.y,Y-0.16455*C.x-0.57135*C.y,Y+1.8814*C.x);
        color=vec4(clamp(rgb,0.0,1.0),1.0);
        return;
    }
    // Match output.comp exactly, including the centered 4:2:0 clamp at
    // each chroma boundary. The format is UNORM, without sRGB transfer.
    // Fragment centers already include the half-pixel offset. Convert
    // to normalized chroma coordinates with one precomputed affine map.
    vec2 xy=clamp(gl_FragCoord.xy,vec2(1.0),vec2(lastX,lastY));
    vec2 uv=fma(xy,vec2(scaleX,scaleY),vec2(0.0,2.0/3.0));
    float u=textureLod(src,uv,0.0).r;
    float v=textureLod(src,uv+vec2(0.5,0.0),0.0).r;
    float Y=(y*65535.0-64.0)/876.0;
    vec2 C=(vec2(u,v)*65535.0-512.0)/896.0;
    vec3 rgb=vec3(Y+1.4746*C.y,Y-0.16455*C.x-0.57135*C.y,Y+1.8814*C.x);
    color=vec4(clamp(rgb,0.0,1.0),1.0);
}
