// SPDX-License-Identifier: LGPL-2.1-or-later
#version 450
layout(binding=5) uniform sampler2D src;
layout(location=0) out vec4 color;
void main() {
    ivec2 p=ivec2(gl_FragCoord.xy);
    ivec2 size=textureSize(src,0);
    size.y=size.y*2/3;
    float y=texelFetch(src,p,0).r;
    // Match output.comp exactly, including the centered 4:2:0 clamp at
    // each chroma boundary. The format is UNORM, without sRGB transfer.
    vec2 extent=vec2(size);
    vec2 c=clamp(vec2(p)*0.5+0.25,vec2(0.5),extent*0.5-0.5);
    vec2 uv=(c+vec2(0.0,extent.y))/(extent*vec2(1.0,1.5));
    float u=textureLod(src,uv,0.0).r;
    float v=textureLod(src,uv+vec2(0.5,0.0),0.0).r;
    float Y=(y*65535.0-64.0)/876.0;
    vec2 C=(vec2(u,v)*65535.0-512.0)/896.0;
    vec3 rgb=vec3(Y+1.4746*C.y,Y-0.16455*C.x-0.57135*C.y,Y+1.8814*C.x);
    color=vec4(clamp(rgb,0.0,1.0),1.0);
}
