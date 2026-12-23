// Compare both HDRTube chroma modes on the same offscreen 10-bit target.
#include "tegra_chroma.h"
#include "shaders.h"
#include <algorithm>
#include <chrono>
#include <cstdio>
#include <cstring>
#include <cstdlib>
#include <vector>

constexpr int W=3840,H=2160;
void check(bool ok,const char* what) {
  if(!ok) { fprintf(stderr,"Failed: %s (GL 0x%x)\n",what,glGetError()); exit(1); }
}
GLuint program(int mode) {
  GLuint p=glCreateProgram();
  GLint ok;
  char info[4096]={};
  for(GLenum type:{GL_VERTEX_SHADER,GL_FRAGMENT_SHADER}) {
    GLuint s=glCreateShader(type);
    const char* code[]={"#version 310 es\n",type!=GL_FRAGMENT_SHADER ? "" :
                        mode==2 ? "#define BUFFER_Y\n#define TEGRA_CHROMA\n" :
                        mode==1 ? "#define TEGRA_CHROMA\n" : "",
                        type==GL_VERTEX_SHADER?VERTEX:FRAGMENT};
    glShaderSource(s,3,code,nullptr);
    glCompileShader(s);
    glGetShaderiv(s,GL_COMPILE_STATUS,&ok);
    if(!ok) { glGetShaderInfoLog(s,sizeof info,nullptr,info); check(false,info); }
    glAttachShader(p,s);
    glDeleteShader(s);
  }
  glBindAttribLocation(p,0,"aPos");
  glBindAttribLocation(p,1,"aTex");
  glLinkProgram(p);
  glGetProgramiv(p,GL_LINK_STATUS,&ok);
  if(!ok) { glGetProgramInfoLog(p,sizeof info,nullptr,info); check(false,info); }
  glUseProgram(p);
  glUniform1i(glGetUniformLocation(p,"uY"),mode==2?7:0);
  glUniform1i(glGetUniformLocation(p,"uU"),1);
  glUniform1i(glGetUniformLocation(p,"uV"),2);
  glUniform2f(glGetUniformLocation(p,"uLumaSize"),W,H);
  glUniform2f(glGetUniformLocation(p,"uChromaSize"),W/2,H/2);
  for(auto name:{"uHdrOutput","uTransfer","uBt2020"}) glUniform1i(glGetUniformLocation(p,name),1);
  glUniform1i(glGetUniformLocation(p,"uFullRange"),0);
  glUniform1f(glGetUniformLocation(p,"uPeakNits"),1000.f);
  return p;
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
  GLuint p[]={program(0),program(1),program(2)},fbo,rbo,vbo,y,uv[4];
  glGenFramebuffers(1,&fbo);
  glBindFramebuffer(GL_FRAMEBUFFER,fbo);
  glGenRenderbuffers(1,&rbo);
  glBindRenderbuffer(GL_RENDERBUFFER,rbo);
  glRenderbufferStorage(GL_RENDERBUFFER,GL_RGB10_A2,W,H);
  glFramebufferRenderbuffer(GL_FRAMEBUFFER,GL_COLOR_ATTACHMENT0,GL_RENDERBUFFER,rbo);
  check(glCheckFramebufferStatus(GL_FRAMEBUFFER)==GL_FRAMEBUFFER_COMPLETE,"RGB10_A2");
  glViewport(0,0,W,H);
  const float quad[]={-1,-1,0,0, 1,-1,1,0, -1,1,0,1, 1,1,1,1};
  glGenBuffers(1,&vbo);
  glBindBuffer(GL_ARRAY_BUFFER,vbo);
  glBufferData(GL_ARRAY_BUFFER,sizeof quad,quad,GL_STATIC_DRAW);
  for(int i=0;i<2;i++) {
    glVertexAttribPointer(i,2,GL_FLOAT,GL_FALSE,16,reinterpret_cast<void*>(8L*i));
    glEnableVertexAttribArray(i);
  }
  glGenTextures(1,&y);
  glBindTexture(GL_TEXTURE_2D,y);
  glTexStorage2D(GL_TEXTURE_2D,1,GL_R16UI,W,H);
  glTexParameteri(GL_TEXTURE_2D,GL_TEXTURE_MIN_FILTER,GL_NEAREST);
  glTexParameteri(GL_TEXTURE_2D,GL_TEXTURE_MAG_FILTER,GL_NEAREST);
  check(createChromaViews(W/2,H/2,uv),"createChromaViews");
  // Limited range PQ ramp, grain, colour gradients and high-contrast boundaries.
  std::vector<uint16_t> planes[3];
  uint32_t seed=137;
  for(int i=0;i<3;i++) {
    int w=i?W/2:W, h=i?H/2:H;
    planes[i].resize(w*h);
    for(int j=0;j<h;j++) for(int x=0;x<w;x++) {
      seed=seed*1664525u+1013904223u;
      int noise=int(seed>>27)-16;
      int val=i ? 512+((i==1?x:j)%320)-160+noise/2 : 80+820*x/w+noise;
      if(i && j<80) val=((x/29+j/9+i)&1)?960:64;
      planes[i][j*w+x]=val;
    }
  }
  auto storage=reinterpret_cast<PFNGLBUFFERSTORAGEEXTPROC>(eglGetProcAddress("glBufferStorageEXT"));
  GLuint pbo=0; glGenBuffers(1,&pbo);glBindBuffer(GL_PIXEL_UNPACK_BUFFER,pbo);
  int total=W*H*3;
  GLbitfield flags=GL_MAP_WRITE_BIT|GL_MAP_PERSISTENT_BIT_EXT|GL_MAP_COHERENT_BIT_EXT;
  storage(GL_PIXEL_UNPACK_BUFFER,total,nullptr,flags);
  auto mem=static_cast<uint8_t*>(glMapBufferRange(GL_PIXEL_UNPACK_BUFFER,0,total,flags));
  check(mem,"map");
  glBindBuffer(GL_PIXEL_UNPACK_BUFFER,0);
  auto tbuf=(PFNGLTEXBUFFEREXTPROC)eglGetProcAddress("glTexBufferEXT");GLuint luma=0;
  glGenTextures(1,&luma);glActiveTexture(GL_TEXTURE7);glBindTexture(GL_TEXTURE_BUFFER_EXT,luma);
  tbuf(GL_TEXTURE_BUFFER_EXT, GL_R16UI,pbo);check(glGetError()==0,"texbuffer");
  auto upload=[&](bool direct=false) {
    size_t offset=0;
    if(direct) {
      for(int i=0;i<3;i++){
        memcpy(mem+offset,planes[i].data(),planes[i].size()*2);
        offset+=planes[i].size()*2;
      }
      glBindBuffer(GL_PIXEL_UNPACK_BUFFER,pbo);
      offset=0;
    }
    for(int i=0;i<3;i++) {
      glActiveTexture(GL_TEXTURE0+i);
      glBindTexture(GL_TEXTURE_2D,i?uv[i-1]:y);
      if(i||!direct)glTexSubImage2D(GL_TEXTURE_2D,0,0,0,i?W/2:W,i?H/2:H,GL_RED_INTEGER,GL_UNSIGNED_SHORT,direct?(void*)offset:planes[i].data());
      offset+=planes[i].size()*2;
    }
    if(direct)glBindBuffer(GL_PIXEL_UNPACK_BUFFER,0);
  };
  upload(true);
  upload();
  glFinish();
  auto draw=[&](int mode,bool stream) {
    auto start=std::chrono::steady_clock::now();
    if(stream) upload(mode==2);
    glUseProgram(p[mode]);
    for(int i=0;i<2;i++) {
      glActiveTexture(GL_TEXTURE1+i);
      glBindTexture(GL_TEXTURE_2D,uv[i+(mode?2:0)]);
    }
    glDrawArrays(GL_TRIANGLE_STRIP,0,4);
    glFinish();
    double ms=std::chrono::duration<double,std::milli>(std::chrono::steady_clock::now()-start).count();
    check(glGetError()==GL_NO_ERROR,"draw");
    return ms;
  };
  for(bool stream:{false,true}) {
    std::vector<double> ms[3];
    for(int j=-6;j<20;j++) for(int k=0;k<3;k++) {
      int mode=(j+6+k)%3;
      double t=draw(mode,stream);
      if(j>=0) ms[mode].push_back(t);
    }
    for(int mode=0;mode<3;mode++) {
      auto& m=ms[mode];
      std::sort(m.begin(),m.end());
      double sum=0;
      for(auto t:m) sum+=t;
      printf("%s %s 20 trials ms mean %.3f median %.3f min %.3f max %.3f\n",
             stream?"upload+draw":"draw",mode==2?"mapped":mode?"views":"gather",sum/m.size(),(m[9]+m[10])/2,m.front(),m.back());
    }
  }
  std::vector<uint32_t> result[3];
  for(int mode=0;mode<3;mode++) {
    draw(mode,true);
    result[mode].resize(W*H);
    glReadPixels(0,0,W,H,GL_RGBA,GL_UNSIGNED_INT_2_10_10_10_REV,result[mode].data());
    check(glGetError()==GL_NO_ERROR,"10-bit readback");
  }
  int worst=0,changed=0,aboveOne=0,peak=0;
  long long sum=0;
  for(int i=0;i<W*H;i++) {
    int err=0;
    for(int shift:{0,10,20}) {
      int a=(result[0][i]>>shift)&1023,b=(result[1][i]>>shift)&1023;
      peak=std::max(peak,a);
      err=std::max(err,std::abs(a-b));
      sum+=std::abs(a-b);
    }
    worst=std::max(worst,err);
    changed+=err!=0;
    aboveOne+=err>1;
  }
  check(result[1]==result[2],"mapped transfer changed a pixel");
  check(peak>900,"nonempty baseline");
  printf("RGB 10-bit max error %d mean absolute %.6f, %d/%d pixels changed, %d above 1\n",
         worst,double(sum)/(3*W*H),changed,W*H,aboveOne);
  glBindBuffer(GL_PIXEL_UNPACK_BUFFER,pbo);
  check(glUnmapBuffer(GL_PIXEL_UNPACK_BUFFER),"unmap");
  glDeleteBuffers(1,&pbo);
  eglMakeCurrent(d,EGL_NO_SURFACE,EGL_NO_SURFACE,EGL_NO_CONTEXT);
  eglDestroyContext(d,ctx);
  eglDestroySurface(d,s);
  eglTerminate(d);
}
