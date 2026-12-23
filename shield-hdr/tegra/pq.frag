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

// Only values near a half-code boundary need the exact BT.2020 NCL
// remainder. The float result supplies a nearby integer, so high-word
// wrap cancels in the subtraction. The remaining signed distance to
// its upper half-code boundary fits in 31 bits on all three channels.
// Red and blue reserve 2 fractional bits, green needs 14. The extra
// bits carry through even when one chroma component is negative.
vec3 resolveHalf(vec3 approximate,float luma,vec2 chroma) {
    ivec3 base=ivec3(floor(approximate));
    int y=int(luma);
    ivec2 uv=ivec2(chroma*16.0);
    int u=uv.x,v=uv.y;
    ivec3 low=ivec3(3*v,12429*u+12853*v,u);
    const uvec3 denominator=uvec3(1308160000u,721787500u,1308160000u);
    uvec3 high=uint(y)*uvec3(1527680000u,842909375u,1527680000u);
    high+=uint(v)*uvec3(137652066u,uint(-29428059),0u);
    high+=uint(u)*uvec3(0u,uint(-8475458),175626338u);
    high+=uvec3(low>>ivec3(2,14,2));
    high-=uvec3(base)*denominator+denominator/2u;
    // Exact ties round up only when the lower code is odd.
    ivec3 signBits=ivec3(high)|(low&ivec3(3,16383,3))|(base&1);
    return vec3(base+ivec3(greaterThan(signBits,ivec3(0))));
}

vec4 toRGB10(float y,vec2 chroma) {
    float luma=round(y*65535.0)-64.0;
    vec2 delta=chroma-512.0;
    float Y=luma*(1023.0/876.0);
    vec2 C=delta*(1023.0/896.0);
    // Kr=0.2627 and Kb=0.0593. Retain the full green coefficients.
    vec3 rgb=vec3(Y+1.4746*C.y,Y-0.1645531268436578*C.x-0.5713531268436578*C.y,Y+1.8814*C.x);
    vec3 code=roundEven(rgb);
    if (any(lessThan(abs(fract(rgb)-0.5),vec3(1.0/2048.0))))
        code=resolveHalf(rgb,luma,delta);
    return vec4(code*(1.0/1023.0),1.0);
}

void main() {
    ivec2 p=ivec2(gl_FragCoord.xy);
    float y=texelFetch(src,p,0).r;
    if (visibleWidth>0) {
        ivec2 size=textureSize(src,0);
        size.y=size.y*2/3;
        color=toRGB10(y,previewChroma(p,visibleWidth,size));
        return;
    }
    // Fragment centers already include the half-pixel offset. Convert
    // to normalized chroma coordinates with one precomputed affine map.
    vec2 xy=clamp(gl_FragCoord.xy,vec2(1.0),vec2(lastX,lastY));

    // Keep both subpixel phases exact, including last-column and
    // last-row clamping. UNORM bilinear sampling can lose those phases.
    vec2 cell=xy*0.5-0.5;
    vec2 base=floor(cell);
    vec2 weight=cell-base;
    vec2 uv=fma(base+1.0,vec2(scaleX,scaleY)*2.0,vec2(0.0,2.0/3.0));
    vec2 C=vec2(chromaCode(uv,weight),chromaCode(uv+vec2(0.5,0.0),weight));
    color=toRGB10(y,C);
}
