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
    // A superblock has 8 Y, 4 U and 4 V strips per axis. Each
    // strip can produce at most two commands, one word per command.
    static constexpr int wordsPerSb=64;
    // A byte contains the local dependency rank. Tall pictures can
    // use two groups of rows, with a GPU barrier before the second.
    static constexpr int localPasses=256;
    static constexpr int maxPasses=2*localPasses;
    // An extra job only pays off across a long dependency chain.
    static constexpr int splitGap=8;
    struct UV { uint32_t u,v; };
    // Separate bin storage so Y and UV push_back operations never
    // modify a shared cache line. Merge the same order after the join.
    template<typename T> struct alignas(64) Group {
        std::vector<T> jobs[maxPasses][2];
        int passes=0, base=0;
    };
    Group<uint32_t> y;
    Group<UV> uv;
    std::array<int,maxPasses+1> offsets{};

    // Bits 18..25 suppress cells on the other side of a split. The mask
    // uses packed lane indices even for chroma, whose source bits alternate.
    template<int ss> void emit(int pass, unsigned pos, int i, bool horizontal, unsigned skip=0) {
        uint32_t code=pos | ((i>>ss)<<12) | (ss<<15) | (unsigned(horizontal)<<16) | (skip<<18);
        if (ss) {
            pass+=uv.base;
            uv.jobs[pass][horizontal].push_back({code,code|(1u<<17)});
            uv.passes=std::max(uv.passes,pass+1);
        } else {
            pass+=y.base;
            y.jobs[pass][horizontal].push_back(code);
            y.passes=std::max(y.passes,pass+1);
        }
    }

    static uint8x8_t cells(unsigned mask) {
        constexpr uint8x8_t bits={1,2,4,8,16,32,64,128};
        return vtst_u8(vdup_n_u8(mask),bits);
    }
    static uint64_t bytes(uint8x8_t v) {
        return vget_lane_u64(vreinterpret_u64_u8(v),0);
    }

    template<int ss> void band(const uint32_t *m,int cols,int firstRow,int rows) {
        constexpr int step=1<<ss;
        constexpr unsigned last=1u<<(8-step);
        constexpr unsigned valid=ss?0x55u:0xffu;
        uint8x8_t above[64]{};
        const auto zero=vdup_n_u8(0);
        for(int by=firstRow;by<rows;++by) {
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
                // The shader suppresses only the outer edge at the frame boundary.
                // Drop such jobs before constructing any dependencies.
                unsigned outH=by?(m[8]|(m[8]>>8)|(m[8]>>16))&valid:0;
                unsigned validV=bx?valid:valid&~1u;
                auto firstRank=vand_u8(cells(outH),above[bx]);
                auto bodyRank=zero;
                unsigned separate=0,other=0;
                for(int y=0;y<8;y+=step) {
                    unsigned v=m[y],h=m[y+8];
                    unsigned outV=(v|(v>>8)|(v>>16))&validV;
                    unsigned inV=(ss?v>>17:v>>24)&valid;
                    unsigned inH=(ss?m[y+9]>>16:h>>24)&valid;
                    hBottom=outH|inH;
                    hAll|=hBottom;
                    unsigned n=y+step<8?m[y+step+8]:0;
                    outH=(n|(n>>8)|(n>>16))&valid;
                    unsigned horizontal=hBottom|outH;
                    // An outer edge in cell 1 reads back into cell 0.
                    // It overlaps if either edge is wide (low byte),
                    // or if cell 0 has its own inner edge.
                    if (!y) separate=hBottom&~(outH&((h&~((h>>8)|(h>>16)))|(n&~((n>>8)|(n>>16)))|inH));
                    else other|=hBottom;
                    if(horizontal&last) hLast|=1u<<y;
                    unsigned vertical=outV|inV|(outV>>step);
                    if (!vertical) continue;
                    int rank=(outV&1u)?uint8_t(left>>(8*y)):0;
                    auto touch=vdup_n_u8(rank+1);
                    // Only the first cell can depend on the left
                    // superblock. Find the earliest disjoint boundary.
                    // If none exists, prefix is all ones.
                    unsigned wide=v&~((v>>8)|(v>>16))&validV;
                    unsigned cut=valid & ~1u & ~(outV&(wide|((wide|inV)<<step)));
                    unsigned prefix=(cut&-cut)-1u;
                    int lastRank=rank;
                    if (rank>=splitGap && ((outV|inV)&~prefix)) {
                        int first=__builtin_ctz(cut);
                        unsigned mask=(1u<<(first>>ss))-1;
                        emit<ss>(rank,pos,y,false,255u^mask);
                        emit<ss>(0,pos,y,false,mask);
                        touch=vbsl_u8(cells(prefix),touch,vdup_n_u8(1));
                        lastRank=0;
                    } else {
                        emit<ss>(rank,pos,y,false);
                    }
                    // The next outer edge can also use the first
                    // cell, even if the horizontal strip can split.
                    if (!y) {
                        firstRank=vmax_u8(firstRank,vand_u8(touch,cells(hBottom&vertical)));
                        bodyRank=vand_u8(touch,cells(outH&vertical));
                    } else {
                        bodyRank=vmax_u8(bodyRank,vand_u8(touch,cells(horizontal&vertical)));
                    }
                    if (vertical&last) next |= uint64_t(lastRank+1)<<(8*y);
                    if (y+step==8) {
                        bottom=vand_u8(touch,cells(vertical));
                        if (bx && (outV&1u)) above[bx-1]=vset_lane_u8(rank+1,above[bx-1],8-step);
                    }
                }
                // Split off the first horizontal edge only when it has a
                // disjoint footprint and can unblock the remaining rows.
                auto gap=vcge_u8(vqsub_u8(firstRank,bodyRank),vdup_n_u8(splitGap));
                auto cutMask=vand_u8(cells(separate&other),gap);
                auto all=vmax_u8(firstRank,bodyRank);
                auto hRank=vbsl_u8(cutMask,bodyRank,all);
                uint64_t ranks=bytes(hRank),initial=bytes(firstRank),split=bytes(cutMask);
                for(unsigned n=hAll;n;n&=n-1) {
                    int i=__builtin_ctz(n);
                    if (uint8_t(split>>(i*8))) {
                        emit<ss>(uint8_t(initial>>(i*8)),pos,i,true,254u);
                        emit<ss>(uint8_t(ranks>>(i*8)),pos,i,true,1u);
                    } else {
                        emit<ss>(uint8_t(ranks>>(i*8)),pos,i,true);
                    }
                }
                auto times=vadd_u8(hRank,vdup_n_u8(1));
                above[bx]=vbsl_u8(cells(hBottom),times,bottom);
                auto right=vreinterpret_u8_u64(vdup_n_u64(next));
                // A split prefix only touches row zero and the previous
                // superblock row. Other rows depend on the body alone.
                auto endTimes=vdup_lane_u8(times,8-step);
                endTimes=vset_lane_u8(vget_lane_u8(all,8-step)+1,endTimes,0);
                left=bytes(vbsl_u8(cells(hLast),endTimes,right));
            }
        }
    }

    template<int ss> void plane(const uint32_t *m,int cols,int rows) {
        int& base=ss?uv.base:y.base;
        base=0;
        if (2*(cols+2*(rows-1))<=localPasses) {
            band<ss>(m,cols,0,rows);
            return;
        }
        // Keep absolute block indices. The first horizontal edge of
        // the second band must still filter the previous band's pixels.
        int first=rows/2;
        band<ss>(m,cols,0,first);
        base=ss?uv.passes:y.passes;
        band<ss>(m+first*cols*48,cols,first,rows);
    }

    static bool supports(int cols,int rows) {
        return cols<=64 && rows<=64 && 2*(cols+2*((rows+1)/2-1))<=localPasses;
    }

    int finish(uint32_t *dst) {
        int passes=std::max(y.passes,uv.passes);
        y.passes=uv.passes=0;
        offsets[0]=0;
        int cursor=0;
        auto append=[&](auto& b) {
            size_t size=sizeof(b[0])*b.size();
            if (size) std::memcpy(dst+cursor,b.data(),size);
            cursor+=int(size/4);
            b.clear();
        };
        for (int p=0;p<passes;p++) {
            for (auto& b:y.jobs[p]) append(b);
            for (auto& b:uv.jobs[p]) append(b);
            offsets[p+1]=cursor;
        }
        return passes;
    }
};
