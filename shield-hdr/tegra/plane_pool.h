// SPDX-License-Identifier: LGPL-2.1-or-later
#pragma once
#include <stdint.h>
#include <sys/mman.h>
#include "libavutil/buffer.h"

// The translator reconstructs pixels exclusively in Vulkan. FFmpeg still
// owns normal, writable video buffers for reference management. Private
// anonymous mappings preserve its initial zero fill and alignment without
// touching every page of every 4K plane. The normal frame pool reuses them.
static void tr_free_plane(void *size, uint8_t *data)
{
    munmap(data, (size_t)(uintptr_t)size);
}

static AVBufferRef *tr_zero_plane(size_t size)
{
    void *data = mmap(NULL, size, PROT_READ | PROT_WRITE,
                      MAP_ANONYMOUS | MAP_PRIVATE, -1, 0);
    if (data == MAP_FAILED)
        return av_buffer_allocz(size);
    AVBufferRef *ref = av_buffer_create(data, size, tr_free_plane, (void *)(uintptr_t)size, 0);
    if (!ref)
        munmap(data, size);
    return ref;
}
