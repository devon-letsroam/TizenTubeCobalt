// Isolated 10-bit VP9 inter-prediction probe, not a bitstream decoder.
// One synthetic single-reference 16x16 luma predictor per workgroup.
#include <EGL/egl.h>
#include <GLES3/gl31.h>
#include <algorithm>
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <vector>

constexpr int W = 3840, H = 2160, BW = W/16, BH = H/16;
// VP9 regular eight-tap filter, even Q4 phases for unscaled Q3 luma.
// https://github.com/webmproject/libvpx/blob/main/vp9/common/vp9_filter.c
constexpr int taps[8][8] = {
  {0,0,0,128,0,0,0,0}, {-1,3,-10,122,18,-6,2,0},
  {-1,4,-16,112,37,-11,4,-1}, {-1,5,-19,97,58,-16,5,-1},
  {-1,6,-19,78,78,-19,6,-1}, {-1,5,-16,58,97,-19,5,-1},
  {-1,4,-11,37,112,-16,4,-1}, {0,2,-6,18,122,-10,3,-1}
};
struct Motion { int dx, dy, fx, fy; };
static_assert(sizeof(Motion) == 16);

const char* shader = R"(#version 310 es
precision highp int;
layout(local_size_x=128) in;
layout(binding=0) uniform highp usampler2D refPlane;
uniform ivec4 taps[16];
layout(std430,binding=0) readonly buffer Commands { ivec4 motion[]; };
layout(std430,binding=1) writeonly buffer OutputPlane { uint pairs[]; };
shared int src[23*24];
shared int tmp[23*16];
int filter8(int a,int b,int c,int d,int e,int f,int g,int h,int phase) {
    ivec4 lo=taps[2*phase]*ivec4(a,b,c,d);
    ivec4 hi=taps[2*phase+1]*ivec4(e,f,g,h);
    ivec4 s=lo+hi;
    return clamp((s.x+s.y+s.z+s.w+64)>>7,0,1023);
}
int vertical(int i,int phase) {
    return filter8(tmp[i],tmp[i+16],tmp[i+32],tmp[i+48],
                   tmp[i+64],tmp[i+80],tmp[i+96],tmp[i+112],phase);
}
void main() {
    int lane=int(gl_LocalInvocationIndex);
    ivec2 block=ivec2(gl_WorkGroupID.xy);
    ivec4 mv=motion[block.y*240+block.x];
    ivec2 origin=16*block+mv.xy-ivec2(3);
    for(int i=lane;i<23*24;i+=128) {
        ivec2 p=origin+ivec2(i%24,i/24);
        src[i]=int(texelFetch(refPlane,clamp(p,ivec2(0),ivec2(3839,2159)),0).r);
    }
    barrier();
    for(int i=lane;i<23*16;i+=128) {
        int j=(i/16)*24+i%16;
        tmp[i]=filter8(src[j],src[j+1],src[j+2],src[j+3],
                       src[j+4],src[j+5],src[j+6],src[j+7],mv.z);
    }
    barrier();
    int outIdx=(block.y*16+lane/8)*1920+block.x*8+lane%8;
    pairs[outIdx]=uint(vertical(2*lane,mv.w)) | (uint(vertical(2*lane+1,mv.w))<<16);
}
)";

void check(bool ok, const char* what) {
  if (!ok) { fprintf(stderr,"Failed: %s\n",what); exit(1); }
}
int predict(const std::vector<uint16_t>& ref, Motion m, int x, int y) {
  int sum=0;
  for(int j=0;j<8;j++) {
    int row=std::clamp(y+m.dy+j-3,0,H-1), h=0;
    for(int i=0;i<8;i++)
      h+=taps[m.fx][i]*ref[row*W+std::clamp(x+m.dx+i-3,0,W-1)];
    sum+=taps[m.fy][j]*std::clamp((h+64)>>7,0,1023);
  }
  return std::clamp((sum+64)>>7,0,1023);
}

