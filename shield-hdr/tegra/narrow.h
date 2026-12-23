// SPDX-License-Identifier: LGPL-2.1-or-later
#pragma once
#include <cstdint>
#include <cstring>
#include <vector>

// A complete 8x8 footprint at an 8-pixel edge intersection consists of
// the lower four lanes of the strip above, the upper four below, and
// the corresponding two half-strips from the left and right. It can be
// filtered independently if both central edges are 4- or 8-tap and no inner
// or long outer reaches into this footprint.
struct alignas(64) NarrowFilters {
    static constexpr int wordsPerSb=96;
    uint32_t* out=nullptr;
    std::vector<uint32_t> seams;

    template<int ss>
    void pack(uint32_t *base,int w,int h) {
        constexpr int step=1<<ss,side=64>>ss,off=16+16*ss;
        constexpr unsigned valid=ss?0x55u:0xffu;
        int cols=(w+63)>>6;
        int stride=cols*48;
        const int height=h>>ss;
        auto innerV=[](unsigned v){ return (v>>(ss?17:24))&valid; };
        auto innerH=[](const uint32_t *h){ return (h[ss]>>(ss?16:24))&valid; };
        auto outer=[](unsigned v){ return (((v>>8)|(v>>16))&~v)&valid; };
        // Per-cell (16, 8, 4) tap flags are mutually exclusive. Use
        // 011 and 101 for a covered first half of an 8 and 4 tap edge.
        // 110 and 111 mark covered second halves. Remove complete jobs.
        auto cut=[](uint32_t &mask,unsigned lo,unsigned hi){
            unsigned end=hi&~lo;
            unsigned four=(mask>>16)&end;
            mask=(mask&~((lo&hi)*0x010100u))|(lo&~hi)|(end*0x010100u)|four;
        };
        // A rolling pair of selected rows suffices. Once the current
        // row has been selected, retire the preceding row's masks.
        // The zero sentinel supplies the missing right neighbor.
        uint8_t selected[2][65]{};
        uint32_t *cursor=out;
        for(int y=8;y<=height;y+=8) {
            int cy=(y&(side-1))*step/8;
            int py=(cy+8-step)&7,ny=(cy+step)&7;
            auto *row=base+(y/side)*stride;
            unsigned leftH=0,leftV=0,left4=0;
            auto *centers=selected[(y>>3)&1],*prev=selected[((y>>3)&1)^1];
            auto *retire=base+((y-8)/side)*stride;
            // Once this cell has been selected, later columns only
            // need its saved left-edge flags. Retire while it is hot.
            auto retireCell=[&](int bx,unsigned b) {
                unsigned a=prev[bx];
                unsigned d=(a>>step)|((prev[bx+1]&1u)<<(8-step));
                if(!(a|b|d))return;
                auto *p=retire+48*bx+off+py;
                cut(*p,a,b);
                cut(p[8],a,d);
            };
            if (y<height) for(int bx=0;bx<cols;bx++) {
                auto *sb=row+48*bx;
                auto *top=retire+48*bx;
                auto *bottom=ny||y+8>=height?sb:sb+stride;
                unsigned vu=top[off+py],vd=sb[off+cy];
                auto *hc=sb+off+8+cy,*hp=top+off+8+py;
                unsigned hn=y+8<height?bottom[off+8+ny]:0;
                unsigned vi=innerV(vu|vd),vw=(vu|vd)&valid;
                unsigned conflict=leftV|(vw>>step)|((vw|vi)<<step)|vi;
                if(bx+1<cols) conflict|=((top[48+off+py]|sb[48+off+cy])&1u)<<(8-step);
                unsigned h8=outer(*hc)&~(innerH(hc)|innerH(hp)|*hp|hn);
                unsigned mask=outer(vu)&outer(vd)&~conflict&h8&((h8<<step)|leftH);
                leftV=((vw|vi)>>(8-step))&1u;
                leftH=(h8>>(8-step))&1u;
                centers[bx]=mask;
                unsigned h4=(*hc>>16)&valid;
                unsigned before=(h4<<step)|left4;
                left4=h4>>(8-step);
                retireCell(bx,mask);
                if(!mask)continue;
                unsigned v4=(vu>>16)&valid,v4b=(vd>>16)&valid;
                unsigned code=((unsigned(y)>>3)<<9)|(ss<<18)|(bx<<(3-ss));
                // Gather one tap bit from each byte. Multiplication
                // places bits 0,8,16,24 in positions 28,29,30,31.
                unsigned flags=v4|(v4b<<8)|((before&valid)<<16)|(h4<<24);
                auto edge=[&](int c) {
                    unsigned bits=(((flags>>c)&0x01010101u)*0x10204080u)>>28;
                    return code|(c>>ss)|(bits<<20);
                };
                if(mask&1u) {
                    auto xy=edge(0);
                    seams.push_back(xy);
                    if(ss)seams.push_back(xy|(1u<<19));
                    mask^=1u;
                }
                while(mask) {
                    int c=__builtin_ctz(mask);mask&=mask-1;
                    unsigned xy=edge(c);
                    *cursor++=xy;
                    if(ss)*cursor++=xy|(1u<<19);
                }
            } else for(int bx=0;bx<cols;bx++) {
                retireCell(bx,0);
            }
        }
        out=cursor;
    }
    static bool supports(int w,int h) {
        return !(w&63) && !(h&15) && ((w+63)/64)*((h+63)/64)<=2048;
    }

    template<int ss>
    void prepare(uint32_t *base,int w,int h,uint32_t* jobs) {
        out=jobs;
        seams.clear();
        pack<ss>(base,w,h);
    }

    static int finish(NarrowFilters (&parts)[2], uint32_t *jobs,int blocks) {
        // Y can emit 64 jobs per superblock. UV can emit 16 per plane.
        // Compact only the smaller UV span and keep all seam jobs last.
        uint32_t *pos=parts[0].out;
        uint32_t *source=jobs+blocks*64;
        auto count=parts[1].out-source;
        if(count) std::memmove(pos,source,count*sizeof(uint32_t));
        pos+=count;
        for(auto& part:parts) {
            if(part.seams.empty()) continue;
            std::memcpy(pos,part.seams.data(),part.seams.size()*sizeof(uint32_t));
            pos+=part.seams.size();
        }
        return int(pos-jobs);
    }
};
