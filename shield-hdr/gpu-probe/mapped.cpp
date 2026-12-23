// Single-threaded 4K 10-bit luma plane access, with no CPU/GPU overlap.
// Packed SSBO reads verify every sample after each persistent CPU rewrite.
#include <EGL/egl.h>
#include <GLES3/gl31.h>
#include <GLES2/gl2ext.h>
#include <algorithm>
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <vector>

constexpr int N=3840*2160, bytes=N*2;
constexpr GLenum target=GL_SHADER_STORAGE_BUFFER;
const char* source=R"(#version 310 es
precision highp int;
layout(local_size_x=128) in;
layout(std430,binding=0) readonly buffer Input { uint pairs[]; };
layout(std430,binding=1) writeonly buffer Output { uint masks[]; };
uniform uint seed;
void main(){
  uint i=gl_GlobalInvocationID.x;
  uint a=(i*2u*37u+seed)&1023u;
  uint b=(a+37u)&1023u;
  masks[i]=pairs[i]^(a|(b<<16));
}
)";
void check(bool ok,const char* msg) {
  if(!ok){ fprintf(stderr,"%s failed, GL error %x\n",msg,glGetError()); exit(1); }
}
using Clock=std::chrono::steady_clock;
double elapsed(Clock::time_point t) {
  return std::chrono::duration<double,std::milli>(Clock::now()-t).count();
}
__attribute__((noinline)) void writePlane(uint16_t* p,unsigned seed) {
  for(unsigned i=0;i<N;i++) p[i]=(i*37u+seed)&1023;
}
__attribute__((noinline)) unsigned readPlane(const uint16_t* p) {
  unsigned s=0;
  for(int i=0;i<N;i++) s+=p[i];
  return s;
}
// Accumulate across rows of an 8x8 predictor block before advancing.
__attribute__((noinline)) unsigned blocks(const uint16_t* p) {
  unsigned s=0;
  for(int y=0;y<2160;y+=8)
    for(int x=0;x<3840;x+=8)
      for(int j=0;j<8;j++)
        for(int k=0;k<8;k++) s+=p[(y+j)*3840+x+k];
  return s;
}
void report(const char* label,std::vector<double> ms) {
  std::sort(ms.begin(),ms.end());
  double mid=ms[ms.size()/2];
  printf("%s median %.3f ms (%.2f GB/s), %.3f–%.3f ms\n",label,mid,bytes/1e6/mid,ms.front(),ms.back());
}
int main() {
  EGLDisplay d=eglGetDisplay(EGL_DEFAULT_DISPLAY);
  check(eglInitialize(d,nullptr,nullptr),"eglInitialize");
  EGLConfig config;
  EGLint n,attrs[]={EGL_SURFACE_TYPE,EGL_PBUFFER_BIT,EGL_RENDERABLE_TYPE,EGL_OPENGL_ES3_BIT,EGL_NONE};
  check(eglChooseConfig(d,attrs,&config,1,&n)&&n==1,"config");
  EGLint size[]={EGL_WIDTH,1,EGL_HEIGHT,1,EGL_NONE}, version[]={EGL_CONTEXT_CLIENT_VERSION,3,EGL_NONE};
  EGLSurface s=eglCreatePbufferSurface(d,config,size);
  EGLContext ctx=eglCreateContext(d,config,EGL_NO_CONTEXT,version);
  check(eglMakeCurrent(d,s,s,ctx),"context");
  printf("%s %s\n",glGetString(GL_RENDERER),glGetString(GL_VERSION));
  auto extensions=reinterpret_cast<const char*>(glGetString(GL_EXTENSIONS));
  if(strstr(extensions,"GL_EXT_texture_buffer")) {
    GLint limit=0;
    glGetIntegerv(GL_MAX_TEXTURE_BUFFER_SIZE_EXT,&limit);
    printf("Texture buffer limit %d texels\n",limit);
  }
#ifdef TEST_AHB
  auto storage=reinterpret_cast<PFNGLBUFFERSTORAGEEXTERNALEXTPROC>(eglGetProcAddress("glBufferStorageExternalEXT"));
  auto client=reinterpret_cast<PFNEGLGETNATIVECLIENTBUFFERANDROIDPROC>(eglGetProcAddress("eglGetNativeClientBufferANDROID"));
  check(client&&storage&&strstr(extensions,"GL_EXT_external_buffer"),"GL_EXT_external_buffer");
#else
  auto storage=reinterpret_cast<PFNGLBUFFERSTORAGEEXTPROC>(eglGetProcAddress("glBufferStorageEXT"));
  check(storage&&strstr(extensions,"GL_EXT_buffer_storage"),"GL_EXT_buffer_storage");
#endif
  GLuint buffers[2];
  glGenBuffers(2,buffers);
  glBindBuffer(target,buffers[0]);
#ifdef TEST_AHB
  constexpr uint64_t cpu=AHARDWAREBUFFER_USAGE_CPU_READ_OFTEN|AHARDWAREBUFFER_USAGE_CPU_WRITE_OFTEN;
  AHardwareBuffer_Desc desc{};
  desc.width=bytes;
  desc.height=desc.layers=1;
  desc.format=AHARDWAREBUFFER_FORMAT_BLOB;
  desc.usage=cpu|AHARDWAREBUFFER_USAGE_GPU_DATA_BUFFER;
  AHardwareBuffer* ahb=nullptr;
  check(AHardwareBuffer_allocate(&desc,&ahb)==0,"AHardwareBuffer_allocate");
  auto cb=client(ahb);
  check(cb,"eglGetNativeClientBufferANDROID");
  storage(target,0,bytes,cb,0);
  GLenum error=glGetError();
  if(error){ fprintf(stderr,"external storage failed: %x\n",error); return 1; }
  std::vector<double> locks,unlocks;
#else
  GLbitfield flags=GL_MAP_READ_BIT|GL_MAP_WRITE_BIT|GL_MAP_PERSISTENT_BIT_EXT|GL_MAP_COHERENT_BIT_EXT;
  storage(target,bytes,nullptr,flags);
  auto mapped=static_cast<uint16_t*>(glMapBufferRange(target,0,bytes,flags));
  check(mapped,"persistent coherent read/write");
#endif
  glBindBufferBase(target,0,buffers[0]);
  glBindBuffer(target,buffers[1]);
  glBufferData(target,bytes,nullptr,GL_STREAM_READ);
  glBindBufferBase(target,1,buffers[1]);
  GLuint cs=glCreateShader(GL_COMPUTE_SHADER),p=glCreateProgram();
  glShaderSource(cs,1,&source,nullptr);
  glCompileShader(cs);
  glAttachShader(p,cs);
  glLinkProgram(p);
  GLint ok;
  glGetProgramiv(p,GL_LINK_STATUS,&ok);
  check(ok,"compute shader");
  glUseProgram(p);
  GLint loc=glGetUniformLocation(p,"seed");
  std::vector<uint16_t> regular(N);
  std::vector<double> writes[2],reads[2],tiles[2],gpu;
  for(int iter=-2;iter<5;iter++) {
    unsigned seed=(iter+3)*83;
#ifdef TEST_AHB
    void* ptr=nullptr;
    auto lockStart=Clock::now();
    check(AHardwareBuffer_lock(ahb,cpu,-1,nullptr,&ptr)==0,"CPU lock");
    if(iter>=0) locks.push_back(elapsed(lockStart));
    auto mapped=static_cast<uint16_t*>(ptr);
#endif
    unsigned sums[2];
    for(int k=0;k<2;k++) {
      int mode=(iter&1)^k;
      auto mem=mode?mapped:regular.data();
      auto start=Clock::now();
      writePlane(mem,seed);
      auto w=elapsed(start);
      start=Clock::now();
      sums[mode]=readPlane(mem);
      auto r=elapsed(start);
      start=Clock::now();
      auto b=blocks(mem);
      auto t=elapsed(start);
      check(sums[mode]==b,"CPU block read");
      if(iter>=0) {
        writes[mode].push_back(w);
        reads[mode].push_back(r);
        tiles[mode].push_back(t);
      }
    }
#ifdef TEST_AHB
    auto unlockStart=Clock::now();
    check(AHardwareBuffer_unlock(ahb,nullptr)==0,"CPU unlock");
    if(iter>=0) unlocks.push_back(elapsed(unlockStart));
#endif
    check(sums[0]==sums[1],"CPU checksum");
    auto start=Clock::now();
    glUniform1ui(loc,seed);
    glDispatchCompute(N/2/128,1,1);
    glMemoryBarrier(GL_BUFFER_UPDATE_BARRIER_BIT);
    glFinish();
    if(iter>=0) gpu.push_back(elapsed(start));
    check(glGetError()==GL_NO_ERROR,"dispatch");
    auto errors=static_cast<const uint32_t*>(glMapBufferRange(target,0,bytes,GL_MAP_READ_BIT));
    check(errors,"result mapping");
    for(int i=0;i<N/2;i++) check(errors[i]==0,"GPU coherence");
    check(glUnmapBuffer(target),"output unmap");
  }
  report("cached write",writes[0]); report("mapped write",writes[1]);
  report("cached read",reads[0]); report("mapped read",reads[1]);
  report("cached 8x8 read",tiles[0]); report("mapped 8x8 read",tiles[1]);
  report("GPU SSBO read + compare + output (input GB/s)",gpu);
  printf("All %d luma samples matched on each of 7 writes\n",N);
  glBindBuffer(target,buffers[0]);
#ifdef TEST_AHB
  std::sort(locks.begin(),locks.end());
  std::sort(unlocks.begin(),unlocks.end());
  printf("AHB lock median %.3f ms, unlock median %.3f ms\n",locks[2],unlocks[2]);
  glDeleteBuffers(2,buffers);
  AHardwareBuffer_release(ahb);
#else
  check(glUnmapBuffer(target),"input unmap");
#endif
  eglMakeCurrent(d,EGL_NO_SURFACE,EGL_NO_SURFACE,EGL_NO_CONTEXT);
  eglDestroyContext(d,ctx);
  eglDestroySurface(d,s);
  eglTerminate(d);
}
