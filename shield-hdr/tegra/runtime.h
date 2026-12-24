// SPDX-License-Identifier: LGPL-2.1-or-later
#pragma once
#include <stdint.h>
void *gpu_create(int width, int height, bool readback, bool decodeOnly);
void gpu_drain(void *opaque);
void gpu_destroy(void *opaque);
const uint16_t *gpu_readback(void *opaque);

#ifdef TEGRA_PLAYER
#include <android/native_window.h>
#include <vector>
// Decoder thread only. Each successful take must be matched with release,
// even when a seek or shutdown discards the picture before presentation.
void gpu_prepare(std::vector<uint8_t>* cache=nullptr);
void *gpu_player(int width,int height);
int gpu_take(void *opaque);
void gpu_flush(void *opaque);
void gpu_release(void *opaque,int index);
// Render thread only. Keep the picture alive through this call.
int gpu_open_output(void *opaque,ANativeWindow *window,float fps,const float *md);
int gpu_prime_output(void *opaque);
int gpu_stage(void *opaque,int index,ANativeWindow *window,float fps,const float *md);
int gpu_finish(void *opaque,int index,int64_t deadlineNs);
int gpu_present(void *opaque,int index,ANativeWindow *window,float fps,const float *md,
                uint64_t deadlineNs=0);
#endif
