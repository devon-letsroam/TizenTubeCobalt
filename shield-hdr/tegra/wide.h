// SPDX-License-Identifier: LGPL-2.1-or-later
#pragma once
#include <cstdint>
#include <cstring>
#include <vector>

// Isolate 16x16 footprints centered at (16*x,16*y). The four 8-pixel
// half-edges can run in one GPU workgroup if no narrower filter overlaps
// the tile. Keep all other bits intact for the decoder's wavefront.
struct WideFilters {
    struct Job { uint32_t xy, levels; };
    std::vector<Job> bins[5];

    static unsigned narrow(unsigned word) {
        return (word>>8) | (word>>16) | (word>>24);
    }

    // Each worker owns its columns and leaves its left boundary
    // untouched. Reserve space for 16 Y, 4 U and 4 V jobs per block,
    // including the left boundary of each block.
    int pack(uint32_t *base, int w, int h, uint32_t *jobs, int first, int end) {
        return scan<false>(base,w,h,jobs,first,end,(end-first)*((h+63)/64)*24);
    }

    // Only after all workers have joined, collect any independent
    // jobs centered on the seam. Both sides' narrow masks are intact.
    int finish(uint32_t *base, int w, int h, uint32_t *jobs, int first, int end, int count) {
        int limit=(end-first)*((h+63)/64)*24;
        if (count<0 || count>limit) return -1;
        if (first==0 || first==end) return count;
        int extra=scan<true>(base,w,h,jobs+2*count,first-1,first+1,limit-count);
        return extra<0 ? -1 : count+extra;
    }

private:
    template<bool seam>
    int scan(uint32_t *base, int w, int h, uint32_t *jobs, int first, int end, int maxJobs) {
        const int cols=(w+63)/64;
        if (w>4096 || h*3/2>8192) return 0;
        for (auto& bin : bins) bin.clear();

        // Keep the neighborhood touched by the two half-sector
        // sides of each 16x16 tile local. Drain whole adjacent tile
        // pairs to preserve one filter mode per warp across stripes.
        unsigned n=0;
        auto drain=[&](bool last) {
            for (auto& bin : bins) {
                const size_t length=last ? bin.size() : bin.size() & ~size_t(1);
                if (length+n>size_t(maxJobs)) return false;
                if (length) std::memcpy(jobs+2*n,bin.data(),length*sizeof(Job));
                n+=unsigned(length);
                if (length<bin.size()) {
                    bin.front()=bin.back();
                    bin.resize(1);
                } else bin.clear();
            }
            return true;
        };
        for (int ss=0; ss<2; ++ss) {
            const int step=1<<ss, side=64>>ss;
            const unsigned centers=ss?0x11u:0x55u;
            const int off=16+16*ss;
            for (int y=16; y+8<=(h>>ss); y+=16) {
                int cy=(y & (side-1))*step/8;
                int py=(cy+8-step)&7;
                uint32_t *sb=base+((y/side)*cols+first)*48;
                unsigned previous=0, left=0;
                for (int bx=first; bx<end; ++bx,sb+=48) {
                    uint32_t *top=cy?sb:sb-cols*48;
                    uint32_t& vu=top[off+py];
                    uint32_t& vd=sb[off+cy];
                    uint32_t& hc=sb[off+8+cy];
                    // Reject narrow vertical masks at x-8, x or x+8 and
                    // horizontal masks at y-8, y or y+8 in either half.
                    unsigned v=narrow(vu|vd);
                    unsigned a=top[off+8+py]|hc|sb[off+8+cy+step];
                    if (ss) {
                        v |= v>>1;
                        a |= top[off+8+py+1]|sb[off+8+cy+1]|sb[off+8+cy+step+1];
                    }
                    unsigned b=narrow(a);
                    unsigned conflict=v|(v<<step)|(v>>step)|b|(b<<step)|previous;
                    previous=((v|b)>>(8-step))&1u;
                    unsigned hl=(hc<<step)|left;
                    left=(hc>>(8-step))&1u;
                    unsigned set=centers & ~conflict & (vu|vd|hc|hl);
                    // In the seam pass, read the left column only for
                    // its neighboring mask and select just the boundary.
                    if (seam) set=bx==first ? 0u : set&1u;
                    else if (bx==first) set &= ~1u;
                    while (set) {
                        int c=__builtin_ctz(set);
                        set&=set-1;
                        int x=bx*side+c*(8>>ss);
                        if (x+8>(w>>ss)) break;
                        unsigned bit=1u<<c;
                        auto *prev=c?sb:sb-48;
                        auto level=[](const uint32_t *p,int r,int column) {
                            return unsigned(reinterpret_cast<const uint8_t *>(p)[r*8+column] & 63);
                        };
                        unsigned upper=(vu&bit)?level(top,py,c):0;
                        unsigned lower=(vd&bit)?level(sb,cy,c):0;
                        unsigned l=(hl&bit)?level(prev,cy,(c+8-step)&7):0;
                        unsigned r=(hc&bit)?level(sb,cy,c):0;
                        vu&=~bit;
                        vd&=~bit;
                        hc&=~bit;
                        prev[off+8+cy]&=~(1u<<((c+8-step)&7));
                        int mode=0;
                        if (!(upper|lower)) mode=1;
                        else if (l|r) {
                            if (c || !l || (!cy && !lower)) mode=2;
                            else mode=(!cy && upper)?4:3;
                        }
                        unsigned levels=upper|(lower<<8)|(l<<16)|(r<<24);
                        unsigned xy=(x-8)|((y-8+ss*h)<<12)|(mode<<25);
                        bins[mode].push_back({xy,levels});
                        if (ss) bins[mode].push_back({xy+unsigned(w/2),levels});
                    }
                }
                if (!seam && (y & (64-1))==0 && !drain(false)) return -1;
            }
        }
        if (!drain(true)) return -1;
        return int(n);
    }
};
