// SPDX-License-Identifier: LGPL-2.1-or-later
// libtegravp9 is opened only for 10-bit VP9, limited-range BT.2020 PQ,
// on the arm64 Shield. No AVFrame plane is read by the presenter.
#include "runtime.h"
#include <android/log.h>
#include <android/native_window_jni.h>
#include <jni.h>
#include <algorithm>
#include <cmath>
#include <memory>
#include <new>
#include <cstring>
extern "C" {
#include <libavcodec/avcodec.h>
#include <libavutil/error.h>
}

namespace {
constexpr int ok=0,again=1,eos=2,failed=-1;
#define LOG(level,...) __android_log_print(ANDROID_LOG_##level, "ShieldHDR", __VA_ARGS__)

struct Decoder {
    AVCodecContext *codec=nullptr;
    AVPacket *packet=nullptr;
    AVFrame *frame=nullptr;
    std::shared_ptr<void> gpu;
    char error[AV_ERROR_MAX_STRING_SIZE]{};
    int result(int r) {
        if (r==AVERROR(EAGAIN)) return again;
        if (r==AVERROR_EOF) return eos;
        if (r>=0) return ok;
        av_strerror(r,error,sizeof(error));
        LOG(ERROR,"Tegra VP9 decoder %s",error);
        return failed;
    }
    bool open(int w,int h,int threads) {
        const auto *vp9=avcodec_find_decoder(AV_CODEC_ID_VP9);
        if (!vp9) return false;
        codec=avcodec_alloc_context3(vp9);
        packet=av_packet_alloc();
        frame=av_frame_alloc();
        if (!codec||!packet||!frame) return false;
        gpu=std::shared_ptr<void>(gpu_player(w,h),gpu_destroy);
        codec->opaque=gpu.get();
        codec->thread_count=std::clamp(threads,2,4);
        codec->thread_type=FF_THREAD_SLICE;
        codec->max_pixels=int64_t((w+63)&~63)*((h+63)&~63);
        codec->err_recognition=AV_EF_EXPLODE;
        if (result(avcodec_open2(codec,vp9,nullptr))!=ok ||
            codec->active_thread_type!=FF_THREAD_SLICE) return false;
        LOG(INFO,"Tegra VP9 Vulkan %dx%d with %d parser threads",w,h,codec->thread_count);
        return true;
    }
    ~Decoder() {
        av_frame_free(&frame);
        av_packet_free(&packet);
        avcodec_free_context(&codec);
    }
};
struct Picture {
    // Playback can flush or release the decoder before the render callback.
    std::shared_ptr<void> gpu;
    int index;
    ~Picture() {gpu_release(gpu.get(),index);}
};
Decoder& get(jlong p) {return *reinterpret_cast<Decoder *>(p);}
} // namespace

