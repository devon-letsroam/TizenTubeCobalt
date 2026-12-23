// Repeat the identical mapped.cpp workload with CPU-cached Android hardware buffers.
#define TEST_AHB
#include <android/hardware_buffer.h>
#include <EGL/egl.h>
#include <EGL/eglext.h>
#include "mapped.cpp"
