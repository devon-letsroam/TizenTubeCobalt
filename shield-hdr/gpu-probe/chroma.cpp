// Compare both HDRTube chroma modes on the same offscreen 10-bit target.
#include "offscreen.h"

int main() {
  constexpr int W=3840,H=2160;
  Offscreen target(W,H);
  auto& p=target.p;
  auto& uv=target.uv;
  GLuint y=target.y;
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
}