#define ENTRY(name) JNICALL Java_app_hdrtube_decoder_TegraVp9_##name
extern "C" {

JNIEXPORT void ENTRY(nPrepare)(JNIEnv*,jclass) {
    try {
        gpu_prepare();
    } catch (const std::exception& e) {
        LOG(WARN,"Tegra VP9 warm-up unavailable %s",e.what());
    }
}

JNIEXPORT jbyteArray ENTRY(nPrepareCached)(JNIEnv* env,jclass,jbyteArray input) {
    try {
        std::vector<uint8_t> bytes;
        const jsize size=input ? env->GetArrayLength(input) : 0;
        if (size>0 && size<=4*1024*1024) {
            bytes.resize(size);
            env->GetByteArrayRegion(input,0,size,reinterpret_cast<jbyte*>(bytes.data()));
            if (env->ExceptionCheck()) return nullptr;
        }
        gpu_prepare(&bytes);
        if (bytes.empty()) return nullptr;
        auto output=env->NewByteArray(jsize(bytes.size()));
        if (output) env->SetByteArrayRegion(output,0,jsize(bytes.size()),reinterpret_cast<const jbyte*>(bytes.data()));
        return output;
    } catch (const std::exception& e) {
        LOG(WARN,"Tegra program cache unavailable %s",e.what());
        return nullptr;
    }
}

JNIEXPORT jlong ENTRY(nOpen)(JNIEnv*,jclass,jint w,jint h,jint threads) {
    try {
        auto decoder=std::make_unique<Decoder>();
        if (!decoder->open(w,h,threads)) return 0;
        return reinterpret_cast<jlong>(decoder.release());
    } catch(const std::exception& e) {
        LOG(ERROR,"Tegra VP9 unavailable %s",e.what());
        return 0;
    }
}

JNIEXPORT jint ENTRY(nSend)(JNIEnv* env,jclass,jlong p,jobject input,jint offset,jint size,jlong pts) {
    if (!p||!input||offset<0||size<=0||size>16*1024*1024||
        int64_t(offset)+size>env->GetDirectBufferCapacity(input)) return failed;
    const auto *source=static_cast<const uint8_t *>(env->GetDirectBufferAddress(input));
    if (!source) return failed;
    Decoder& d=get(p);
    int r=av_new_packet(d.packet,size);
    if (r<0) return d.result(r);
    memcpy(d.packet->data,source+offset,size);
    d.packet->pts=pts;
    r=avcodec_send_packet(d.codec,d.packet);
    av_packet_unref(d.packet);
    return d.result(r);
}

JNIEXPORT jint ENTRY(nDrain)(JNIEnv*,jclass,jlong p) {
    if (!p) return failed;
    auto& d=get(p);
    return d.result(avcodec_send_packet(d.codec,nullptr));
}

JNIEXPORT jint ENTRY(nReceiveHeld)(JNIEnv* env,jclass,jlong p,jintArray meta,
                                    jlongArray time,jlongArray handle) {
    if (!p||!meta||!time||!handle||env->GetArrayLength(meta)<21||
        !env->GetArrayLength(time)||!env->GetArrayLength(handle)) return failed;
    auto& d=get(p);
    int r=avcodec_receive_frame(d.codec,d.frame);
    if (r<0) return d.result(r);
    auto *frame=d.frame;
    int index=gpu_take(d.gpu.get());
    if (index<0) return d.result(AVERROR_INVALIDDATA);
    if (frame->format!=AV_PIX_FMT_YUV420P10LE ||
        (frame->flags&AV_FRAME_FLAG_CORRUPT)||frame->decode_error_flags ||
        frame->color_range==AVCOL_RANGE_JPEG ||
        (frame->color_trc!=AVCOL_TRC_UNSPECIFIED && frame->color_trc!=AVCOL_TRC_SMPTE2084) ||
        (frame->color_primaries!=AVCOL_PRI_UNSPECIFIED && frame->color_primaries!=AVCOL_PRI_BT2020) ||
        (frame->colorspace!=AVCOL_SPC_UNSPECIFIED && frame->colorspace!=AVCOL_SPC_BT2020_NCL)) {
        gpu_release(d.gpu.get(),index);
        av_frame_unref(frame);
        return d.result(AVERROR_INVALIDDATA);
    }
    auto *held=new(std::nothrow) Picture{d.gpu,index};
    if (!held) {
        gpu_release(d.gpu.get(),index);
        av_frame_unref(frame);
        return d.result(AVERROR(ENOMEM));
    }
    // VP9 generally signals matrix only. The container/manifest supplied
    // PQ and mastering information, which is retained by the Kotlin caller.
    jint values[21]={frame->width,frame->height,10,frame->color_primaries,
                     frame->color_trc,frame->colorspace,0};
    jlong pts=frame->pts,ptr=reinterpret_cast<jlong>(held);
    av_frame_unref(frame);
    env->SetIntArrayRegion(meta,0,21,values);
    env->SetLongArrayRegion(time,0,1,&pts);
    env->SetLongArrayRegion(handle,0,1,&ptr);
    return ok;
}

static jint display(JNIEnv* env,void *gpu,int index,jobject surface,jfloat fps,jfloatArray meta,jlong deadlineNs,bool stageOnly=false) {
    if (!gpu||!surface||!std::isfinite(fps)) return false;
    float md[12];
    if (meta) {
        if (env->GetArrayLength(meta)!=12) return false;
        env->GetFloatArrayRegion(meta,0,12,md);
        for (float v:md) if (!std::isfinite(v)||v<0.f) return false;
    }
    ANativeWindow *win=ANativeWindow_fromSurface(env,surface);
    if (!win) return false;
    int success=0;
    try {
        if (index<0) success=gpu_open_output(gpu,win,fps,meta?md:nullptr);
        else if (stageOnly) success=gpu_stage(gpu,index,win,fps,meta?md:nullptr);
        else success=gpu_present(gpu,index,win,fps,meta?md:nullptr,deadlineNs>0?uint64_t(deadlineNs):0);
    } catch(const std::exception& e) {
        LOG(ERROR,"Tegra PQ presentation %s",e.what());
    }
    ANativeWindow_release(win);
    return success;
}

JNIEXPORT jint ENTRY(nOpenOutput)(JNIEnv* env,jclass,jlong ctx,jobject surface,jfloat fps,jfloatArray meta) {
    return ctx ? display(env,get(ctx).gpu.get(),-1,surface,fps,meta,0) : 0;
}

JNIEXPORT jint ENTRY(nPrimeOutput)(JNIEnv*,jclass,jlong p) {
    auto *held=reinterpret_cast<Picture *>(p);
    if (!held) return 0;
    try {
        return gpu_prime_output(held->gpu.get());
    } catch(const std::exception& e) {
        LOG(ERROR,"Tegra PQ clear %s",e.what());
        return 0;
    }
}

JNIEXPORT jint ENTRY(nStage)(JNIEnv* env,jclass,jlong p,jobject surface,jfloat fps,jfloatArray meta) {
    auto *held=reinterpret_cast<Picture *>(p);
    return held ? display(env,held->gpu.get(),held->index,surface,fps,meta,0,true) : 0;
}

JNIEXPORT jint ENTRY(nFinish)(JNIEnv*,jclass,jlong p,jlong deadlineNs) {
    auto *held=reinterpret_cast<Picture *>(p);
    if (!held) return 0;
    try {
        return gpu_finish(held->gpu.get(),held->index,deadlineNs);
    } catch(const std::exception& e) {
        LOG(ERROR,"Tegra PQ completion %s",e.what());
        return 0;
    }
}

JNIEXPORT jint ENTRY(nPresentAt)(JNIEnv* env,jclass,jlong p,jobject surface,jfloat fps,jfloatArray meta,
                                jlong deadlineNs) {
    auto *held=reinterpret_cast<Picture *>(p);
    return held ? display(env,held->gpu.get(),held->index,surface,fps,meta,deadlineNs) : 0;
}

JNIEXPORT jint ENTRY(nPresent)(JNIEnv* env,jclass cls,jlong p,jobject surface,jfloat fps,jfloatArray meta) {
    return Java_app_hdrtube_decoder_TegraVp9_nPresentAt(env,cls,p,surface,fps,meta,0);
}

JNIEXPORT void ENTRY(nReleaseHeld)(JNIEnv*,jclass,jlong p) {
    delete reinterpret_cast<Picture *>(p);
}
JNIEXPORT void ENTRY(nFlush)(JNIEnv*,jclass,jlong p) {
    if (!p) return;
    auto& d=get(p);
    avcodec_flush_buffers(d.codec);
    av_frame_unref(d.frame);
    gpu_flush(d.gpu.get());
}
JNIEXPORT jstring ENTRY(nLastError)(JNIEnv* env,jclass,jlong p) {
    return env->NewStringUTF(p?get(p).error:"Tegra VP9 unavailable");
}
JNIEXPORT void ENTRY(nClose)(JNIEnv*,jclass,jlong p) {
    delete reinterpret_cast<Decoder *>(p);
}
} // extern "C"
