// SPDX-License-Identifier: LGPL-2.1-or-later
#pragma once
#include <algorithm>
#include <array>
#include <arm_neon.h>
#include <cstdint>
#include <cstring>
#include <vector>

// Schedule 8 parallel pixel lines per job. In raster order, each job
// consumes its own 8x8 cells plus at most one cell in the preceding
// superblock. Propagate only real dependencies across shared cells.
struct WaveFilters {
    static constexpr int maxPasses=256;
    struct UV { uint32_t u,v; };
    struct Bin {
        std::vector<uint32_t> y[2];
        std::vector<UV> uv[2];
    };
    std::array<Bin,maxPasses> bins;
    std::array<int,maxPasses+1> offsets{};
    int passes=0;

    template<int ss> void emit(int pass, unsigned pos, int i, bool horizontal) {
        uint32_t code=pos | ((i>>ss)<<12) | (ss<<15) | (unsigned(horizontal)<<16);
        if (ss) bins[pass].uv[horizontal].push_back({code,code|(1u<<17)});
        else bins[pass].y[horizontal].push_back(code);
        passes=std::max(passes,pass+1);
    }

    static uint8x8_t cells(unsigned mask) {
        constexpr uint8x8_t bits={1,2,4,8,16,32,64,128};
        return vtst_u8(vdup_n_u8(mask),bits);
    }
    static uint64_t bytes(uint8x8_t v) {
        return vget_lane_u64(vreinterpret_u64_u8(v),0);
    }

    template<int ss> void plane(const uint32_t *m,int cols,int rows) {
        constexpr int step=1<<ss;
        constexpr unsigned last=1u<<(8-step);
        constexpr unsigned valid=ss?0x55u:0xffu;
        uint8x8_t above[64]{};
        const auto zero=vdup_n_u8(0);
        for(int by=0;by<rows;++by) {
            uint64_t left=0;
            for(int bx=0;bx<cols;++bx,m+=48) {
                auto a=vorrq_u32(vld1q_u32(m),vld1q_u32(m+4));
                auto b=vorrq_u32(vld1q_u32(m+8),vld1q_u32(m+12));
                if (!vmaxvq_u32(vorrq_u32(a,b))) {
                    above[bx]=zero;
                    left=0;
                    continue;
                }
                unsigned pos=bx|(by<<6);
                uint64_t next=0;
                auto bottom=zero;
                unsigned hAll=0,hBottom=0,hLast=0;
                unsigned outH=(m[8]|(m[8]>>8)|(m[8]>>16))&valid;
                auto hRank=vand_u8(cells(outH),above[bx]);
                for(int y=0;y<8;y+=step) {
                    unsigned v=m[y],h=m[y+8];
                    unsigned outV=(v|(v>>8)|(v>>16))&valid;
                    unsigned inV=(ss?v>>17:v>>24)&valid;
                    unsigned inH=(ss?m[y+9]>>16:h>>24)&valid;
                    hBottom=outH|inH;
                    hAll|=hBottom;
                    unsigned n=y+step<8?m[y+step+8]:0;
                    outH=(n|(n>>8)|(n>>16))&valid;
                    unsigned horizontal=hBottom|outH;
                    if(horizontal&last) hLast|=1u<<y;
                    unsigned vertical=outV|inV|(outV>>step);
                    if (!vertical) continue;
                    int rank=(outV&1u)?uint8_t(left>>(8*y)):0;
                    emit<ss>(rank,pos,y,false);
                    auto touch=vdup_n_u8(rank+1);
                    hRank=vmax_u8(hRank,vand_u8(touch,cells(horizontal&vertical)));
                    if (vertical&last) next |= uint64_t(rank+1)<<(8*y);
                    if (y+step==8) {
                        bottom=vand_u8(touch,cells(vertical));
                        if (bx && (outV&1u)) above[bx-1]=vset_lane_u8(rank+1,above[bx-1],8-step);
                    }
                }
                const uint64_t ranks=bytes(hRank);
                for(unsigned n=hAll;n;n&=n-1) {
                    int i=__builtin_ctz(n);
                    emit<ss>(uint8_t(ranks>>(i*8)),pos,i,true);
                }
                auto times=vadd_u8(hRank,vdup_n_u8(1));
                above[bx]=vbsl_u8(cells(hBottom),times,bottom);
                auto right=vreinterpret_u8_u64(vdup_n_u64(next));
                left=bytes(vbsl_u8(cells(hLast),vdup_lane_u8(times,8-step),right));
            }
        }
    }

    int schedule(const uint32_t *m,int cols,int rows,uint32_t *dst) {
        if(cols>64 || 2*(cols+2*(rows-1))>maxPasses) return -1;
        passes=0;
        plane<0>(m+16,cols,rows);
        plane<1>(m+32,cols,rows);
        offsets[0]=0;
        int cursor=0;
        auto append=[&](auto& b) {
            size_t size=sizeof(b[0])*b.size();
            if (size) std::memcpy(dst+cursor,b.data(),size);
            cursor+=int(size/4);
            b.clear();
        };
        for (int p=0;p<passes;p++) {
            for (auto& b:bins[p].y) append(b);
            for (auto& b:bins[p].uv) append(b);
            offsets[p+1]=cursor;
        }
        return passes;
    }
};