int main() {
  EGLDisplay d=eglGetDisplay(EGL_DEFAULT_DISPLAY);
  check(eglInitialize(d,nullptr,nullptr),"eglInitialize");
  EGLConfig config;
  EGLint n, attrs[]={EGL_SURFACE_TYPE,EGL_PBUFFER_BIT,EGL_RENDERABLE_TYPE,EGL_OPENGL_ES3_BIT,EGL_NONE};
  check(eglChooseConfig(d,attrs,&config,1,&n) && n==1,"EGL config");
  EGLint size[]={EGL_WIDTH,1,EGL_HEIGHT,1,EGL_NONE};
  EGLSurface s=eglCreatePbufferSurface(d,config,size);
  EGLint version[]={EGL_CONTEXT_CLIENT_VERSION,3,EGL_NONE};
  EGLContext ctx=eglCreateContext(d,config,EGL_NO_CONTEXT,version);
  check(eglMakeCurrent(d,s,s,ctx),"eglMakeCurrent");
  printf("%s %s\n",glGetString(GL_RENDERER),glGetString(GL_VERSION));
  GLuint cs=glCreateShader(GL_COMPUTE_SHADER), prog=glCreateProgram();
  glShaderSource(cs,1,&shader,nullptr);
  glCompileShader(cs);
  GLint ok;
  char log[4096]={};
  glGetShaderiv(cs,GL_COMPILE_STATUS,&ok);
  if (!ok) { glGetShaderInfoLog(cs,sizeof log,nullptr,log); check(false,log); }
  glAttachShader(prog,cs);
  glLinkProgram(prog);
  glGetProgramiv(prog,GL_LINK_STATUS,&ok);
  if (!ok) { glGetProgramInfoLog(prog,sizeof log,nullptr,log); check(false,log); }
  glUseProgram(prog);
  glUniform4iv(glGetUniformLocation(prog,"taps[0]"),16,&taps[0][0]);
  GLuint tex, buffers[2];
  glGenTextures(1,&tex);
  glBindTexture(GL_TEXTURE_2D,tex);
  glTexParameteri(GL_TEXTURE_2D,GL_TEXTURE_MIN_FILTER,GL_NEAREST);
  glTexParameteri(GL_TEXTURE_2D,GL_TEXTURE_MAG_FILTER,GL_NEAREST);
  glTexStorage2D(GL_TEXTURE_2D,1,GL_R16UI,W,H);
  std::vector<uint16_t> ref(W*H);
  uint32_t seed=0x31415926;
  for(auto& v:ref) { seed=1664525u*seed+1013904223u; v=seed>>22; }
  glTexSubImage2D(GL_TEXTURE_2D,0,0,0,W,H,GL_RED_INTEGER,GL_UNSIGNED_SHORT,ref.data());
  std::vector<Motion> commands(BW*BH);
  glGenBuffers(2,buffers);
  constexpr GLenum target=GL_SHADER_STORAGE_BUFFER;
  glBindBuffer(target,buffers[1]);
  glBufferData(target,W*H*2,nullptr,GL_DYNAMIC_COPY);
  glBindBufferBase(target,1,buffers[1]);
  glBindBuffer(target,buffers[0]);
  glBufferData(target,commands.size()*sizeof(Motion),nullptr,GL_STREAM_DRAW);
  glBindBufferBase(target,0,buffers[0]);
  glFinish();
  check(glGetError()==GL_NO_ERROR,"setup");
  using Clock=std::chrono::steady_clock;
  std::vector<double> times;
  for(int frame=-3;frame<10;frame++) {
    auto start=Clock::now();
    for(int i=0;i<BW*BH;i++) {
      int k=i+frame+64;
      commands[i]={(k*13%35)-17,(k*31%29)-14,k%8,(k/8)%8};
    }
    glBufferSubData(target,0,commands.size()*sizeof(Motion),commands.data());
    glDispatchCompute(BW,BH,1);
    glMemoryBarrier(GL_SHADER_STORAGE_BARRIER_BIT|GL_BUFFER_UPDATE_BARRIER_BIT);
    glFinish();
    double ms=std::chrono::duration<double,std::milli>(Clock::now()-start).count();
    check(glGetError()==GL_NO_ERROR,"dispatch");
    if(frame>=0) times.push_back(ms);
  }
  glBindBuffer(target,buffers[1]);
  auto out=static_cast<const uint16_t*>(glMapBufferRange(target,0,W*H*2,GL_MAP_READ_BIT));
  check(out,"map result");
  int samples=0;
  for(int i=0;i<BW*BH;i++) {
    int bx=i%BW, by=i/BW;
    bool edge=bx==0 || by==0 || bx==BW-1 || by==BH-1;
    for(int j=0;j<(edge?256:1);j++) {
      int x=bx*16+(edge?j%16:(i*7)%16), y=by*16+(edge?j/16:(i/16)%16);
      int expected=predict(ref,commands[i],x,y);
      if(expected!=out[y*W+x]) {
        fprintf(stderr,"Mismatch (%d,%d) CPU=%d GPU=%u\n",x,y,expected,out[y*W+x]);
        return 1;
      }
      samples++;
    }
  }
  check(glUnmapBuffer(target),"unmap");
  printf("%d verified samples, all 64 phase pairs and border blocks. 4K luma ms:",samples);
  double sum=0;
  for(double t:times) { printf(" %.2f",t); sum+=t; }
  std::sort(times.begin(),times.end());
  printf("\nmean %.2f ms, median %.2f ms. Includes command creation/upload, dispatch, barrier, glFinish. Excludes resident reference upload and readback.\n",sum/times.size(),(times[4]+times[5])/2);
  eglMakeCurrent(d,EGL_NO_SURFACE,EGL_NO_SURFACE,EGL_NO_CONTEXT);
  eglDestroyContext(d,ctx);
  eglDestroySurface(d,s);
  eglTerminate(d);
}
