#include <android/hardware_buffer.h>
#include <android/native_window_jni.h>
#include <android/sync.h>
#include <errno.h>
#include <jni.h>
#include <media/NdkImageReader.h>
#include <poll.h>
#include <stdatomic.h>
#include <stdint.h>
#include <time.h>
#include <unistd.h>

#ifdef STREAM_TEST
#define FN(name) JNICALL Java_app_hdrtube_tegra_streamtest_Network_##name
// Keep every measurement from acquisition through close. Never wrap
// or silently discard a slow frame from an earlier part of the run.
enum { LIMIT = 600 * 64 };
static int latch_us = -1;
static AImage *previous;

JNIEXPORT jint FN(paced)(JNIEnv *env, jclass type, jint lead_us) {
    (void)env;
    (void)type;
    latch_us = lead_us;
    return LIMIT;
}
#else
#define FN(name) JNICALL Java_app_hdrtube_tegra_pqtest_Check_##name
enum { LIMIT = 12000 };
#endif
enum { STRIDE = 4 };
enum { BAD_ACQUIRE = -1, TIMEOUT = -2, BAD_FENCE = -3, BAD_BUFFER = -4,
       BAD_LAYOUT = -5, BAD_TIMESTAMP = -6, OVERFLOW = -7 };

// AImageReader serializes these callbacks on its own thread. Publish each complete
// record to the instrumentation thread only after validating and returning the image.
static AImageReader *consumer;
static int width, height;
static _Atomic int count;
static jlong times[LIMIT * STRIDE];

static int64_t monotonic_ns(void) {
    struct timespec now;
    clock_gettime(CLOCK_MONOTONIC, &now);
    return (int64_t)now.tv_sec * 1000000000LL + now.tv_nsec;
}

// A merged sync file is complete only when all component fences have signaled.
// If timestamps are unavailable, the time poll returned is a conservative upper bound.
static int wait_acquire(int fd, jlong *wakeup, jlong *signal) {
    struct pollfd p = {.fd = fd, .events = POLLIN};
    int result;
    do {
        result = poll(&p, 1, 1500);
    } while (result < 0 && errno == EINTR);
    *wakeup = monotonic_ns();
    if (result != 1 || !(p.revents & POLLIN)) return TIMEOUT;
    struct sync_file_info *info = sync_file_info(fd);
    if (!info) return 0;
    int error = info->status < 0 ? BAD_FENCE : 0;
    struct sync_fence_info *fences = sync_get_fence_info(info);
    int64_t latest = 0;
    int valid = info->status > 0 && fences != NULL;
    for (uint32_t k = 0; fences && k < info->num_fences; k++) {
        int64_t t = (int64_t)fences[k].timestamp_ns;
        if (fences[k].status < 0) error = BAD_FENCE;
        if (fences[k].status <= 0 || t <= 0 || t > *wakeup || *wakeup - t > 2000000000LL)
            valid = 0;
        if (t > latest) latest = t;
    }
    if (valid) *signal = latest;
    sync_file_info_free(info);
    return error;
}

static void on_image(void *context, AImageReader *reader) {
    (void)context;
    int i = atomic_load(&count);
    if (i < 0) return;
    AImage *image = NULL;
    int fd = -1;
    media_status_t status = AImageReader_acquireNextImageAsync(reader, &image, &fd);
    if (status == AMEDIA_IMGREADER_NO_BUFFER_AVAILABLE) return;
    if (status != AMEDIA_OK || !image) {
        atomic_store(&count, BAD_ACQUIRE);
        return;
    }

    jlong acquired = monotonic_ns(), wakeup = acquired, signal = -1;
    int error = 0;
    if (fd >= 0) {
        signal = 0;
        error = wait_acquire(fd, &wakeup, &signal);
        close(fd);
    }
    int64_t stamp = 0;
    if (AImage_getTimestamp(image, &stamp) != AMEDIA_OK) error = BAD_TIMESTAMP;
    AHardwareBuffer *buffer = NULL;
    if (AImage_getHardwareBuffer(image, &buffer) != AMEDIA_OK || !buffer) {
        error = BAD_BUFFER;
    } else {
        AHardwareBuffer_Desc desc = {0};
        AHardwareBuffer_describe(buffer, &desc);
        if (desc.width != (uint32_t)width || desc.height != (uint32_t)height ||
            desc.format != AHARDWAREBUFFER_FORMAT_R10G10B10A2_UNORM)
            error = BAD_LAYOUT;
    }
#ifdef STREAM_TEST
    if (!error && latch_us >= 0) {
        // Emulate a consumer retaining one picture until the next latch.
        // Keep timestamps for acquisition and readiness before this wait.
        int64_t latch = stamp - 1000LL * latch_us;
        int64_t delay = latch - monotonic_ns();
        if (delay > 0 && delay < 120000000LL) {
            struct timespec due = {.tv_sec = latch / 1000000000LL, .tv_nsec = latch % 1000000000LL};
            while (clock_nanosleep(CLOCK_MONOTONIC, TIMER_ABSTIME, &due, NULL) == EINTR) {}
        }
        if (previous) AImage_delete(previous);
        previous = image;
    } else
#endif
    {
        AImage_delete(image);
    }
    if (i >= LIMIT) error = OVERFLOW;
    if (!error) {
        jlong *row = times + STRIDE * i;
        row[0] = stamp;
        row[1] = acquired;
        row[2] = wakeup;
        row[3] = signal;
    }
    atomic_store(&count, error ? error : i + 1);
}

JNIEXPORT jobject FN(reader)(JNIEnv *env, jclass type, jint w, jint h) {
    (void)type;
    if (consumer) return NULL;
    width = w;
    height = h;
    atomic_store(&count, 0);
    if (AImageReader_newWithUsage(w, h, AIMAGE_FORMAT_PRIVATE,
            AHARDWAREBUFFER_USAGE_GPU_SAMPLED_IMAGE, 3, &consumer) != AMEDIA_OK) return NULL;
    ANativeWindow *window = NULL;
    AImageReader_ImageListener listener = {.onImageAvailable = on_image};
    if (AImageReader_setImageListener(consumer, &listener) != AMEDIA_OK ||
        AImageReader_getWindow(consumer, &window) != AMEDIA_OK || !window) return NULL;
    return ANativeWindow_toSurface(env, window);
}

JNIEXPORT jint FN(completed)(JNIEnv *env, jclass type) {
    (void)env;
    (void)type;
    return atomic_load(&count);
}

JNIEXPORT jlongArray FN(fences)(JNIEnv *env, jclass type) {
    (void)type;
    int n = atomic_load(&count);
    if (n <= 0 || n > LIMIT) return NULL;
    jlongArray values = (*env)->NewLongArray(env, n * STRIDE);
    if (values) (*env)->SetLongArrayRegion(env, values, 0, n * STRIDE, times);
    return values;
}

JNIEXPORT void FN(dispose)(JNIEnv *env, jclass type) {
    (void)env;
    (void)type;
    if (consumer) AImageReader_delete(consumer);
    consumer = NULL;
#ifdef STREAM_TEST
    previous = NULL; // Deleting the reader also releases retained images.
#endif
}
