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
struct NarrowFilters {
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
        uint8_t selected[2][64]{};
        for(int y=8;y<=height;y+=8) {
            int cy=(y&(side-1))*step/8;
            int py=(cy+8-step)&7,ny=(cy+step)&7;
            auto *row=base+(y/side)*stride;
            unsigned leftH=0,leftV=0,left4=0;
            auto *centers=selected[(y>>3)&1],*prev=selected[((y>>3)&1)^1];
            auto *retire=base+((y-8)/side)*stride;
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
                if(!mask)continue;
                unsigned v4=(vu>>16)&valid,v4b=(vd>>16)&valid;
                unsigned code=((unsigned(y)>>3)<<9)|(ss<<18)|(bx<<(3-ss));
                auto edge=[&](int c) {
                    unsigned bits=((v4>>c)&1u)|(((v4b>>c)&1u)<<1)|
                                 (((before>>c)&1u)<<2)|(((h4>>c)&1u)<<3);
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
                    *out++=xy;
                    if(ss)*out++=xy|(1u<<19);
                }
            } else std::memset(centers,0,64);
            for(int bx=0;bx<cols;bx++) {
                unsigned a=prev[bx],b=centers[bx];
                unsigned d=(a>>step)|((bx+1<cols?prev[bx+1]&1u:0u)<<(8-step));
                if(!(a|b|d))continue;
                auto *p=retire+48*bx+off+py;
                cut(*p,a,b);
                cut(p[8],a,d);
            }
        }
    }
    int run(uint32_t *base,int w,int h,uint32_t *jobs) {
        if((w&63)||(h&15)||((w+63)/64)*((h+63)/64)>2048)return 0;
        out=jobs;
        seams.clear();
        pack<0>(base,w,h);pack<1>(base,w,h);
        if(!seams.empty())std::memcpy(out,seams.data(),seams.size()*sizeof(uint32_t));
        return int(out-jobs+seams.size());
    }
};
