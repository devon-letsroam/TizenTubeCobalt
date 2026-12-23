// SPDX-License-Identifier: LGPL-2.1-or-later
#pragma once
#include <array>
#include <algorithm>
#include <cstdint>
#include <cstring>
#include <vector>

// Each job owns 8 parallel lines. A strip may touch only its own
// superblock, the final 8 columns to its left, or the 8 rows above.
// Track the last pass touching each boundary and issue disjoint jobs
// together, preserving FFmpeg order only at actual intersections.
struct WaveFilters {
    static constexpr int maxPasses=256;
    std::array<int,maxPasses+1> offsets;
    struct Bin { std::vector<uint32_t> jobs[4]; };
    std::array<Bin,maxPasses> bins;
    int count=0;
    template<int ss> void emit(int rank, uint32_t coord, int i, bool rows) {
        auto &v=bins[rank].jobs[2*ss+int(rows)];
        uint32_t code=coord|(i<<12)|(ss<<15)|(uint32_t(rows)<<16);
        v.push_back(code);
        if (ss) v.push_back(code|(1u<<17));
        count=std::max(count,rank+1);
    }
    template<int ss> void plane(const uint32_t *m,int cols,int rows) {
        constexpr int step=1<<ss;
        constexpr unsigned last=1u<<(8-step);
        constexpr unsigned valid=ss?0x55u:0xffu;
        using State=std::array<uint8_t,8>;
        std::array<State,64> above{};
        for(int by=0;by<rows;++by) {
            State left{};
            for(int bx=0;bx<cols;++bx,m+=48) {
                unsigned pos=bx|(by<<6);
                State next{},bottom{},hRank{};
                unsigned hAll=0,hPrev=0,hLast=0;
                const unsigned top=(m[8]|(m[8]>>8)|(m[8]>>16))&valid;
                for(unsigned n=top;n;n&=n-1) {
                    int i=__builtin_ctz(n);
                    hRank[i]=above[bx][i];
                }
                for(int y=0;y<8;y+=step) {
                    unsigned v=m[y],h=m[y+8];
                    unsigned outV=(v|(v>>8)|(v>>16))&valid;
                    unsigned inV=(ss?v>>17:v>>24)&valid;
                    unsigned outH=(h|(h>>8)|(h>>16))&valid;
                    unsigned inH=(ss?m[y+9]>>16:h>>24)&valid;
                    unsigned here=outH|inH;
                    hAll|=here;
                    unsigned nextH=0;
                    if (y+step<8) {
                        unsigned a=m[y+step+8];
                        nextH=(a|(a>>8)|(a>>16))&valid;
                    }
                    unsigned horizontal=here|nextH;
                    if (horizontal&last) hLast|=1u<<y;
                    hPrev=here;
                    unsigned vertical=outV|inV|(outV>>step);
                    if (!vertical) continue;
                    int rank=(outV&1u)?left[y]:0;
                    emit<ss>(rank,pos,y>>ss,false);
                    for(unsigned n=horizontal&vertical;n;n&=n-1) {
                        int i=__builtin_ctz(n);
                        hRank[i]=std::max(hRank[i],uint8_t(rank+1));
                    }
                    if (vertical&last) next[y]=rank+1;
                    if (y+step==8) {
                        for(unsigned n=vertical;n;n&=n-1)
                            bottom[__builtin_ctz(n)]=rank+1;
                        if (bx && (outV&1u)) above[bx-1][8-step]=rank+1;
                    }
                }
                for(unsigned n=hAll;n;n&=n-1) {
                    int i=__builtin_ctz(n), rank=hRank[i];
                    emit<ss>(rank,pos,i>>ss,true);
                    if(hPrev&(1u<<i)) bottom[i]=rank+1;
                }
                for(unsigned n=hLast;n;n&=n-1)
                    next[__builtin_ctz(n)]=hRank[8-step]+1;
                above[bx]=bottom;
                left=next;
            }
        }
    }
    int schedule(const uint32_t *mask,int cols,int rows,uint32_t *dst) {
        if(cols>64 || 2*(cols+2*(rows-1))>maxPasses) return -1;
        count=0;
        plane<0>(mask+16,cols,rows);
        plane<1>(mask+32,cols,rows);
        offsets[0]=0;
        for(int p=0;p<count;p++) {
            int cursor=offsets[p];
            for(auto &b:bins[p].jobs) {
                if(!b.empty()) std::memcpy(dst+cursor,b.data(),4*b.size());
                cursor+=int(b.size());
                b.clear();
            }
            offsets[p+1]=cursor;
        }
        return count;
    }
};
