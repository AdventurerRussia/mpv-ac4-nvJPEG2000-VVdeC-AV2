/*
 * JPEG 2000 decoder using NVIDIA nvJPEG2000 GPU library (dynamic loading)
 *
 * Copyright (c) 2024-2026 mpv AC-4 Edition contributors
 *
 * This file is part of FFmpeg.
 *
 * FFmpeg is free software; you can redistribute it and/or
 * modify it under the terms of the GNU Lesser General Public
 * License as published by the Free Software Foundation; either
 * version 2.1 of the License, or (at your option) any later version.
 *
 * FFmpeg is distributed in the hope that it will be useful,
 * but WITHOUT ANY WARRANTY; without even the implied warranty of
 * MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the GNU
 * Lesser General Public License for more details.
 *
 * You should have received a copy of the GNU Lesser General Public
 * License along with FFmpeg; if not, write to the Free Software
 * Foundation, Inc., 51 Franklin Street, Fifth Floor, Boston, MA 02110-1301 USA
 */

#include "config.h"
#include "libavutil/common.h"
#include "libavutil/imgutils.h"
#include "libavutil/intreadwrite.h"
#include "libavutil/mem.h"
#include "libavutil/opt.h"
#include "libavutil/pixdesc.h"
#include "libavutil/thread.h"
#include "libavutil/hwcontext.h"
#if CONFIG_CUDA
#include "libavutil/hwcontext_cuda.h"
#endif
#include "avcodec.h"
#include "codec_internal.h"
#include "hwconfig.h"
#include "decode.h"
#include "thread.h"
#include "nvjpeg2k_pack.h"

#include <inttypes.h>
#include <stdatomic.h>

enum NVJPEG2KYuvHint {
    NVJPEG2K_YUV_HINT_AUTO = 0,
    NVJPEG2K_YUV_HINT_CONTAINER,
    NVJPEG2K_YUV_HINT_RGB,
};

#ifdef _WIN32

#include <windows.h>
#include <wchar.h>
#include "nvjpeg2k_loader.h"

#ifndef LOAD_LIBRARY_SEARCH_SYSTEM32
#define LOAD_LIBRARY_SEARCH_SYSTEM32 0x00000800
#endif
#ifndef LOAD_LIBRARY_SEARCH_DLL_LOAD_DIR
#define LOAD_LIBRARY_SEARCH_DLL_LOAD_DIR 0x00000100
#endif
#ifndef GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS
#define GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS 0x00000004
#endif
#ifndef GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT
#define GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT 0x00000002
#endif

#define MAX_COMPONENTS 4

enum NVColor {
    NVCOL_UNKNOWN = 0,
    NVCOL_RGB,
    NVCOL_YUV,
    NVCOL_XYZ,
};

typedef struct NVJPEG2KStreamSignature {
    uint32_t width;
    uint32_t height;
    uint32_t ncomp;
    uint16_t rsiz;
    uint8_t  precision[MAX_COMPONENTS];
    uint8_t  sgn[MAX_COMPONENTS];
    uint8_t  sub_x[MAX_COMPONENTS];
    uint8_t  sub_y[MAX_COMPONENTS];
    uint8_t  bad_off;
    uint8_t  bad_jp2;
    uint8_t  has_nlt3;
    uint8_t  nlt_type_mask;
    uint8_t  valid;
} NVJPEG2KStreamSignature;

#define NVJPEG2K_ALLOC_CACHE_SLOTS 64
#define NVJPEG2K_PINNED_FRAME_POOL_SLOTS 32
#define NVJPEG2K_PINNED_FRAME_POOL_MAX_BYTES (256u * 1024u * 1024u)

typedef struct NVJPEG2KPinnedFramePool {
    AVMutex           mutex;
    void             *slots[NVJPEG2K_PINNED_FRAME_POOL_SLOTS];
    size_t            slot_sizes[NVJPEG2K_PINNED_FRAME_POOL_SLOTS];
    int               count;
    size_t            total_bytes;
    int               closed;
    int               retain_on_error;
    int               owns_primary_ctx;
    CUdevice          cuda_dev;
    HMODULE           nvcuda_dll;
    AVBufferRef      *hw_device_ref;
    PFN_cuMemFreeHost mem_free_host;
    PFN_cuDevicePrimaryCtxRelease primary_ctx_release;
} NVJPEG2KPinnedFramePool;

typedef struct NVJPEG2KPinnedFrameLease {
    AVBufferRef *pool_ref;
    size_t       size;
} NVJPEG2KPinnedFrameLease;

typedef struct NVJPEG2KThreadState {
    /* State that affects future frames must survive per-worker context copies. */
    AVMutex mutex;
    NVJPEG2KStreamSignature unsupported_sig;
    int has_unsupported_sig;
    int force_sw;
    atomic_uint decode_gate;
    /* Once CUDA frame output allocation fails, keep frame threads on
     * system-memory output until a decoder flush allows another attempt. */
    atomic_int system_memory_output;
    /* Shared zero-copy pinned output pool for system-memory frames. */
    AVBufferRef *pinned_frame_pool_ref;
} NVJPEG2KThreadState;

#define NVJPEG2K_DECODE_GATE_CLOSED (1u << 31)

typedef struct NVJPEG2KCachedBlock {
    void  *ptr;
    size_t size;
} NVJPEG2KCachedBlock;

typedef struct NVJPEG2KContext {
    AVClass              *av_class;
    int                   gpu_device;

    HMODULE               nvjpeg2k_dll;
    HMODULE               nvcuda_dll;
    NVJPEG2KFunctions     fn;

    CUdevice              cuda_dev;
    CUcontext             cuda_ctx;
    CUstream              cuda_stream;
    CUevent               sync_event;
    int                   owns_cuda_ctx;
    int                   hw_mode;
    int                   hw_pool_size;
    int                   jp2_yuv_hint;
    AVBufferRef           *hw_frames_ref;
    AVBufferRef           *ext_hw_device_ref;
    AVBufferRef           *thread_state_ref;
    enum AVPixelFormat     hw_sw_format;
    enum AVPixelFormat     neg_sw_pix_fmt;
    enum AVPixelFormat     neg_selected;
    uint32_t               neg_width;
    uint32_t               neg_height;
    int                    neg_valid;
    void                  *pack_module;
    void                  *shift_kernel;
    int                    pack_module_failed;
    void                  *xyz12_pack_module;
    void                  *xyz12_pack_kernel;
    int                    xyz12_pack_module_failed;
    void                  *ya_pack_module;
    void                  *ya_pack_kernel;
    int                    ya_pack_module_failed;

    /* Decoder-owned transfer counters, useful for proving the selected path. */
    uint64_t              dtoh_calls;
    uint64_t              dtoh_bytes;
    uint64_t              pack_calls;
    uint64_t              pack_bytes;
    uint64_t              sysmem_zc_planar_frames;

    nvjpeg2kHandle_t      handle;
    nvjpeg2kDecodeState_t decode_state;
    nvjpeg2kStream_t      jpeg_stream;

    CUdeviceptr           dev_buf[MAX_COMPONENTS];
    size_t                dev_buf_size[MAX_COMPONENTS];
    size_t                dev_pitch[MAX_COMPONENTS];
    size_t                dev_buf_h[MAX_COMPONENTS];
    void                 *host_buf[MAX_COMPONENTS];
    size_t                host_buf_size[MAX_COMPONENTS];
    CUdeviceptr           sysmem_packed_dev;
    size_t                sysmem_packed_pitch;
    size_t                sysmem_packed_size;
    void                 *sysmem_packed_host;
    size_t                sysmem_packed_host_size;

    NVJPEG2KCachedBlock   dev_cache[NVJPEG2K_ALLOC_CACHE_SLOTS];
    int                   dev_cache_count;
    NVJPEG2KCachedBlock   dev_failed[NVJPEG2K_ALLOC_CACHE_SLOTS];
    int                   dev_failed_count;
    NVJPEG2KCachedBlock   pinned_cache[NVJPEG2K_ALLOC_CACHE_SLOTS];
    int                   pinned_cache_count;
    NVJPEG2KCachedBlock   pinned_failed[NVJPEG2K_ALLOC_CACHE_SLOTS];
    int                   pinned_failed_count;

    AVCodecContext       *sw;
    int                   setup_finished;
    int                   late_fallback_frame;
    enum AVPixelFormat    late_pix_fmt;
    int                   late_width;
    int                   late_height;
    int                   late_profile;
    int                   late_bits_per_raw_sample;

    /* NVAPI DRS Power Management Mode state */
    int                   nvapi_pstate_mode;    /* 0=Auto, 1=MaxPerf, -1=disabled */
    int                   nvapi_applied;        /* 1 if we changed DRS setting */
    uint32_t              nvapi_prev_mode;      /* previous DRS setting (for nvapi_restore) */
    int                   nvapi_restore;        /* 1 = restore previous mode on close */
    int                   nvapi_prev_exists;    /* setting was present before we changed it */
} NVJPEG2KContext;


static enum AVPixelFormat nvjpeg2k_hw_sw_format(enum AVPixelFormat pix_fmt, int prec)
{
    /* The output must have the same bytes per sample as nvJPEG2000. For
     * intermediate precision the CUDA kernel aligns samples in-place. */
    switch (pix_fmt) {
    case AV_PIX_FMT_GBRP:
    case AV_PIX_FMT_GBRAP:
    case AV_PIX_FMT_GRAY8:
    case AV_PIX_FMT_YUV420P:
    case AV_PIX_FMT_YUV422P:
    case AV_PIX_FMT_YUV444P:
    case AV_PIX_FMT_YUV440P:
    case AV_PIX_FMT_YUVA420P:
    case AV_PIX_FMT_YUVA422P:
    case AV_PIX_FMT_YUVA444P:
        return prec > 0 && prec <= 8 ? pix_fmt : AV_PIX_FMT_NONE;
    case AV_PIX_FMT_GBRP10LE:
    case AV_PIX_FMT_GBRAP10LE:
    case AV_PIX_FMT_GRAY10LE:
    case AV_PIX_FMT_YUV420P10LE:
    case AV_PIX_FMT_YUV422P10LE:
    case AV_PIX_FMT_YUV444P10LE:
    case AV_PIX_FMT_YUV440P10LE:
    case AV_PIX_FMT_YUVA420P10LE:
    case AV_PIX_FMT_YUVA422P10LE:
    case AV_PIX_FMT_YUVA444P10LE:
        return prec > 8 && prec <= 10 ? pix_fmt : AV_PIX_FMT_NONE;
    case AV_PIX_FMT_GBRP12LE:
    case AV_PIX_FMT_GBRAP12LE:
    case AV_PIX_FMT_GRAY12LE:
    case AV_PIX_FMT_YUV420P12LE:
    case AV_PIX_FMT_YUV422P12LE:
    case AV_PIX_FMT_YUV444P12LE:
    case AV_PIX_FMT_YUV440P12LE:
    case AV_PIX_FMT_YUVA422P12LE:
    case AV_PIX_FMT_YUVA444P12LE:
        return prec > 8 && prec <= 12 ? pix_fmt : AV_PIX_FMT_NONE;
    case AV_PIX_FMT_XYZ12LE:
        return prec == 12 ? pix_fmt : AV_PIX_FMT_NONE;
    case AV_PIX_FMT_YA8:
        return prec > 0 && prec <= 8 ? pix_fmt : AV_PIX_FMT_NONE;
    case AV_PIX_FMT_YA16LE:
        return prec > 8 && prec <= 16 ? pix_fmt : AV_PIX_FMT_NONE;
    case AV_PIX_FMT_GBRP16LE:
    case AV_PIX_FMT_GBRAP16LE:
    case AV_PIX_FMT_GRAY16LE:
    case AV_PIX_FMT_YUV420P16LE:
    case AV_PIX_FMT_YUV422P16LE:
    case AV_PIX_FMT_YUV444P16LE:
    case AV_PIX_FMT_YUVA420P16LE:
    case AV_PIX_FMT_YUVA422P16LE:
    case AV_PIX_FMT_YUVA444P16LE:
        return prec > 8 && prec <= 16 ? pix_fmt : AV_PIX_FMT_NONE;
    default:
        return AV_PIX_FMT_NONE;
    }
}

/* A portable PTX kernel for the same sample conversion performed by pack_plane.
 * Rows are addressed using the hardware frame pitch and only active samples
 * are touched. nvJPEG2000 writes the unshifted samples on the same stream. */
static const char nvjpeg2k_shift_ptx[] =
    ".version 6.0\n.target sm_52\n.address_size 64\n"
    ".visible .entry shift_plane(.param .u64 base, .param .u64 pitch, "
    ".param .u32 width, .param .u32 height, .param .u32 bytes, "
    ".param .u32 mask, .param .u32 shift, .param .u32 full_max) {\n"
    ".reg .pred %p<4>; .reg .b32 %r<16>; .reg .b64 %rd<8>;\n"
    "ld.param.u64 %rd0,[base]; ld.param.u64 %rd1,[pitch];\n"
    "ld.param.u32 %r0,[width]; ld.param.u32 %r1,[height];\n"
    "ld.param.u32 %r2,[bytes]; ld.param.u32 %r3,[mask]; ld.param.u32 %r4,[shift];\n"
    "ld.param.u32 %r12,[full_max];\n"
    "mov.u32 %r5,%ctaid.x; mov.u32 %r6,%ntid.x; mov.u32 %r7,%tid.x;\n"
    "mad.lo.u32 %r8,%r5,%r6,%r7; mov.u32 %r5,%ctaid.y;\n"
    "mov.u32 %r6,%ntid.y; mov.u32 %r7,%tid.y; mad.lo.u32 %r5,%r5,%r6,%r7;\n"
    "setp.ge.u32 %p0,%r8,%r0; setp.ge.u32 %p1,%r5,%r1; or.pred %p0,%p0,%p1;\n"
    "@%p0 bra DONE; cvt.u64.u32 %rd2,%r5; mul.lo.u64 %rd2,%rd2,%rd1;\n"
    "mul.wide.u32 %rd3,%r8,%r2; add.u64 %rd4,%rd0,%rd2; add.u64 %rd4,%rd4,%rd3;\n"
    "setp.eq.u32 %p2,%r2,1; @%p2 ld.global.u8 %r9,[%rd4];\n"
    "@!%p2 ld.global.u16 %r9,[%rd4]; and.b32 %r9,%r9,%r3;\n"
    "setp.eq.u32 %p3,%r12,0; @%p3 bra SHIFT;\n"
    "mul.lo.u32 %r9,%r9,%r12; shr.u32 %r10,%r3,1; add.u32 %r9,%r9,%r10;\n"
    "div.u32 %r9,%r9,%r3; bra STORE;\n"
    "SHIFT: shl.b32 %r9,%r9,%r4; STORE:\n"
    "@%p2 st.global.u8 [%rd4],%r9; @!%p2 st.global.u16 [%rd4],%r9;\n"
    "DONE: ret; }\n";

static int prepare_shift_kernel(AVCodecContext *avctx, NVJPEG2KContext *ctx)
{
    if (ctx->shift_kernel)
        return 1;
    if (ctx->pack_module_failed || !ctx->fn.ModuleLoadData ||
        !ctx->fn.ModuleGetFunction || !ctx->fn.ModuleUnload || !ctx->fn.LaunchKernel)
        return 0;
    if (ctx->fn.ModuleLoadData(&ctx->pack_module, nvjpeg2k_shift_ptx) == CUDA_SUCCESS &&
        ctx->fn.ModuleGetFunction(&ctx->shift_kernel, ctx->pack_module, "shift_plane") == CUDA_SUCCESS)
        return 1;
    if (ctx->pack_module)
        ctx->fn.ModuleUnload(ctx->pack_module);
    ctx->pack_module = NULL;
    ctx->shift_kernel = NULL;
    ctx->pack_module_failed = 1;
    av_log(avctx, AV_LOG_WARNING, "nvjpeg2k: CUDA sample alignment unavailable, using system-memory packing\n");
    return 0;
}

/* XYZ12 is a packed, single-plane output. Decode its three components into
 * temporary device planes, then interleave and align them into the CUDA frame.
 * Each thread processes 4 horizontal pixels using 64-bit coalesced loads/stores. */
static const char nvjpeg2k_xyz12_ptx[] =
    ".version 6.0\n.target sm_52\n.address_size 64\n"
    ".visible .entry pack_xyz12(.param .u64 dst, .param .u64 dst_pitch, "
    ".param .u64 src_x, .param .u64 pitch_x, .param .u64 src_y, "
    ".param .u64 pitch_y, .param .u64 src_z, .param .u64 pitch_z, "
    ".param .u32 width, .param .u32 height) {\n"
    ".reg .pred %p<4>; .reg .b32 %r<16>; .reg .b64 %rd<36>;\n"
    "ld.param.u64 %rd0,[dst]; ld.param.u64 %rd1,[dst_pitch];\n"
    "ld.param.u64 %rd2,[src_x]; ld.param.u64 %rd3,[pitch_x];\n"
    "ld.param.u64 %rd4,[src_y]; ld.param.u64 %rd5,[pitch_y];\n"
    "ld.param.u64 %rd6,[src_z]; ld.param.u64 %rd7,[pitch_z];\n"
    "ld.param.u32 %r0,[width]; ld.param.u32 %r1,[height];\n"
    "mov.u32 %r2,%ctaid.x; mov.u32 %r3,%ntid.x; mov.u32 %r4,%tid.x;\n"
    "mad.lo.u32 %r5,%r2,%r3,%r4; shl.b32 %r5,%r5,2;\n"
    "mov.u32 %r2,%ctaid.y; mov.u32 %r3,%ntid.y; mov.u32 %r4,%tid.y;\n"
    "mad.lo.u32 %r6,%r2,%r3,%r4;\n"
    "setp.ge.u32 %p0,%r5,%r0; setp.ge.u32 %p1,%r6,%r1; or.pred %p0,%p0,%p1;\n"
    "@%p0 bra DONE;\n"
    "cvt.u64.u32 %rd8,%r6; mul.lo.u64 %rd9,%rd8,%rd1;\n"
    "mul.wide.u32 %rd10,%r5,6; add.u64 %rd11,%rd0,%rd9; add.u64 %rd11,%rd11,%rd10;\n"
    "mul.wide.u32 %rd12,%r5,2;\n"
    "mul.lo.u64 %rd13,%rd8,%rd3; add.u64 %rd13,%rd2,%rd13; add.u64 %rd13,%rd13,%rd12;\n"
    "mul.lo.u64 %rd14,%rd8,%rd5; add.u64 %rd14,%rd4,%rd14; add.u64 %rd14,%rd14,%rd12;\n"
    "mul.lo.u64 %rd15,%rd8,%rd7; add.u64 %rd15,%rd6,%rd15; add.u64 %rd15,%rd15,%rd12;\n"
    "add.u32 %r7,%r5,3; setp.ge.u32 %p2,%r7,%r0; @%p2 bra TAIL;\n"
    "ld.global.u64 %rd16,[%rd13]; ld.global.u64 %rd17,[%rd14]; ld.global.u64 %rd18,[%rd15];\n"
    "and.b64 %rd16,%rd16,0x0fff0fff0fff0fff; shl.b64 %rd16,%rd16,4;\n"
    "and.b64 %rd17,%rd17,0x0fff0fff0fff0fff; shl.b64 %rd17,%rd17,4;\n"
    "and.b64 %rd18,%rd18,0x0fff0fff0fff0fff; shl.b64 %rd18,%rd18,4;\n"
    /* q0 = x0 | (y0<<16) | (z0<<32) | (x1<<48) */
    "and.b64 %rd19,%rd16,0xffff;\n"
    "and.b64 %rd20,%rd17,0xffff; shl.b64 %rd20,%rd20,16; or.b64 %rd19,%rd19,%rd20;\n"
    "and.b64 %rd20,%rd18,0xffff; shl.b64 %rd20,%rd20,32; or.b64 %rd19,%rd19,%rd20;\n"
    "and.b64 %rd20,%rd16,0xffff0000; shl.b64 %rd20,%rd20,32; or.b64 %rd19,%rd19,%rd20;\n"
    /* q1 = y1 | (z1<<16) | (x2<<32) | (y2<<48) */
    "shr.u64 %rd21,%rd17,16; and.b64 %rd21,%rd21,0xffff;\n"
    "and.b64 %rd20,%rd18,0xffff0000; or.b64 %rd21,%rd21,%rd20;\n"
    "and.b64 %rd20,%rd16,0xffff00000000; or.b64 %rd21,%rd21,%rd20;\n"
    "and.b64 %rd20,%rd17,0xffff00000000; shl.b64 %rd20,%rd20,16; or.b64 %rd21,%rd21,%rd20;\n"
    /* q2 = z2 | (x3<<16) | (y3<<32) | (z3<<48) */
    "shr.u64 %rd22,%rd18,32; and.b64 %rd22,%rd22,0xffff;\n"
    "shr.u64 %rd20,%rd16,48; shl.b64 %rd20,%rd20,16; or.b64 %rd22,%rd22,%rd20;\n"
    "shr.u64 %rd20,%rd17,48; shl.b64 %rd20,%rd20,32; or.b64 %rd22,%rd22,%rd20;\n"
    "and.b64 %rd20,%rd18,0xffff000000000000; or.b64 %rd22,%rd22,%rd20;\n"
    "st.global.u64 [%rd11],%rd19; st.global.u64 [%rd11+8],%rd21; st.global.u64 [%rd11+16],%rd22;\n"
    "bra DONE;\n"
    "TAIL:\n"
    "LOOP: ld.global.u16 %r9,[%rd13]; ld.global.u16 %r10,[%rd14]; ld.global.u16 %r11,[%rd15];\n"
    "and.b32 %r9,%r9,4095; shl.b32 %r9,%r9,4;\n"
    "and.b32 %r10,%r10,4095; shl.b32 %r10,%r10,4;\n"
    "and.b32 %r11,%r11,4095; shl.b32 %r11,%r11,4;\n"
    "st.global.u16 [%rd11],%r9; st.global.u16 [%rd11+2],%r10; st.global.u16 [%rd11+4],%r11;\n"
    "add.u32 %r5,%r5,1; add.u64 %rd11,%rd11,6;\n"
    "add.u64 %rd13,%rd13,2; add.u64 %rd14,%rd14,2; add.u64 %rd15,%rd15,2;\n"
    "setp.lt.u32 %p3,%r5,%r0; @%p3 bra LOOP;\n"
    "DONE: ret; }\n";

static int prepare_xyz12_pack_kernel(AVCodecContext *avctx, NVJPEG2KContext *ctx)
{
    if (ctx->xyz12_pack_kernel)
        return 1;
    if (ctx->xyz12_pack_module_failed || !ctx->fn.ModuleLoadData ||
        !ctx->fn.ModuleGetFunction || !ctx->fn.ModuleUnload || !ctx->fn.LaunchKernel)
        return 0;
    if (ctx->fn.ModuleLoadData(&ctx->xyz12_pack_module, nvjpeg2k_xyz12_ptx) == CUDA_SUCCESS &&
        ctx->fn.ModuleGetFunction(&ctx->xyz12_pack_kernel, ctx->xyz12_pack_module,
                                  "pack_xyz12") == CUDA_SUCCESS)
        return 1;
    if (ctx->xyz12_pack_module)
        ctx->fn.ModuleUnload(ctx->xyz12_pack_module);
    ctx->xyz12_pack_module = NULL;
    ctx->xyz12_pack_kernel = NULL;
    ctx->xyz12_pack_module_failed = 1;
    av_log(avctx, AV_LOG_WARNING,
           "nvjpeg2k: CUDA XYZ12 packing unavailable, using system-memory output\n");
    return 0;
}

static int pack_xyz12_cuda_buf(AVCodecContext *avctx, NVJPEG2KContext *ctx,
                               CUdeviceptr dst, uint64_t dst_pitch,
                               uint32_t width, uint32_t height)
{
    CUdeviceptr src_x = ctx->dev_buf[0];
    CUdeviceptr src_y = ctx->dev_buf[1];
    CUdeviceptr src_z = ctx->dev_buf[2];
    uint64_t pitch_x = (uint64_t)ctx->dev_pitch[0];
    uint64_t pitch_y = (uint64_t)ctx->dev_pitch[1];
    uint64_t pitch_z = (uint64_t)ctx->dev_pitch[2];
    void *params[] = { &dst, &dst_pitch, &src_x, &pitch_x, &src_y, &pitch_y,
                       &src_z, &pitch_z, &width, &height };
    CUresult cr;

    if (!dst || !src_x || !src_y || !src_z || dst_pitch < (uint64_t)width * 6 ||
        !ctx->xyz12_pack_kernel)
        return AVERROR_INVALIDDATA;

    cr = ctx->fn.LaunchKernel(ctx->xyz12_pack_kernel,
                              (width + 127) / 128, (height + 7) / 8, 1,
                              32, 8, 1, 0, ctx->cuda_stream, params, NULL);
    if (cr != CUDA_SUCCESS) {
        av_log(avctx, AV_LOG_ERROR,
               "nvjpeg2k: CUDA XYZ12 packing failed (%d)\n", (int)cr);
        return AVERROR_EXTERNAL;
    }
    return 0;
}

static int pack_xyz12_cuda(AVCodecContext *avctx, NVJPEG2KContext *ctx,
                           AVFrame *frame, uint32_t width, uint32_t height)
{
    return pack_xyz12_cuda_buf(avctx, ctx,
                               (CUdeviceptr)(uintptr_t)frame->data[0],
                               (uint64_t)frame->linesize[0], width, height);
}

/* YA is stored as two component buffers by nvJPEG2000 but FFmpeg's YA
 * formats interleave luminance and alpha into one CUDA image plane. */
static const char nvjpeg2k_ya_ptx[] =
    ".version 6.0\n.target sm_52\n.address_size 64\n"
    ".visible .entry pack_ya(.param .u64 dst, .param .u64 dst_pitch, "
    ".param .u64 src_y, .param .u64 pitch_y, .param .u64 src_a, "
    ".param .u64 pitch_a, .param .u32 width, .param .u32 height, "
    ".param .u32 bpp) {\n"
    ".reg .pred %p<4>; .reg .b32 %r<16>; .reg .b64 %rd<20>;\n"
    "ld.param.u64 %rd0,[dst]; ld.param.u64 %rd1,[dst_pitch];\n"
    "ld.param.u64 %rd2,[src_y]; ld.param.u64 %rd3,[pitch_y];\n"
    "ld.param.u64 %rd4,[src_a]; ld.param.u64 %rd5,[pitch_a];\n"
    "ld.param.u32 %r0,[width]; ld.param.u32 %r1,[height];\n"
    "ld.param.u32 %r2,[bpp];\n"
    "mov.u32 %r3,%ctaid.x; mov.u32 %r4,%ntid.x; mov.u32 %r5,%tid.x;\n"
    "mad.lo.u32 %r6,%r3,%r4,%r5; mov.u32 %r7,%ctaid.y;\n"
    "mov.u32 %r8,%ntid.y; mov.u32 %r9,%tid.y;\n"
    "mad.lo.u32 %r10,%r7,%r8,%r9;\n"
    "setp.ge.u32 %p0,%r6,%r0; setp.ge.u32 %p1,%r10,%r1;\n"
    "or.pred %p0,%p0,%p1; @%p0 bra DONE;\n"
    "setp.eq.u32 %p2,%r2,1; @%p2 bra BYTE;\n"
    "cvt.u64.u32 %rd6,%r10; mul.lo.u64 %rd7,%rd6,%rd1;\n"
    "mul.wide.u32 %rd8,%r6,4; add.u64 %rd7,%rd0,%rd7;\n"
    "add.u64 %rd7,%rd7,%rd8; mul.lo.u64 %rd9,%rd6,%rd3;\n"
    "mul.wide.u32 %rd10,%r6,2; add.u64 %rd9,%rd2,%rd9;\n"
    "add.u64 %rd9,%rd9,%rd10; ld.global.u16 %r11,[%rd9];\n"
    "mul.lo.u64 %rd12,%rd6,%rd5; add.u64 %rd12,%rd4,%rd12;\n"
    "add.u64 %rd12,%rd12,%rd10; ld.global.u16 %r12,[%rd12];\n"
    "st.global.u16 [%rd7],%r11; st.global.u16 [%rd7+2],%r12;\n"
    "bra DONE;\n"
    "BYTE: cvt.u64.u32 %rd6,%r10; mul.lo.u64 %rd7,%rd6,%rd1;\n"
    "mul.wide.u32 %rd8,%r6,2; add.u64 %rd7,%rd0,%rd7;\n"
    "add.u64 %rd7,%rd7,%rd8; mul.lo.u64 %rd9,%rd6,%rd3;\n"
    "cvt.u64.u32 %rd10,%r6; add.u64 %rd9,%rd2,%rd9;\n"
    "add.u64 %rd9,%rd9,%rd10; ld.global.u8 %r11,[%rd9];\n"
    "mul.lo.u64 %rd12,%rd6,%rd5; add.u64 %rd12,%rd4,%rd12;\n"
    "add.u64 %rd12,%rd12,%rd10; ld.global.u8 %r12,[%rd12];\n"
    "st.global.u8 [%rd7],%r11; st.global.u8 [%rd7+1],%r12;\n"
    "DONE: ret; }\n";

static int prepare_ya_pack_kernel(AVCodecContext *avctx, NVJPEG2KContext *ctx)
{
    if (ctx->ya_pack_kernel)
        return 1;
    if (ctx->ya_pack_module_failed || !ctx->fn.ModuleLoadData ||
        !ctx->fn.ModuleGetFunction || !ctx->fn.ModuleUnload || !ctx->fn.LaunchKernel)
        return 0;
    if (ctx->fn.ModuleLoadData(&ctx->ya_pack_module, nvjpeg2k_ya_ptx) == CUDA_SUCCESS &&
        ctx->fn.ModuleGetFunction(&ctx->ya_pack_kernel, ctx->ya_pack_module,
                                  "pack_ya") == CUDA_SUCCESS)
        return 1;
    if (ctx->ya_pack_module)
        ctx->fn.ModuleUnload(ctx->ya_pack_module);
    ctx->ya_pack_module = NULL;
    ctx->ya_pack_kernel = NULL;
    ctx->ya_pack_module_failed = 1;
    av_log(avctx, AV_LOG_WARNING,
           "nvjpeg2k: CUDA YA packing unavailable, using system-memory output\n");
    return 0;
}

static int pack_ya_cuda(AVCodecContext *avctx, NVJPEG2KContext *ctx,
                        AVFrame *frame, uint32_t width, uint32_t height, int bpp)
{
    CUdeviceptr dst = (CUdeviceptr)(uintptr_t)frame->data[0];
    CUdeviceptr src_y = ctx->dev_buf[0];
    CUdeviceptr src_a = ctx->dev_buf[1];
    uint64_t dst_pitch = (uint64_t)frame->linesize[0];
    uint64_t pitch_y = (uint64_t)ctx->dev_pitch[0];
    uint64_t pitch_a = (uint64_t)ctx->dev_pitch[1];
    uint32_t bytes = bpp;
    void *params[] = { &dst, &dst_pitch, &src_y, &pitch_y, &src_a, &pitch_a,
                       &width, &height, &bytes };
    CUresult cr;

    if (!dst || !src_y || !src_a || (bpp != 1 && bpp != 2) ||
        dst_pitch < (uint64_t)width * 2 * bpp || !ctx->ya_pack_kernel)
        return AVERROR_INVALIDDATA;

    cr = ctx->fn.LaunchKernel(ctx->ya_pack_kernel,
                              (width + 31) / 32, (height + 7) / 8, 1,
                              32, 8, 1, 0, ctx->cuda_stream, params, NULL);
    if (cr != CUDA_SUCCESS) {
        av_log(avctx, AV_LOG_ERROR,
               "nvjpeg2k: CUDA YA packing failed (%d)\n", (int)cr);
        return AVERROR_EXTERNAL;
    }
    return 0;
}

static int nvjpeg2k_compute_pool_size(const AVCodecContext *avctx, int hw_pool_size)
{
    int base = 2;
    if (hw_pool_size > 0)
        return hw_pool_size;
    if ((avctx->active_thread_type & FF_THREAD_FRAME) && avctx->thread_count > 1)
        base = avctx->thread_count + 1;
    return base + (avctx->extra_hw_frames > 0 ? avctx->extra_hw_frames : 0);
}

static int nvjpeg2k_prepare_hw_frames(AVCodecContext *avctx,
                                      NVJPEG2KContext *ctx,
                                      enum AVPixelFormat sw_format,
                                      int width, int height)
{
    AVBufferRef *frames_ref;
    AVHWFramesContext *frames;
    int ret;

    if (!ctx->hw_mode || !avctx->hw_device_ctx)
        return AVERROR(ENOSYS);

    if (ctx->hw_frames_ref && ctx->hw_sw_format == sw_format) {
        frames = (AVHWFramesContext *)ctx->hw_frames_ref->data;
        if (frames->width == width && frames->height == height)
            return av_buffer_replace(&avctx->hw_frames_ctx, ctx->hw_frames_ref);
    }

    frames_ref = av_hwframe_ctx_alloc(avctx->hw_device_ctx);
    if (!frames_ref)
        return AVERROR(ENOMEM);

    frames = (AVHWFramesContext *)frames_ref->data;
    frames->format = AV_PIX_FMT_CUDA;
    frames->sw_format = sw_format;
    frames->width = width;
    frames->height = height;
    frames->initial_pool_size = nvjpeg2k_compute_pool_size(avctx, ctx->hw_pool_size);

    ret = av_hwframe_ctx_init(frames_ref);
    if (ret < 0) {
        av_buffer_unref(&frames_ref);
        return ret;
    }

    ret = av_buffer_replace(&avctx->hw_frames_ctx, frames_ref);
    if (ret < 0) {
        av_buffer_unref(&frames_ref);
        return ret;
    }
    av_buffer_unref(&ctx->hw_frames_ref);
    ctx->hw_frames_ref = frames_ref;
    ctx->hw_sw_format = sw_format;

    return 0;
}

static int load_sym(AVCodecContext *avctx, HMODULE dll,
                    const char *dll_name, const char *fn_name, void **out)
{
    *out = (void *)GetProcAddress(dll, fn_name);
    if (!*out) {
        av_log(avctx, AV_LOG_WARNING,
               "nvjpeg2k: symbol %s not found in %s\n", fn_name, dll_name);
        return AVERROR(ENOSYS);
    }
    return 0;
}

#define LOAD_SYM(dll, dll_name, field, sym)                                    \
    do {                                                                       \
        void *_p = NULL;                                                      \
        if (load_sym(avctx, dll, dll_name, sym, &_p) < 0)                      \
            return AVERROR(ENOSYS);                                           \
        ctx->fn.field = (__typeof__(ctx->fn.field))_p;                        \
    } while (0)

static int sig_matches(const NVJPEG2KStreamSignature *a, const NVJPEG2KStreamSignature *b)
{
    if (!a->valid || !b->valid)
        return 0;
    return a->width == b->width &&
           a->height == b->height &&
           a->ncomp == b->ncomp &&
           a->rsiz == b->rsiz &&
           !memcmp(a->precision, b->precision, sizeof(a->precision)) &&
           !memcmp(a->sgn, b->sgn, sizeof(a->sgn)) &&
           !memcmp(a->sub_x, b->sub_x, sizeof(a->sub_x)) &&
           !memcmp(a->sub_y, b->sub_y, sizeof(a->sub_y)) &&
           a->bad_off == b->bad_off &&
           a->bad_jp2 == b->bad_jp2 &&
           a->has_nlt3 == b->has_nlt3 &&
           a->nlt_type_mask == b->nlt_type_mask;
}

static void nvjpeg2k_pinned_frame_pool_free(void *opaque, uint8_t *data)
{
    NVJPEG2KPinnedFramePool *pool = (NVJPEG2KPinnedFramePool *)data;
    int free_failed = 0;
    int out = 0;
    size_t retained_bytes = 0;
    (void)opaque;
    if (!pool->retain_on_error && pool->mem_free_host) {
        for (int i = 0; i < pool->count; i++) {
            if (!pool->slots[i])
                continue;
            if (pool->mem_free_host(pool->slots[i]) != CUDA_SUCCESS) {
                pool->slots[out] = pool->slots[i];
                pool->slot_sizes[out] = pool->slot_sizes[i];
                retained_bytes += pool->slot_sizes[i];
                out++;
                free_failed = 1;
            }
        }
        pool->count = out;
        pool->total_bytes = retained_bytes;
    }
    if (free_failed) {
        av_log(NULL, AV_LOG_WARNING,
               "nvjpeg2k: cuMemFreeHost failed while destroying pinned frame pool; retaining CUDA ownership\n");
        pool->retain_on_error = 1;
    }
    if (!pool->retain_on_error)
        av_buffer_unref(&pool->hw_device_ref);
    if (pool->owns_primary_ctx && !pool->retain_on_error && pool->primary_ctx_release) {
        pool->primary_ctx_release(pool->cuda_dev);
        pool->owns_primary_ctx = 0;
    }
    if (pool->nvcuda_dll && !pool->retain_on_error)
        FreeLibrary(pool->nvcuda_dll);
    ff_mutex_destroy(&pool->mutex);
    av_free(pool);
}

static NVJPEG2KPinnedFramePool *nvjpeg2k_pinned_frame_pool_get(NVJPEG2KContext *ctx)
{
    NVJPEG2KThreadState *state = ctx->thread_state_ref ?
        (NVJPEG2KThreadState *)ctx->thread_state_ref->data : NULL;
    NVJPEG2KPinnedFramePool *pool;

    if (!state || !ctx->fn.MemAllocHost || !ctx->fn.MemFreeHost)
        return NULL;
    ff_mutex_lock(&state->mutex);
    if (!state->pinned_frame_pool_ref) {
        pool = av_mallocz(sizeof(*pool));
        if (!pool) {
            ff_mutex_unlock(&state->mutex);
            return NULL;
        }
        if (ff_mutex_init(&pool->mutex, NULL)) {
            av_free(pool);
            ff_mutex_unlock(&state->mutex);
            return NULL;
        }
        pool->nvcuda_dll = LoadLibraryExW(L"nvcuda.dll", NULL, LOAD_LIBRARY_SEARCH_SYSTEM32);
        if (!pool->nvcuda_dll) {
            ff_mutex_destroy(&pool->mutex);
            av_free(pool);
            ff_mutex_unlock(&state->mutex);
            return NULL;
        }
        pool->mem_free_host = ctx->fn.MemFreeHost;
        pool->cuda_dev = ctx->cuda_dev;
        if (ctx->owns_cuda_ctx && ctx->fn.PrimaryCtxRetain && ctx->fn.PrimaryCtxRelease) {
            CUcontext retained = NULL;
            if (ctx->fn.PrimaryCtxRetain(&retained, ctx->cuda_dev) == CUDA_SUCCESS && retained) {
                pool->owns_primary_ctx = 1;
                pool->primary_ctx_release = ctx->fn.PrimaryCtxRelease;
            }
            if (!pool->owns_primary_ctx) {
                FreeLibrary(pool->nvcuda_dll);
                ff_mutex_destroy(&pool->mutex);
                av_free(pool);
                ff_mutex_unlock(&state->mutex);
                return NULL;
            }
        } else if (!ctx->owns_cuda_ctx && ctx->ext_hw_device_ref) {
            pool->hw_device_ref = av_buffer_ref(ctx->ext_hw_device_ref);
            if (!pool->hw_device_ref) {
                FreeLibrary(pool->nvcuda_dll);
                ff_mutex_destroy(&pool->mutex);
                av_free(pool);
                ff_mutex_unlock(&state->mutex);
                return NULL;
            }
        } else if (!ctx->owns_cuda_ctx && !ctx->ext_hw_device_ref) {
            FreeLibrary(pool->nvcuda_dll);
            ff_mutex_destroy(&pool->mutex);
            av_free(pool);
            ff_mutex_unlock(&state->mutex);
            return NULL;
        } else {
            FreeLibrary(pool->nvcuda_dll);
            ff_mutex_destroy(&pool->mutex);
            av_free(pool);
            ff_mutex_unlock(&state->mutex);
            return NULL;
        }
        state->pinned_frame_pool_ref = av_buffer_create((uint8_t *)pool, sizeof(*pool),
                                                        nvjpeg2k_pinned_frame_pool_free,
                                                        NULL, 0);
        if (!state->pinned_frame_pool_ref) {
            av_buffer_unref(&pool->hw_device_ref);
            if (pool->owns_primary_ctx && pool->primary_ctx_release)
                pool->primary_ctx_release(pool->cuda_dev);
            if (pool->nvcuda_dll)
                FreeLibrary(pool->nvcuda_dll);
            ff_mutex_destroy(&pool->mutex);
            av_free(pool);
            ff_mutex_unlock(&state->mutex);
            return NULL;
        }
    }
    pool = (NVJPEG2KPinnedFramePool *)state->pinned_frame_pool_ref->data;
    ff_mutex_unlock(&state->mutex);
    return pool;
}

static void nvjpeg2k_pinned_frame_release(void *opaque, uint8_t *data)
{
    NVJPEG2KPinnedFrameLease *lease = (NVJPEG2KPinnedFrameLease *)opaque;
    NVJPEG2KPinnedFramePool *pool = (NVJPEG2KPinnedFramePool *)lease->pool_ref->data;
    int stored = 0;

    ff_mutex_lock(&pool->mutex);
    if (pool->retain_on_error) {
        /* Async DMA may still reference this pinned buffer; leak safely. */
        stored = 1;
    } else if (!pool->closed && pool->count < NVJPEG2K_PINNED_FRAME_POOL_SLOTS &&
               lease->size <= NVJPEG2K_PINNED_FRAME_POOL_MAX_BYTES &&
               pool->total_bytes <= NVJPEG2K_PINNED_FRAME_POOL_MAX_BYTES - lease->size) {
        pool->slots[pool->count] = data;
        pool->slot_sizes[pool->count] = lease->size;
        pool->total_bytes += lease->size;
        pool->count++;
        stored = 1;
    }
    ff_mutex_unlock(&pool->mutex);

    if (!stored && pool->mem_free_host &&
        pool->mem_free_host(data) != CUDA_SUCCESS) {
        av_log(NULL, AV_LOG_WARNING,
               "nvjpeg2k: cuMemFreeHost failed while releasing a pinned frame; retaining CUDA ownership\n");
        ff_mutex_lock(&pool->mutex);
        pool->retain_on_error = 1;
        ff_mutex_unlock(&pool->mutex);
    }

    av_buffer_unref(&lease->pool_ref);
    av_free(lease);
}

static AVBufferRef *nvjpeg2k_pinned_frame_alloc(NVJPEG2KContext *ctx, size_t size, void **out_ptr)
{
    NVJPEG2KThreadState *state = ctx->thread_state_ref ?
        (NVJPEG2KThreadState *)ctx->thread_state_ref->data : NULL;
    NVJPEG2KPinnedFramePool *pool = nvjpeg2k_pinned_frame_pool_get(ctx);
    NVJPEG2KPinnedFrameLease *lease;
    AVBufferRef *buf_ref;
    void *ptr = NULL;
    size_t alloc_size = size;
    int best = -1;
    size_t best_size = 0;

    if (!pool || !state || !state->pinned_frame_pool_ref ||
        !size || size > (size_t)INT_MAX)
        return NULL;

    ff_mutex_lock(&pool->mutex);
    if (pool->closed || pool->retain_on_error) {
        ff_mutex_unlock(&pool->mutex);
        return NULL;
    }
    for (int i = 0; i < pool->count; i++) {
        size_t s = pool->slot_sizes[i];
        if (s >= size && (best < 0 || s < best_size)) {
            best = i;
            best_size = s;
        }
    }
    if (best >= 0) {
        ptr = pool->slots[best];
        alloc_size = pool->slot_sizes[best];
        pool->total_bytes -= alloc_size;
        pool->count--;
        pool->slots[best] = pool->slots[pool->count];
        pool->slot_sizes[best] = pool->slot_sizes[pool->count];
    }
    ff_mutex_unlock(&pool->mutex);

    if (!ptr) {
        alloc_size = (size + 65535u) & ~(size_t)65535u;
        if (alloc_size < size)
            alloc_size = size;
        if (ctx->fn.MemAllocHost(&ptr, alloc_size) != CUDA_SUCCESS || !ptr)
            return NULL;
    }

    lease = av_mallocz(sizeof(*lease));
    if (!lease) {
        if (ctx->fn.MemFreeHost(ptr) != CUDA_SUCCESS) {
            av_log(NULL, AV_LOG_WARNING,
                   "nvjpeg2k: cuMemFreeHost failed after pinned frame lease allocation failure\n");
            ff_mutex_lock(&pool->mutex);
            pool->retain_on_error = 1;
            ff_mutex_unlock(&pool->mutex);
        }
        return NULL;
    }
    lease->pool_ref = av_buffer_ref(state->pinned_frame_pool_ref);
    if (!lease->pool_ref) {
        av_free(lease);
        if (ctx->fn.MemFreeHost(ptr) != CUDA_SUCCESS) {
            av_log(NULL, AV_LOG_WARNING,
                   "nvjpeg2k: cuMemFreeHost failed after pinned frame pool reference failure\n");
            ff_mutex_lock(&pool->mutex);
            pool->retain_on_error = 1;
            ff_mutex_unlock(&pool->mutex);
        }
        return NULL;
    }
    lease->size = alloc_size;

    buf_ref = av_buffer_create((uint8_t *)ptr, (int)size,
                               nvjpeg2k_pinned_frame_release, lease, 0);
    if (!buf_ref) {
        av_buffer_unref(&lease->pool_ref);
        av_free(lease);
        if (ctx->fn.MemFreeHost(ptr) != CUDA_SUCCESS) {
            av_log(NULL, AV_LOG_WARNING,
                   "nvjpeg2k: cuMemFreeHost failed after pinned frame buffer creation failure\n");
            ff_mutex_lock(&pool->mutex);
            pool->retain_on_error = 1;
            ff_mutex_unlock(&pool->mutex);
        }
        return NULL;
    }

    *out_ptr = ptr;
    return buf_ref;
}

/* Prepare an AVFrame whose individual planar buffers are supplied by the
 * decoder's reusable CUDA pinned-frame pool.  The CUDA decode still targets
 * ctx->dev_buf[]; the caller enqueues DtoH directly into these planes after
 * decode completion.  Returning 0 means that the caller should use the
 * ordinary FFmpeg allocation plus host staging path. */
static int nvjpeg2k_prepare_pinned_planar_frame(
    AVCodecContext *avctx, NVJPEG2KContext *ctx, AVFrame *frame,
    enum AVPixelFormat pix_fmt, const int *plane_map, uint32_t ncomp,
    const nvjpeg2kImageComponentInfo_t comp[])
{
    AVBufferRef *buf = NULL;
    size_t offsets[MAX_COMPONENTS] = { 0 };
    size_t total_size = 0;
    void *base_ptr = NULL;
    uint8_t *base = NULL;

    av_frame_unref(frame);
    for (uint32_t c = 0; c < ncomp; c++) {
        int plane = plane_map[c];
        size_t rows = comp[c].component_height;
        size_t pitch = ctx->dev_pitch[c];
        size_t bytes;

        if (plane < 0 || plane >= AV_NUM_DATA_POINTERS || !pitch || !rows ||
            pitch > SIZE_MAX / rows)
            goto fail;
        bytes = pitch * rows;
        if (bytes > SIZE_MAX - AV_INPUT_BUFFER_PADDING_SIZE ||
            total_size > SIZE_MAX - (bytes + AV_INPUT_BUFFER_PADDING_SIZE))
            goto fail;
        offsets[c] = total_size;
        total_size += bytes + AV_INPUT_BUFFER_PADDING_SIZE;
    }
    if (total_size > (size_t)INT_MAX)
        goto fail;
    buf = nvjpeg2k_pinned_frame_alloc(ctx, total_size, &base_ptr);
    if (!buf || !base_ptr)
        goto fail;
    base = base_ptr;
    for (uint32_t c = 0; c < ncomp; c++) {
        int plane = plane_map[c];
        frame->data[plane] = base + offsets[c];
        frame->linesize[plane] = (int)ctx->dev_pitch[c];
    }
    /* A single owner is sufficient because all planes point into this
     * contiguous allocation.  Keeping the other buf[] entries empty avoids
     * per-plane AVBufferRef traffic on every decoded frame. */
    frame->buf[0] = buf;
    buf = NULL;

    frame->width = (int)comp[0].component_width;
    frame->height = (int)comp[0].component_height;
    frame->format = pix_fmt;
    frame->extended_data = frame->data;
    if (ff_decode_frame_props(avctx, frame) < 0)
        goto fail;
    return 1;

fail:
    av_frame_unref(frame);
    av_buffer_unref(&buf);
    return 0;
}

static void nvjpeg2k_thread_state_free(void *opaque, uint8_t *data)
{
    NVJPEG2KThreadState *state = (NVJPEG2KThreadState *)data;
    (void)opaque;
    av_buffer_unref(&state->pinned_frame_pool_ref);
    ff_mutex_destroy(&state->mutex);
    av_free(state);
}

static int nvjpeg2k_thread_state_init(NVJPEG2KContext *ctx)
{
    NVJPEG2KThreadState *state = av_mallocz(sizeof(*state));

    if (!state)
        return AVERROR(ENOMEM);
    if (ff_mutex_init(&state->mutex, NULL)) {
        av_free(state);
        return AVERROR_EXTERNAL;
    }
    atomic_init(&state->decode_gate, 0);
    atomic_init(&state->system_memory_output, 0);
    ctx->thread_state_ref = av_buffer_create((uint8_t *)state, sizeof(*state),
                                             nvjpeg2k_thread_state_free, NULL, 0);
    if (!ctx->thread_state_ref) {
        ff_mutex_destroy(&state->mutex);
        av_free(state);
        return AVERROR(ENOMEM);
    }
    return 0;
}

static NVJPEG2KThreadState *nvjpeg2k_thread_state(NVJPEG2KContext *ctx)
{
    return ctx->thread_state_ref ?
           (NVJPEG2KThreadState *)ctx->thread_state_ref->data : NULL;
}

static int nvjpeg2k_thread_state_should_fallback(NVJPEG2KContext *ctx,
                                                 const NVJPEG2KStreamSignature *sig)
{
    NVJPEG2KThreadState *state = nvjpeg2k_thread_state(ctx);
    int fallback = 0;

    if (!state)
        return 1;
    ff_mutex_lock(&state->mutex);
    if (atomic_load_explicit(&state->decode_gate, memory_order_acquire) &
        NVJPEG2K_DECODE_GATE_CLOSED) {
        fallback = 1;
    } else if (state->has_unsupported_sig && sig->valid) {
        if (sig_matches(&state->unsupported_sig, sig)) {
            fallback = 1;
        } else {
            state->has_unsupported_sig = 0;
            state->force_sw = 0;
        }
    } else if (state->force_sw && !sig->valid) {
        fallback = 1;
    }
    ff_mutex_unlock(&state->mutex);
    return fallback;
}

/* Keep Decode submission and cuda_unusable publication ordered. Once a sync
 * failure is visible, no frame-thread worker may start another GPU decode. */
static int nvjpeg2k_thread_state_begin_decode(NVJPEG2KContext *ctx)
{
    NVJPEG2KThreadState *state = nvjpeg2k_thread_state(ctx);
    unsigned gate;

    if (!state)
        return 0;
    gate = atomic_load_explicit(&state->decode_gate, memory_order_acquire);
    for (;;) {
        if (gate & NVJPEG2K_DECODE_GATE_CLOSED)
            return 0;
        if (gate == NVJPEG2K_DECODE_GATE_CLOSED - 1)
            return 0;
        if (atomic_compare_exchange_weak_explicit(&state->decode_gate, &gate, gate + 1,
                                                  memory_order_acq_rel,
                                                  memory_order_acquire))
            return 1;
    }
}

static void nvjpeg2k_thread_state_end_decode(NVJPEG2KContext *ctx)
{
    NVJPEG2KThreadState *state = nvjpeg2k_thread_state(ctx);
    if (state)
        atomic_fetch_sub_explicit(&state->decode_gate, 1, memory_order_release);
}

static void nvjpeg2k_thread_state_mark_cuda_unusable(NVJPEG2KContext *ctx)
{
    NVJPEG2KThreadState *state = nvjpeg2k_thread_state(ctx);
    if (!state)
        return;
    atomic_fetch_or_explicit(&state->decode_gate, NVJPEG2K_DECODE_GATE_CLOSED,
                             memory_order_acq_rel);
}

static int nvjpeg2k_thread_state_cuda_unusable(NVJPEG2KContext *ctx)
{
    NVJPEG2KThreadState *state = nvjpeg2k_thread_state(ctx);
    int unusable;
    if (!state)
        return 1;
    unusable = !!(atomic_load_explicit(&state->decode_gate, memory_order_acquire) &
                  NVJPEG2K_DECODE_GATE_CLOSED);
    return unusable;
}

static int nvjpeg2k_thread_state_disables_gpu(NVJPEG2KContext *ctx)
{
    NVJPEG2KThreadState *state = nvjpeg2k_thread_state(ctx);
    int disabled;
    if (!state)
        return 1;
    ff_mutex_lock(&state->mutex);
    disabled = !!(atomic_load_explicit(&state->decode_gate, memory_order_acquire) &
                  NVJPEG2K_DECODE_GATE_CLOSED) || state->force_sw;
    ff_mutex_unlock(&state->mutex);
    return disabled;
}

static void nvjpeg2k_thread_state_mark_unsupported(
    NVJPEG2KContext *ctx, const NVJPEG2KStreamSignature *sig)
{
    NVJPEG2KThreadState *state = nvjpeg2k_thread_state(ctx);
    if (!state)
        return;
    ff_mutex_lock(&state->mutex);
    state->unsupported_sig = *sig;
    state->has_unsupported_sig = 1;
    state->force_sw = 1;
    ff_mutex_unlock(&state->mutex);
}

static inline int status_is_unsupported(nvjpeg2kStatus_t st)
{
    return st == NVJPEG2K_STATUS_JPEG_NOT_SUPPORTED ||
           st == NVJPEG2K_STATUS_ARCH_MISMATCH ||
           st == NVJPEG2K_STATUS_IMPLEMENTATION_NOT_SUPPORTED ||
           st == NVJPEG2K_STATUS_TILE_TOO_LARGE;
}

static inline int status_is_corrupt(nvjpeg2kStatus_t st)
{
    return st == NVJPEG2K_STATUS_BAD_JPEG;
}

/* nvJPEG2000 reports failures from the user supplied V2 allocators as a
 * distinct status.  The decoder can still produce the frame through the
 * native software decoder, so this is a frame-level fallback rather than a
 * permanent stream capability decision. */
static inline int status_is_allocator_failure(nvjpeg2kStatus_t st)
{
    return st == NVJPEG2K_STATUS_ALLOCATOR_FAILURE;
}

static inline int status_is_unknown(nvjpeg2kStatus_t st)
{
    switch (st) {
    case NVJPEG2K_STATUS_SUCCESS:
    case NVJPEG2K_STATUS_NOT_INITIALIZED:
    case NVJPEG2K_STATUS_INVALID_PARAMETER:
    case NVJPEG2K_STATUS_BAD_JPEG:
    case NVJPEG2K_STATUS_JPEG_NOT_SUPPORTED:
    case NVJPEG2K_STATUS_ALLOCATOR_FAILURE:
    case NVJPEG2K_STATUS_EXECUTION_FAILED:
    case NVJPEG2K_STATUS_ARCH_MISMATCH:
    case NVJPEG2K_STATUS_INTERNAL_ERROR:
    case NVJPEG2K_STATUS_IMPLEMENTATION_NOT_SUPPORTED:
    case NVJPEG2K_STATUS_TILE_TOO_LARGE:
        return 0;
    default:
        return 1;
    }
}

static int cuda_enter(AVCodecContext *avctx, NVJPEG2KContext *ctx, CUcontext *saved)
{
    CUresult cr;
    if (!ctx->cuda_ctx || !ctx->fn.CtxGetCurrent || !ctx->fn.CtxSetCurrent)
        return AVERROR(ENOSYS);

    cr = ctx->fn.CtxGetCurrent(saved);
    if (cr != CUDA_SUCCESS) {
        av_log(avctx, AV_LOG_ERROR, "nvjpeg2k: cuCtxGetCurrent failed (%d)\n", (int)cr);
        *saved = NULL;
        return AVERROR_EXTERNAL;
    }
    if (*saved == ctx->cuda_ctx)
        return 0;

    cr = ctx->fn.CtxSetCurrent(ctx->cuda_ctx);
    if (cr != CUDA_SUCCESS) {
        av_log(avctx, AV_LOG_ERROR, "nvjpeg2k: cuCtxSetCurrent failed (%d)\n", (int)cr);
        return AVERROR_EXTERNAL;
    }
    return 1;
}

static int cuda_leave(AVCodecContext *avctx, NVJPEG2KContext *ctx,
                      CUcontext saved, int switched)
{
    if (switched > 0 && ctx->fn.CtxSetCurrent) {
        CUresult cr = ctx->fn.CtxSetCurrent(saved);
        if (cr != CUDA_SUCCESS) {
            av_log(avctx, AV_LOG_WARNING,
                   "nvjpeg2k: cuCtxSetCurrent failed while restoring the previous context (%d); retrying\n",
                   (int)cr);
            cr = ctx->fn.CtxSetCurrent(saved);
            if (cr != CUDA_SUCCESS) {
                av_log(avctx, AV_LOG_ERROR,
                       "nvjpeg2k: unable to restore the previous CUDA context (%d)\n",
                       (int)cr);
                return AVERROR_EXTERNAL;
            }
        }
    }
    return 0;
}

static HMODULE load_nvjpeg_dll(void)
{
    wchar_t path[MAX_PATH];
    HMODULE self = NULL;
    DWORD flags = LOAD_LIBRARY_SEARCH_DLL_LOAD_DIR | LOAD_LIBRARY_SEARCH_SYSTEM32;
    HMODULE mod[2] = { NULL, NULL };
    int nmod = 0;

    if (GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS |
                           GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT,
                           (LPCWSTR)load_nvjpeg_dll, &self))
        mod[nmod++] = self;
    mod[nmod++] = NULL;

    for (int i = 0; i < nmod; i++) {
        DWORD n = GetModuleFileNameW(mod[i], path, MAX_PATH);
        wchar_t *slash;
        if (!n || n >= MAX_PATH)
            continue;
        slash = wcsrchr(path, L'\\');
        if (!slash)
            continue;
        if ((size_t)(slash - path) + 1 + wcslen(L"nvjpeg2k_0.dll") >= MAX_PATH)
            continue;
        wcscpy(slash + 1, L"nvjpeg2k_0.dll");
        self = LoadLibraryExW(path, NULL, flags);
        if (self)
            return self;
    }
    return NULL;
}

#define PSTATE_ID 0x1057EB71
#define NVAPI_OK 0

typedef void* (*NvAPI_QueryInterface_t)(uint32_t offset);
typedef int (*NvAPI_Initialize_t)(void);
typedef int (*NvAPI_DRS_CreateSession_t)(void **hSession);
typedef int (*NvAPI_DRS_DestroySession_t)(void *hSession);
typedef int (*NvAPI_DRS_LoadSettings_t)(void *hSession);
typedef int (*NvAPI_DRS_SaveSettings_t)(void *hSession);
typedef int (*NvAPI_DRS_FindProfileByName_t)(void *hSession, const wchar_t *profileName, void **hProfile);
typedef int (*NvAPI_DRS_CreateProfile_t)(void *hSession, void *pProfile, void **hProfile);
typedef int (*NvAPI_DRS_FindApplicationByName_t)(void *hSession, const wchar_t *appName, void **hProfile, void *pApp);
typedef int (*NvAPI_DRS_CreateApplication_t)(void *hSession, void *hProfile, void *pApp);
typedef int (*NvAPI_DRS_GetSetting_t)(void *hSession, void *hProfile, uint32_t settingId, void *pSetting);
typedef int (*NvAPI_DRS_SetSetting_t)(void *hSession, void *hProfile, void *pSetting);
typedef int (*NvAPI_DRS_DeleteProfileSetting_t)(void *hSession, void *hProfile, uint32_t settingId);

#pragma pack(push, 8)
typedef struct {
    uint32_t valueLength;
    uint8_t  valueData[4096];
} NVDRS_BINARY_SETTING;

typedef struct {
    uint32_t version;
    wchar_t  settingName[2048];
    uint32_t settingId;
    uint32_t settingType;
    uint32_t settingLocation;
    uint32_t isCurrentPredefined;
    uint32_t isPredefinedValid;
    union {
        uint32_t             u32;
        NVDRS_BINARY_SETTING bin;
        wchar_t              wsz[2048];
        float                f32;
    } predefined;
    union {
        uint32_t             u32;
        NVDRS_BINARY_SETTING bin;
        wchar_t              wsz[2048];
        float                f32;
    } current;
} NVDRS_SETTING;

typedef struct {
    uint32_t version;
    wchar_t  profileName[2048];
    uint32_t gpuSupport;
    uint32_t isPredefined;
    uint32_t numOfApps;
    uint32_t numOfSettings;
} NVDRS_PROFILE;

typedef struct {
    uint32_t version;
    uint32_t isPredefined;
    wchar_t  appName[2048];
    wchar_t  userFriendlyName[2048];
    wchar_t  launcher[2048];
    wchar_t  fileInFolder[2048];
    uint32_t flags;
    wchar_t  commandLine[2048];
} NVDRS_APPLICATION;
#pragma pack(pop)

/* Clean status prefixes for mpv OSD & terminal console */
#define NVAPI_PREFIX_OK   "[OK] "
#define NVAPI_PREFIX_WARN "[WARN] "
#define NVAPI_PREFIX_ERR  "[ERR] "

/* ------------------------------------------------------------------------
 * NVAPI DRS: "Power management mode" for this executable
 *
 * Differences from the previous implementation:
 *  - The driver profile is bound to the executable FILE NAME ("mpv.exe"),
 *    not to a lowercased/slash-converted full path, so it keeps working when
 *    the player folder is moved.
 *  - Lookup order: full path (what the driver would really apply) ->
 *    file name -> create our own profile + application entry.
 *  - Every NVAPI call that matters is checked; "[OK]" is printed only when
 *    the setting really is stored in a profile bound to this executable.
 *  - The mode is NOT reverted on close by default (option nvapi_restore=1
 *    re-enables the old behaviour). Reverting made the profile Adaptive again
 *    right after every run, so the next launch never started with MaxPerf.
 *  - Applied once per process (mpv reopens the decoder for every file).
 * ------------------------------------------------------------------------ */

#define NVAPI_PATH_MAX 2048

typedef struct NvApiDrs {
    HMODULE                           dll;
    NvAPI_Initialize_t                Initialize;
    NvAPI_DRS_CreateSession_t         CreateSession;
    NvAPI_DRS_DestroySession_t        DestroySession;
    NvAPI_DRS_LoadSettings_t          LoadSettings;
    NvAPI_DRS_SaveSettings_t          SaveSettings;
    NvAPI_DRS_FindProfileByName_t     FindProfileByName;
    NvAPI_DRS_CreateProfile_t         CreateProfile;
    NvAPI_DRS_FindApplicationByName_t FindApplicationByName;
    NvAPI_DRS_CreateApplication_t     CreateApplication;
    NvAPI_DRS_GetSetting_t            GetSetting;
    NvAPI_DRS_SetSetting_t            SetSetting;
    NvAPI_DRS_DeleteProfileSetting_t  DeleteProfileSetting; /* optional */
    void                             *session;
} NvApiDrs;

/* Mode already applied in this process, -100 = nothing applied yet. */
static volatile LONG g_nvapi_applied_mode = -100;

static void nvapi_close(NvApiDrs *n)
{
    if (n->session && n->DestroySession)
        n->DestroySession(n->session);
    if (n->dll)
        FreeLibrary(n->dll);
    memset(n, 0, sizeof(*n));
}

/* Loads nvapi64.dll, resolves DRS entry points, opens a DRS session and
 * loads the driver settings database. Returns 0 on success. */
static int nvapi_open(AVCodecContext *avctx, NvApiDrs *n)
{
    NvAPI_QueryInterface_t qi;
    int st;

    memset(n, 0, sizeof(*n));

    /* System32 only: no PATH/application-directory search (DLL planting) */
    n->dll = LoadLibraryExW(L"nvapi64.dll", NULL, LOAD_LIBRARY_SEARCH_SYSTEM32);
    if (!n->dll) {
        av_log(avctx, AV_LOG_WARNING,
               "nvjpeg2k: " NVAPI_PREFIX_WARN "NVIDIA Power Mode: Unavailable (nvapi64.dll not found)\n");
        return -1;
    }

    qi = (NvAPI_QueryInterface_t)GetProcAddress(n->dll, "nvapi_QueryInterface");
    if (!qi) {
        av_log(avctx, AV_LOG_WARNING,
               "nvjpeg2k: " NVAPI_PREFIX_ERR "NVIDIA Power Mode: Failed (nvapi_QueryInterface missing)\n");
        nvapi_close(n);
        return -1;
    }

    n->Initialize            = (NvAPI_Initialize_t)qi(0x0150E828);
    n->CreateSession         = (NvAPI_DRS_CreateSession_t)qi(0x0694D52E);
    n->DestroySession        = (NvAPI_DRS_DestroySession_t)qi(0xDAD9CFF8);
    n->LoadSettings          = (NvAPI_DRS_LoadSettings_t)qi(0x375DBD6B);
    n->SaveSettings          = (NvAPI_DRS_SaveSettings_t)qi(0xFCBC7E14);
    n->FindProfileByName     = (NvAPI_DRS_FindProfileByName_t)qi(0x7E4A9A0B);
    n->CreateProfile         = (NvAPI_DRS_CreateProfile_t)qi(0xCC176068);
    n->FindApplicationByName = (NvAPI_DRS_FindApplicationByName_t)qi(0xEEE566B2);
    n->CreateApplication     = (NvAPI_DRS_CreateApplication_t)qi(0x4347A9DE);
    n->GetSetting            = (NvAPI_DRS_GetSetting_t)qi(0x73BF8338);
    n->SetSetting            = (NvAPI_DRS_SetSetting_t)qi(0x577DD202);
    n->DeleteProfileSetting  = (NvAPI_DRS_DeleteProfileSetting_t)qi(0xE4A26362);

    if (!n->Initialize || !n->CreateSession || !n->DestroySession ||
        !n->LoadSettings || !n->SaveSettings || !n->GetSetting ||
        !n->SetSetting || !n->FindApplicationByName ||
        !n->CreateProfile || !n->CreateApplication) {
        av_log(avctx, AV_LOG_WARNING,
               "nvjpeg2k: " NVAPI_PREFIX_ERR "NVIDIA Power Mode: Failed (DRS entry points unresolved)\n");
        nvapi_close(n);
        return -1;
    }

    st = n->Initialize();
    if (st != NVAPI_OK) {
        av_log(avctx, AV_LOG_WARNING,
               "nvjpeg2k: " NVAPI_PREFIX_ERR "NVIDIA Power Mode: Failed (NvAPI_Initialize=%d)\n", st);
        nvapi_close(n);
        return -1;
    }
    st = n->CreateSession(&n->session);
    if (st != NVAPI_OK) {
        n->session = NULL;
        av_log(avctx, AV_LOG_WARNING,
               "nvjpeg2k: " NVAPI_PREFIX_ERR "NVIDIA Power Mode: Failed (CreateSession=%d)\n", st);
        nvapi_close(n);
        return -1;
    }
    st = n->LoadSettings(n->session);
    if (st != NVAPI_OK) {
        av_log(avctx, AV_LOG_WARNING,
               "nvjpeg2k: " NVAPI_PREFIX_ERR "NVIDIA Power Mode: Failed (LoadSettings=%d)\n", st);
        nvapi_close(n);
        return -1;
    }
    return 0;
}

/* Full path of the host executable and a pointer to its file name part. */
static int nvapi_get_exe(AVCodecContext *avctx, wchar_t *full, DWORD cap,
                         const wchar_t **base)
{
    DWORD len = GetModuleFileNameW(NULL, full, cap);
    const wchar_t *s;

    if (!len || len >= cap) {
        av_log(avctx, AV_LOG_WARNING,
               "nvjpeg2k: " NVAPI_PREFIX_ERR "NVIDIA Power Mode: Failed (GetModuleFileName)\n");
        return -1;
    }
    *base = full;
    for (s = full; *s; s++)
        if (*s == L'\\' || *s == L'/')
            *base = s + 1;
    return **base ? 0 : -1;
}

static void nvapi_wide_to_utf8(const wchar_t *w, char *out, int cap)
{
    if (!WideCharToMultiByte(CP_UTF8, 0, w, -1, out, cap, NULL, NULL))
        out[0] = 0;
}

/* One DRS lookup. For a full path the driver answers with the profile it
 * would really apply to that exact executable. */
static int nvapi_find_by_name(NvApiDrs *n, const wchar_t *name, void **profile)
{
    NVDRS_APPLICATION *app = av_mallocz(sizeof(*app));
    void *p = NULL;
    int ok = 0;

    if (!app)
        return -1;
    app->version = sizeof(*app) | (4 << 16);
    if (n->FindApplicationByName(n->session, name, &p, app) == NVAPI_OK && p) {
        *profile = p;
        ok = 1;
    }
    av_free(app);
    return ok ? 0 : -1;
}

/* NVAPI docs: "provide a fully qualified path of the type
 * c:/Folder1/Folder2/App.exe" - with a full path the call returns the profile
 * the driver will apply to that exact executable. Try that form first, then
 * the raw Windows path. */
static int nvapi_find_by_path(NvApiDrs *n, const wchar_t *full, void **profile)
{
    wchar_t fs[NVAPI_PATH_MAX];
    size_t i;

    for (i = 0; full[i] && i < NVAPI_PATH_MAX - 1; i++)
        fs[i] = (full[i] == L'\\') ? L'/' : full[i];
    fs[i] = 0;

    if (nvapi_find_by_name(n, fs, profile) == 0)
        return 0;
    return nvapi_find_by_name(n, full, profile);
}

/* Full path first, then bare file name. */
static int nvapi_find_profile(NvApiDrs *n, const wchar_t *full,
                              const wchar_t *base, void **profile)
{
    if (nvapi_find_by_path(n, full, profile) == 0)
        return 0;
    return nvapi_find_by_name(n, base, profile);
}

/* Reads the effective power mode of the profile that the driver resolves
 * for `name`. Returns 0 on success. */
static int nvapi_read_mode(NvApiDrs *n, const wchar_t *full, uint32_t *val)
{
    NVDRS_SETTING *s;
    void *p = NULL;
    int ok = -1;

    if (nvapi_find_by_path(n, full, &p) < 0)
        return -1;
    s = av_mallocz(sizeof(*s));
    if (!s)
        return -1;
    s->version = sizeof(*s) | (1 << 16);
    if (n->GetSetting(n->session, p, PSTATE_ID, s) == NVAPI_OK) {
        *val = s->current.u32;
        ok = 0;
    }
    av_free(s);
    return ok;
}

/* Returns a profile bound to this executable, creating profile and
 * application entry (by file name) when none exists. */
static int nvapi_ensure_profile(AVCodecContext *avctx, NvApiDrs *n,
                                const wchar_t *full, const wchar_t *base,
                                void **profile, int *created)
{
    wchar_t pname[NVAPI_PATH_MAX];
    NVDRS_PROFILE prof;
    NVDRS_APPLICATION *app;
    int st = -1;

    *created = 0;
    *profile = NULL;

    if (nvapi_find_profile(n, full, base, profile) == 0)
        return 0;

    /* Our own profile, reused if it exists but lost its application entry */
    wcscpy(pname, L"FFmpeg nvjpeg2k - ");
    wcsncat(pname, base, NVAPI_PATH_MAX - wcslen(pname) - 1);

    if (n->FindProfileByName)
        st = n->FindProfileByName(n->session, pname, profile);
    if (st != NVAPI_OK || !*profile) {
        *profile = NULL;
        memset(&prof, 0, sizeof(prof));
        prof.version = sizeof(prof) | (1 << 16);
        wcsncpy(prof.profileName, pname, 2047);
        prof.gpuSupport = 0x7;
        st = n->CreateProfile(n->session, &prof, profile);
        if (st != NVAPI_OK || !*profile) {
            av_log(avctx, AV_LOG_WARNING,
                   "nvjpeg2k: " NVAPI_PREFIX_ERR "NVIDIA Power Mode: Failed (CreateProfile=%d)\n", st);
            *profile = NULL;
            return -1;
        }
    }

    app = av_mallocz(sizeof(*app));
    if (!app)
        return -1;
    app->version = sizeof(*app) | (4 << 16);
    wcsncpy(app->appName, base, 2047);
    wcsncpy(app->userFriendlyName, base, 2047);
    st = n->CreateApplication(n->session, *profile, app);
    av_free(app);
    if (st != NVAPI_OK) {
        av_log(avctx, AV_LOG_WARNING,
               "nvjpeg2k: " NVAPI_PREFIX_ERR "NVIDIA Power Mode: Failed (CreateApplication=%d)\n", st);
        *profile = NULL;
        return -1;
    }
    *created = 1;
    return 0;
}

static void nvapi_apply_pstate(AVCodecContext *avctx, NVJPEG2KContext *ctx, int mode)
{
    NvApiDrs n;
    wchar_t full[NVAPI_PATH_MAX];
    const wchar_t *base = NULL;
    void *profile = NULL;
    NVDRS_SETTING *setting;
    uint32_t prev = 0, resolved = 0;
    int created = 0, changed = 0, st, verified, rr;
    char exe8[512];

    if (mode < 0) {
        av_log(avctx, AV_LOG_INFO,
               "nvjpeg2k: Power profile: controlled by mpv\n");
        return;
    }

    /* mpv reopens the decoder per file: apply once per process unless the
     * previous mode must be restored on every close. */
    if (!ctx->nvapi_restore && g_nvapi_applied_mode == mode) {
        av_log(avctx, AV_LOG_VERBOSE,
               "nvjpeg2k: NVIDIA Power Mode %d already applied in this process\n", mode);
        return;
    }

    if (nvapi_open(avctx, &n) < 0)
        return;

    if (nvapi_get_exe(avctx, full, NVAPI_PATH_MAX, &base) < 0) {
        nvapi_close(&n);
        return;
    }
    nvapi_wide_to_utf8(base, exe8, sizeof(exe8));

    if (nvapi_ensure_profile(avctx, &n, full, base, &profile, &created) < 0) {
        av_log(avctx, AV_LOG_WARNING,
               "nvjpeg2k: " NVAPI_PREFIX_WARN "NVIDIA Power Mode: Could not locate/create app profile for %s\n", exe8);
        nvapi_close(&n);
        return;
    }

    setting = av_mallocz(sizeof(*setting));
    if (!setting) {
        nvapi_close(&n);
        return;
    }

    setting->version = sizeof(*setting) | (1 << 16);
    st = n.GetSetting(n.session, profile, PSTATE_ID, setting);
    ctx->nvapi_prev_exists = (st == NVAPI_OK);
    prev = (st == NVAPI_OK) ? setting->current.u32 : 0; /* 0 = Adaptive */

    if (st != NVAPI_OK || prev != (uint32_t)mode) {
        memset(setting, 0, sizeof(*setting));
        setting->version     = sizeof(*setting) | (1 << 16);
        setting->settingId   = PSTATE_ID;
        setting->settingType = 0; /* NVDRS_DWORD_TYPE */
        setting->current.u32 = (uint32_t)mode;
        st = n.SetSetting(n.session, profile, setting);
        if (st != NVAPI_OK) {
            av_log(avctx, AV_LOG_WARNING,
                   "nvjpeg2k: " NVAPI_PREFIX_ERR "NVIDIA Power Mode: Failed (SetSetting=%d)\n", st);
            av_free(setting);
            nvapi_close(&n);
            return;
        }
        changed = 1;
    }
    av_free(setting);

    /* Persist when the setting changed OR a new application entry was added
     * (the old code skipped saving in the second case). */
    if (changed || created) {
        st = n.SaveSettings(n.session);
        if (st != NVAPI_OK) {
            av_log(avctx, AV_LOG_WARNING,
                   "nvjpeg2k: " NVAPI_PREFIX_ERR "NVIDIA Power Mode: Failed (SaveSettings=%d; "
                   "administrator rights may be required)\n", st);
            nvapi_close(&n);
            return;
        }
    }
    nvapi_close(&n);

    ctx->nvapi_prev_mode = prev;
    ctx->nvapi_applied   = changed;
    InterlockedExchange(&g_nvapi_applied_mode, mode);

    /* Verify from a FRESH session what the driver resolves for this exact
     * executable path - this is what will really be applied to the process,
     * so "[OK]" below is only printed when the binding is confirmed. */
    verified = 0;
    rr = -1;
    if (nvapi_open(avctx, &n) == 0) {
        rr = nvapi_read_mode(&n, full, &resolved);
        if (rr == 0 && resolved == (uint32_t)mode)
            verified = 1;
        nvapi_close(&n);
    }

    if (verified) {
        av_log(avctx, AV_LOG_WARNING,
               "nvjpeg2k: " NVAPI_PREFIX_OK "NVIDIA Power Mode: mode %d %s for %s (prev: %u%s, verified for exe path)%s\n",
               mode, (changed || created) ? "saved" : "already set", exe8,
               (unsigned)prev, created ? ", new profile created" : "",
               (changed || created) ?
               ". The driver may apply it only to processes started after this change - "
               "restart the player if frame drops persist" : "");
    } else {
        char res[48];
        if (rr == 0)
            snprintf(res, sizeof(res), "mode %u", (unsigned)resolved);
        else
            snprintf(res, sizeof(res), "no profile found");
        av_log(avctx, AV_LOG_WARNING,
               "nvjpeg2k: " NVAPI_PREFIX_WARN "NVIDIA Power Mode: mode %d written for %s but NOT confirmed for the "
               "exe path (driver resolves it to: %s) - it may not apply to this process\n",
               mode, exe8, res);
    }
}

static void nvapi_restore_pstate(AVCodecContext *avctx, NVJPEG2KContext *ctx)
{
    NvApiDrs n;
    wchar_t full[NVAPI_PATH_MAX];
    const wchar_t *base = NULL;
    void *profile = NULL;
    NVDRS_SETTING *setting;

    /* Only when explicitly requested (nvapi_restore=1) and only if this
     * instance actually changed the setting. */
    if (!ctx->nvapi_restore || !ctx->nvapi_applied)
        return;

    if (nvapi_open(avctx, &n) < 0)
        return;

    if (nvapi_get_exe(avctx, full, NVAPI_PATH_MAX, &base) < 0 ||
        nvapi_find_profile(&n, full, base, &profile) < 0) {
        nvapi_close(&n);
        return;
    }

    if (!ctx->nvapi_prev_exists && n.DeleteProfileSetting) {
        /* The profile had no explicit value: remove ours instead of
         * leaving an explicit "Adaptive" behind. */
        if (n.DeleteProfileSetting(n.session, profile, PSTATE_ID) == NVAPI_OK &&
            n.SaveSettings(n.session) == NVAPI_OK)
            av_log(avctx, AV_LOG_WARNING,
                   "nvjpeg2k: " NVAPI_PREFIX_OK "NVIDIA Power Mode: Removed override, profile default restored\n");
    } else {
        setting = av_mallocz(sizeof(*setting));
        if (setting) {
            setting->version     = sizeof(*setting) | (1 << 16);
            setting->settingId   = PSTATE_ID;
            setting->settingType = 0; /* NVDRS_DWORD_TYPE */
            setting->current.u32 = ctx->nvapi_prev_mode;
            if (n.SetSetting(n.session, profile, setting) == NVAPI_OK &&
                n.SaveSettings(n.session) == NVAPI_OK) {
                av_log(avctx, AV_LOG_WARNING,
                       "nvjpeg2k: " NVAPI_PREFIX_OK "NVIDIA Power Mode: Restored previous power mode (%u)\n",
                       (unsigned)ctx->nvapi_prev_mode);
            }
            av_free(setting);
        }
    }

    ctx->nvapi_applied = 0;
    InterlockedExchange(&g_nvapi_applied_mode, -100);
    nvapi_close(&n);
}

static int cuda_free_device_checked(NVJPEG2KContext *ctx, CUdeviceptr ptr,
                                    const char *where)
{
    CUresult cr;

    if (!ptr)
        return 0;
    if (!ctx->fn.MemFree)
        return AVERROR(ENOSYS);
    cr = ctx->fn.MemFree(ptr);
    if (cr != CUDA_SUCCESS) {
        av_log(NULL, AV_LOG_ERROR,
               "nvjpeg2k: cuMemFree failed in %s (%d)\n", where, (int)cr);
        return AVERROR_EXTERNAL;
    }
    return 0;
}

static int cuda_free_host_checked(NVJPEG2KContext *ctx, void *ptr,
                                  const char *where)
{
    CUresult cr;

    if (!ptr)
        return 0;
    if (!ctx->fn.MemFreeHost)
        return AVERROR(ENOSYS);
    cr = ctx->fn.MemFreeHost(ptr);
    if (cr != CUDA_SUCCESS) {
        av_log(NULL, AV_LOG_ERROR,
               "nvjpeg2k: cuMemFreeHost failed in %s (%d)\n", where, (int)cr);
        return AVERROR_EXTERNAL;
    }
    return 0;
}

static int free_sysmem_packed(NVJPEG2KContext *ctx)
{
    int ret = 0;
    int r;

    if (ctx->sysmem_packed_dev) {
        r = cuda_free_device_checked(ctx, ctx->sysmem_packed_dev,
                                     "free_sysmem_packed/device");
        if (r < 0)
            ret = r;
        else {
            ctx->sysmem_packed_dev = 0;
            ctx->sysmem_packed_pitch = 0;
            ctx->sysmem_packed_size = 0;
        }
    }
    if (ctx->sysmem_packed_host) {
        r = cuda_free_host_checked(ctx, ctx->sysmem_packed_host,
                                   "free_sysmem_packed/host");
        if (r < 0)
            ret = ret < 0 ? ret : r;
        else {
            ctx->sysmem_packed_host = NULL;
            ctx->sysmem_packed_host_size = 0;
        }
    }
    return ret;
}

static int free_device_mem(NVJPEG2KContext *ctx)
{
    int ret = 0;
    int r;

    for (int i = 0; i < MAX_COMPONENTS; i++) {
        if (ctx->dev_buf[i]) {
            r = cuda_free_device_checked(ctx, ctx->dev_buf[i],
                                         "free_device_mem/device");
            if (r < 0)
                ret = ret < 0 ? ret : r;
            else {
                ctx->dev_buf[i] = 0;
                ctx->dev_buf_size[i] = 0;
                ctx->dev_pitch[i] = 0;
                ctx->dev_buf_h[i] = 0;
            }
        }
        if (ctx->host_buf[i]) {
            r = cuda_free_host_checked(ctx, ctx->host_buf[i],
                                       "free_device_mem/host");
            if (r < 0)
                ret = ret < 0 ? ret : r;
            else {
                ctx->host_buf[i] = NULL;
                ctx->host_buf_size[i] = 0;
            }
        }
    }
    r = free_sysmem_packed(ctx);
    if (r < 0)
        ret = ret < 0 ? ret : r;
    return ret;
}

static int free_device_cache(NVJPEG2KContext *ctx)
{
    int out = 0;
    int failed = 0;
    for (int i = 0; i < ctx->dev_cache_count; i++) {
        NVJPEG2KCachedBlock block = ctx->dev_cache[i];
        if (!block.ptr)
            continue;
        if (cuda_free_device_checked(ctx, (CUdeviceptr)(uintptr_t)block.ptr,
                                     "free_device_cache") < 0) {
            ctx->dev_cache[out++] = block;
            failed = 1;
        }
    }
    ctx->dev_cache_count = out;
    out = 0;
    for (int i = 0; i < ctx->dev_failed_count; i++) {
        NVJPEG2KCachedBlock block = ctx->dev_failed[i];
        if (!block.ptr)
            continue;
        if (cuda_free_device_checked(ctx, (CUdeviceptr)(uintptr_t)block.ptr,
                                     "free_device_cache/failed") < 0) {
            ctx->dev_failed[out++] = block;
            failed = 1;
        }
    }
    ctx->dev_failed_count = out;
    return failed ? AVERROR_EXTERNAL : 0;
}

static int free_pinned_cache(NVJPEG2KContext *ctx)
{
    int out = 0;
    int failed = 0;
    for (int i = 0; i < ctx->pinned_cache_count; i++) {
        NVJPEG2KCachedBlock block = ctx->pinned_cache[i];
        if (!block.ptr)
            continue;
        if (cuda_free_host_checked(ctx, block.ptr, "free_pinned_cache") < 0) {
            ctx->pinned_cache[out++] = block;
            failed = 1;
        }
    }
    ctx->pinned_cache_count = out;
    out = 0;
    for (int i = 0; i < ctx->pinned_failed_count; i++) {
        NVJPEG2KCachedBlock block = ctx->pinned_failed[i];
        if (!block.ptr)
            continue;
        if (cuda_free_host_checked(ctx, block.ptr, "free_pinned_cache/failed") < 0) {
            ctx->pinned_failed[out++] = block;
            failed = 1;
        }
    }
    ctx->pinned_failed_count = out;
    return failed ? AVERROR_EXTERNAL : 0;
}

static int retain_failed_device_free(NVJPEG2KContext *ctx, CUdeviceptr ptr,
                                     size_t size, const char *where)
{
    if (!ptr)
        return 0;
    if (ctx->dev_cache_count < NVJPEG2K_ALLOC_CACHE_SLOTS) {
        ctx->dev_cache[ctx->dev_cache_count++] =
            (NVJPEG2KCachedBlock){ (void *)(uintptr_t)ptr, size };
        return 0;
    }
    if (ctx->dev_failed_count < NVJPEG2K_ALLOC_CACHE_SLOTS) {
        ctx->dev_failed[ctx->dev_failed_count++] =
            (NVJPEG2KCachedBlock){ (void *)(uintptr_t)ptr, size };
        return 0;
    }
    av_log(NULL, AV_LOG_ERROR,
           "nvjpeg2k: unable to retain failed cuMemFree pointer in %s\n",
           where);
    return AVERROR(ENOMEM);
}

static int retain_failed_host_free(NVJPEG2KContext *ctx, void *ptr,
                                   size_t size, const char *where)
{
    if (!ptr)
        return 0;
    if (ctx->pinned_cache_count < NVJPEG2K_ALLOC_CACHE_SLOTS) {
        ctx->pinned_cache[ctx->pinned_cache_count++] =
            (NVJPEG2KCachedBlock){ ptr, size };
        return 0;
    }
    if (ctx->pinned_failed_count < NVJPEG2K_ALLOC_CACHE_SLOTS) {
        ctx->pinned_failed[ctx->pinned_failed_count++] =
            (NVJPEG2KCachedBlock){ ptr, size };
        return 0;
    }
    av_log(NULL, AV_LOG_ERROR,
           "nvjpeg2k: unable to retain failed cuMemFreeHost pointer in %s\n",
           where);
    return AVERROR(ENOMEM);
}

/* NVJ2K_PARSER_BEGIN */
static uint16_t rb16(const uint8_t *p)
{
    return ((uint16_t)p[0] << 8) | p[1];
}

static uint32_t rb32(const uint8_t *p)
{
    return ((uint32_t)p[0] << 24) | ((uint32_t)p[1] << 16) |
           ((uint32_t)p[2] << 8) | p[3];
}

static uint64_t rb64(const uint8_t *p)
{
    return ((uint64_t)rb32(p) << 32) | (uint64_t)rb32(p + 4);
}

static int is_jp2_container(const uint8_t *data, int size)
{
    return data && size >= 12 && rb32(data) == 12 &&
           memcmp(data + 4, "jP  ", 4) == 0;
}

static const uint8_t *find_jp2_box_next(const uint8_t *data, size_t size,
                                          size_t *cursor, const char type[4],
                                          size_t *payload_size)
{
    size_t off;

    if (!data || !cursor || !type || !payload_size)
        return NULL;
    *payload_size = 0;
    if (*cursor > size) {
        *cursor = size;
        return NULL;
    }
    off = *cursor;
    while (size - off >= 8) {
        size_t rem = size - off;
        uint32_t lbox = rb32(data + off);
        size_t header_len;
        size_t box_len;

        if (lbox == 1) {
            uint64_t xlbox;
            if (rem < 16)
                break;
            xlbox = rb64(data + off + 8);
            if (xlbox < 16 || xlbox > rem)
                break;
            header_len = 16;
            box_len = (size_t)xlbox;
        } else if (lbox == 0) {
            header_len = 8;
            box_len = rem;
        } else if (lbox >= 8) {
            if ((size_t)lbox > rem)
                break;
            header_len = 8;
            box_len = (size_t)lbox;
        } else {
            /* lbox in 2..7 is reserved/invalid */
            break;
        }

        off += box_len;
        if (!memcmp(data + off - box_len + 4, type, 4)) {
            *payload_size = box_len - header_len;
            *cursor = (lbox == 0) ? size : off;
            return data + off - box_len + header_len;
        }

        if (lbox == 0)
            break; /* Last box in file */
    }
    *cursor = size;
    return NULL;
}

static const uint8_t *find_jp2_box(const uint8_t *data, size_t size,
                                    const char type[4], size_t *payload_size)
{
    size_t cursor = 0;
    return find_jp2_box_next(data, size, &cursor, type, payload_size);
}

static const uint8_t *find_codestream(const uint8_t *data, int size, int *out_size)
{
    size_t payload_size;
    const uint8_t *payload;

    *out_size = data && size > 0 ? size : 0;
    if (!is_jp2_container(data, size))
        return data;

    payload = find_jp2_box(data, size, "jp2c", &payload_size);
    if (payload && payload_size) {
        *out_size = (int)payload_size;
        return payload;
    }
    return data;
}

static int attach_jp2_icc_profile(AVCodecContext *avctx, AVFrame *frame,
                                  const AVPacket *pkt)
{
    const uint8_t *header, *colr, *profile;
    size_t header_size, colr_size, profile_size, cursor = 0;
    AVFrameSideData *sd;
    int ret;

    if (!is_jp2_container(pkt->data, pkt->size))
        return 0;
    if (av_frame_get_side_data(frame, AV_FRAME_DATA_ICC_PROFILE))
        return 0;
    header = find_jp2_box(pkt->data, pkt->size, "jp2h", &header_size);
    if (!header)
        return 0;
    while ((colr = find_jp2_box_next(header, header_size, &cursor, "colr", &colr_size)) != NULL) {
        /* JP2 method 2 contains a restricted ICC profile after METH, PREC and APPROX. */
        if (colr_size < 3 + 132 || colr[0] != 2)
            continue;
        profile = colr + 3;
        profile_size = colr_size - 3;
        if (rb32(profile) != profile_size || memcmp(profile + 36, "acsp", 4) ||
            !rb32(profile + 128) || rb32(profile + 128) > (profile_size - 132) / 12)
            continue;

        ret = ff_frame_new_side_data(avctx, frame, AV_FRAME_DATA_ICC_PROFILE,
                                     profile_size, &sd);
        if (ret < 0)
            return ret;
        if (sd)
            memcpy(sd->data, profile, profile_size);
        return 0;
    }
    return 0;
}

static void parse_jp2_boxes(const uint8_t *data, int size, int *bad_jp2, AVRational *sar)
{
    const uint8_t *header, *cdef, *res, *resc;
    size_t header_size, cdef_size, res_size, resc_size, dummy;

    *bad_jp2 = 0;
    *sar = (AVRational){ 0, 1 };
    if (!is_jp2_container(data, size))
        return;

    header = find_jp2_box(data, size, "jp2h", &header_size);
    if (!header)
        return;

    if (find_jp2_box(header, header_size, "pclr", &dummy) ||
        find_jp2_box(header, header_size, "cmap", &dummy))
        *bad_jp2 = 1;

    cdef = find_jp2_box(header, header_size, "cdef", &cdef_size);
    if (cdef) {
        if (cdef_size < 2) {
            *bad_jp2 = 1;
        } else {
            uint16_t n = rb16(cdef);
            if (2 + (size_t)n * 6 > cdef_size) {
                *bad_jp2 = 1;
            } else {
                for (uint16_t k = 0; k < n; k++) {
                    uint16_t cn   = rb16(cdef + 2 + k * 6);
                    uint16_t typ  = rb16(cdef + 4 + k * 6);
                    uint16_t asoc = rb16(cdef + 6 + k * 6);
                    if (cn >= 4 || (typ != 0 && typ != 1) ||
                        (typ == 0 && asoc != cn + 1) ||
                        (typ == 1 && asoc != 0)) {
                        *bad_jp2 = 1;
                        break;
                    }
                }
            }
        }
    }

    res = find_jp2_box(header, header_size, "res ", &res_size);
    if (res) {
        resc = find_jp2_box(res, res_size, "resc", &resc_size);
        if (!resc || resc_size < 10)
            resc = find_jp2_box(res, res_size, "resd", &resc_size);
        if (resc && resc_size >= 10) {
            uint64_t vnum = rb16(resc);
            uint64_t vden = rb16(resc + 2);
            uint64_t hnum = rb16(resc + 4);
            uint64_t hden = rb16(resc + 6);
            int vexp = (int8_t)resc[8];
            int hexp = (int8_t)resc[9];
            if (vnum && vden && hnum && hden) {
                uint64_t num = vnum * hden, den = hnum * vden;
                uint64_t a = num, b = den;
                int exp = vexp - hexp;

                /* Reduce before applying powers of ten. Large exponent
                 * differences can still describe a small, exact SAR. */
                while (b) {
                    uint64_t r = a % b;
                    a = b;
                    b = r;
                }
                num /= a;
                den /= a;
                while (exp) {
                    uint64_t *scaled = exp > 0 ? &num : &den;
                    uint64_t *opposite = exp > 0 ? &den : &num;
                    uint64_t factor = 10;

                    if (*opposite % 2 == 0) {
                        *opposite /= 2;
                        factor /= 2;
                    }
                    if (*opposite % 5 == 0) {
                        *opposite /= 5;
                        factor /= 5;
                    }
                    if (*scaled > (uint64_t)INT64_MAX / factor)
                        break;
                    *scaled *= factor;
                    exp += exp > 0 ? -1 : 1;
                }
                if (!exp)
                    av_reduce(&sar->num, &sar->den,
                              (int64_t)num, (int64_t)den, INT32_MAX);
            }
        }
    }
}

static void parse_hints(const uint8_t *data, int size, int *rsiz, int *mct, int *bad_off,
                        int *bad_jp2, AVRational *jp2_sar, int *has_nlt3,
                        NVJPEG2KStreamSignature *sig)
{
    const uint8_t *cs;
    int cs_size, i, siz_ncomp = 0;
    uint8_t nlt_type_mask = 0;
    *rsiz = -1;
    *mct = -1;
    *bad_off = 0;
    *bad_jp2 = 0;
    *jp2_sar = (AVRational){ 0, 1 };
    *has_nlt3 = 0;
    if (sig)
        memset(sig, 0, sizeof(*sig));
    parse_jp2_boxes(data, size, bad_jp2, jp2_sar);
    if (sig)
        sig->bad_jp2 = (uint8_t)*bad_jp2;
    cs = find_codestream(data, size, &cs_size);
    if (cs_size < 2 || cs[0] != 0xFF || cs[1] != 0x4F)
        return;
    i = 2;
    while (i + 1 < cs_size) {
        unsigned marker;
        int len;
        if (cs[i] != 0xFF)
            return;
        while (i < cs_size && cs[i] == 0xFF)
            i++;
        if (i >= cs_size)
            return;
        marker = cs[i++];
        if (marker == 0x90 || marker == 0x93 || marker == 0xD9)
            return;
        if (i + 2 > cs_size)
            return;
        len = (cs[i] << 8) | cs[i + 1];
        if (len < 2 || i + len > cs_size)
            return;
        if (marker == 0x51 && len >= 38) {
            uint32_t x0 = rb32(cs + i + 12);
            uint32_t y0 = rb32(cs + i + 16);
            uint32_t xt0 = rb32(cs + i + 28);
            uint32_t yt0 = rb32(cs + i + 32);
            *rsiz = (cs[i + 2] << 8) | cs[i + 3];
            if (x0 || y0 || xt0 || yt0)
                *bad_off = 1;
            siz_ncomp = (cs[i + 36] << 8) | cs[i + 37];
            if (sig) {
                sig->valid = 1;
                sig->rsiz = (uint16_t)*rsiz;
                sig->width = rb32(cs + i + 4);
                sig->height = rb32(cs + i + 8);
                sig->ncomp = siz_ncomp;
                if (siz_ncomp > 0 && len >= 38 + 3) {
                    int component_count = siz_ncomp < MAX_COMPONENTS ? siz_ncomp : MAX_COMPONENTS;
                    if (len >= 38 + 3 * component_count) {
                        for (int c = 0; c < component_count; c++) {
                            uint8_t ssiz = cs[i + 38 + 3 * c];
                            sig->precision[c] = (ssiz & 0x7F) + 1;
                            sig->sgn[c] = (ssiz >> 7) & 1;
                            sig->sub_x[c] = cs[i + 39 + 3 * c];
                            sig->sub_y[c] = cs[i + 40 + 3 * c];
                        }
                    }
                }
                sig->bad_off = (uint8_t)*bad_off;
            }
        } else if (marker == 0x52 && len >= 7) {
            *mct = cs[i + 6];
        } else if (marker == 0x76 && len >= 6) {
            /* NLT marker segment (ISO/IEC 15444-2 Annex A.3.10):
             * Lnlt (2), Cnlt (2), BDnlt (1), Tnlt (1), [STnlt...]. */
            unsigned nlt_type = cs[i + 5];
            if (nlt_type < 8)
                nlt_type_mask |= (uint8_t)(1u << nlt_type);
            if (nlt_type == 3)
                *has_nlt3 = 1;
            if (sig) {
                sig->has_nlt3 = (uint8_t)*has_nlt3;
                sig->nlt_type_mask = nlt_type_mask;
            }
        }
        i += len;
    }
}
/* NVJ2K_PARSER_END */

static int container_is_yuv(AVCodecContext *avctx)
{
    switch (avctx->colorspace) {
    case AVCOL_SPC_BT709:
    case AVCOL_SPC_FCC:
    case AVCOL_SPC_BT470BG:
    case AVCOL_SPC_SMPTE170M:
    case AVCOL_SPC_SMPTE240M:
    case AVCOL_SPC_YCGCO:
    case AVCOL_SPC_BT2020_NCL:
    case AVCOL_SPC_BT2020_CL:
    case AVCOL_SPC_ICTCP:
        return 1;
    default:
        return 0;
    }
}

static int cinema_rsiz(int rsiz)
{
    int p = rsiz & 0x3fff;
    return p == AV_PROFILE_JPEG2000_DCINEMA_2K ||
           p == AV_PROFILE_JPEG2000_DCINEMA_4K;
}

static void set_dcp_color_metadata(AVFrame *frame)
{
    /* SMPTE ST 428-1 uses CIE XYZ with a 2.6 transfer characteristic.
     * FFmpeg represents the XYZ/YZX matrix with AVCOL_SPC_RGB. */
    frame->color_primaries = AVCOL_PRI_SMPTE428;
    frame->color_trc       = AVCOL_TRC_SMPTE428;
    frame->colorspace      = AVCOL_SPC_RGB;
    frame->color_range     = AVCOL_RANGE_JPEG;
    frame->chroma_location = AVCHROMA_LOC_UNSPECIFIED;
}

static enum NVColor classify_color(AVCodecContext *avctx, nvjpeg2kColorSpace_t jp2_cs,
                                   uint32_t ncomp, int prec, int rsiz, int mct,
                                   int yuv_hint)
{
    if (ncomp == 3 && prec == 12 && cinema_rsiz(rsiz))
        return NVCOL_XYZ;
    if (jp2_cs == NVJPEG2K_COLORSPACE_SRGB)
        return NVCOL_RGB;
    if (jp2_cs == NVJPEG2K_COLORSPACE_SYCC)
        return NVCOL_YUV;
    if (yuv_hint == NVJPEG2K_YUV_HINT_RGB)
        return NVCOL_RGB;
    if (yuv_hint == NVJPEG2K_YUV_HINT_CONTAINER && container_is_yuv(avctx))
        return NVCOL_YUV;
    /* Preserve the prior four-component YUVA heuristic. */
    if (ncomp == 4 && mct <= 0 && container_is_yuv(avctx))
        return NVCOL_YUV;
    /* A matrix tag does not identify raw J2K components. Follow FFmpeg's
     * native RGB default when JP2 color metadata is absent; the explicit
     * container hint remains available for known full-resolution YCbCr. */
    return NVCOL_RGB;
}

static void set_color_metadata(AVCodecContext *avctx, AVFrame *frame,
                               const AVPixFmtDescriptor *desc,
                               enum NVColor col, nvjpeg2kColorSpace_t jp2_cs,
                               uint32_t ncomp)
{
    /* 1. Digital Cinema XYZ: strictly SMPTE 428-1, ignore any conflicting avctx values */
    if (col == NVCOL_XYZ || frame->format == AV_PIX_FMT_XYZ12LE) {
        set_dcp_color_metadata(frame);
        return;
    }

    /* 2. Monochrome / Gray (1-component Gray or 2-component Gray+Alpha) */
    if (ncomp == 1 || ncomp == 2) {
        frame->colorspace      = AVCOL_SPC_UNSPECIFIED;
        frame->color_range     = (avctx->color_range != AVCOL_RANGE_UNSPECIFIED) ?
                                 avctx->color_range : AVCOL_RANGE_JPEG;
        frame->color_primaries = avctx->color_primaries;
        frame->color_trc       = (jp2_cs == NVJPEG2K_COLORSPACE_GRAY && avctx->color_trc == AVCOL_TRC_UNSPECIFIED) ?
                                 AVCOL_TRC_IEC61966_2_1 : avctx->color_trc;
        frame->chroma_location = AVCHROMA_LOC_UNSPECIFIED;
        return;
    }

    /* 3. RGB family */
    if (desc->flags & AV_PIX_FMT_FLAG_RGB) {
        frame->chroma_location = AVCHROMA_LOC_UNSPECIFIED;
        if (jp2_cs == NVJPEG2K_COLORSPACE_SRGB) {
            frame->colorspace      = AVCOL_SPC_RGB;
            frame->color_range     = (avctx->color_range != AVCOL_RANGE_UNSPECIFIED) ?
                                     avctx->color_range : AVCOL_RANGE_JPEG;
            frame->color_primaries = (avctx->color_primaries != AVCOL_PRI_UNSPECIFIED) ?
                                     avctx->color_primaries : AVCOL_PRI_BT709;
            frame->color_trc       = (avctx->color_trc != AVCOL_TRC_UNSPECIFIED) ?
                                     avctx->color_trc : AVCOL_TRC_IEC61966_2_1;
        } else {
            /* Unknown / raw J2K / not supported:
             * Do not invent display colorimetry. For colorspace, never apply a YUV matrix to RGB format. */
            frame->colorspace      = (avctx->colorspace == AVCOL_SPC_RGB) ?
                                     AVCOL_SPC_RGB : AVCOL_SPC_UNSPECIFIED;
            frame->color_range     = avctx->color_range;
            frame->color_primaries = avctx->color_primaries;
            frame->color_trc       = avctx->color_trc;
        }
        return;
    }

    /* 4. YUV / other formats */
    if (jp2_cs == NVJPEG2K_COLORSPACE_SYCC) {
        /* Per ITU-T T.800 Annex I.7.3.2: sYCC uses BT.601 matrix (SMPTE 170M), full range, BT.709 primaries, sRGB transfer */
        frame->colorspace      = (avctx->colorspace != AVCOL_SPC_UNSPECIFIED) ?
                                 avctx->colorspace : AVCOL_SPC_SMPTE170M;
        frame->color_range     = (avctx->color_range != AVCOL_RANGE_UNSPECIFIED) ?
                                 avctx->color_range : AVCOL_RANGE_JPEG;
        frame->color_primaries = (avctx->color_primaries != AVCOL_PRI_UNSPECIFIED) ?
                                 avctx->color_primaries : AVCOL_PRI_BT709;
        frame->color_trc       = (avctx->color_trc != AVCOL_TRC_UNSPECIFIED) ?
                                 avctx->color_trc : AVCOL_TRC_IEC61966_2_1;
        /* T.800 does not specify chroma sample location; never force LEFT */
        frame->chroma_location = avctx->chroma_sample_location;
    } else {
        /* Unknown / raw J2K / not supported: inherit from avctx without guessing or forcing defaults */
        frame->colorspace      = avctx->colorspace;
        frame->color_range     = avctx->color_range;
        frame->color_primaries = avctx->color_primaries;
        frame->color_trc       = avctx->color_trc;
        frame->chroma_location = avctx->chroma_sample_location;
    }
}

static enum AVPixelFormat pick_depth(int prec,
                                    enum AVPixelFormat f8, enum AVPixelFormat f10,
                                    enum AVPixelFormat f12, enum AVPixelFormat f16)
{
    if (prec <= 8)
        return f8;
    if (prec <= 10)
        return f10;
    if (prec <= 12)
        return f12 != AV_PIX_FMT_NONE ? f12 : f16;
    return f16;
}

static enum AVPixelFormat select_pixel_format(uint32_t ncomp,
                                             const nvjpeg2kImageComponentInfo_t comp[],
                                             enum NVColor col, int *plane_map)
{
    uint32_t w0, h0, w1, h1, w2, h2, w3, h3;
    int prec;

    if (ncomp < 1 || ncomp > 4)
        return AV_PIX_FMT_NONE;
    prec = comp[0].precision;
    w0 = comp[0].component_width;
    h0 = comp[0].component_height;

    if (ncomp == 1) {
        plane_map[0] = 0;
        return pick_depth(prec, AV_PIX_FMT_GRAY8, AV_PIX_FMT_GRAY10LE,
                          AV_PIX_FMT_GRAY12LE, AV_PIX_FMT_GRAY16LE);
    }

    w1 = comp[1].component_width;
    h1 = comp[1].component_height;

    if (ncomp == 2) {
        /* FFmpeg stores grayscale+alpha as interleaved YA in one plane. */
        if (w1 != w0 || h1 != h0)
            return AV_PIX_FMT_NONE;
        plane_map[0] = 0;
        plane_map[1] = 0;
        return pick_depth(prec, AV_PIX_FMT_YA8, AV_PIX_FMT_YA16LE,
                          AV_PIX_FMT_YA16LE, AV_PIX_FMT_YA16LE);
    }

    w2 = comp[2].component_width;
    h2 = comp[2].component_height;

    if (ncomp == 3 && prec == 12 && col == NVCOL_XYZ &&
        w1 == w0 && h1 == h0 && w2 == w0 && h2 == h0) {
        plane_map[0] = 0;
        plane_map[1] = 1;
        plane_map[2] = 2;
        return AV_PIX_FMT_XYZ12LE;
    }

    if (ncomp == 4) {
        w3 = comp[3].component_width;
        h3 = comp[3].component_height;
        if (w1 == w0 && h1 == h0 && w2 == w0 && h2 == h0 && w3 == w0 && h3 == h0) {
            if (col == NVCOL_YUV) {
                plane_map[0] = 0;
                plane_map[1] = 1;
                plane_map[2] = 2;
                plane_map[3] = 3;
                return pick_depth(prec, AV_PIX_FMT_YUVA444P, AV_PIX_FMT_YUVA444P10LE,
                                  AV_PIX_FMT_YUVA444P12LE, AV_PIX_FMT_YUVA444P16LE);
            }
            plane_map[0] = 2;
            plane_map[1] = 0;
            plane_map[2] = 1;
            plane_map[3] = 3;
            return pick_depth(prec, AV_PIX_FMT_GBRAP, AV_PIX_FMT_GBRAP10LE,
                              AV_PIX_FMT_GBRAP12LE, AV_PIX_FMT_GBRAP16LE);
        }
        if (w3 != w0 || h3 != h0 || w1 != w2 || h1 != h2)
            return AV_PIX_FMT_NONE;
        plane_map[0] = 0;
        plane_map[1] = 1;
        plane_map[2] = 2;
        plane_map[3] = 3;
        if (w1 == (w0 + 1) / 2 && h1 == (h0 + 1) / 2)
            return pick_depth(prec, AV_PIX_FMT_YUVA420P, AV_PIX_FMT_YUVA420P10LE,
                              AV_PIX_FMT_NONE, AV_PIX_FMT_YUVA420P16LE);
        if (w1 == (w0 + 1) / 2 && h1 == h0)
            return pick_depth(prec, AV_PIX_FMT_YUVA422P, AV_PIX_FMT_YUVA422P10LE,
                              AV_PIX_FMT_YUVA422P12LE, AV_PIX_FMT_YUVA422P16LE);
        return AV_PIX_FMT_NONE;
    }

    if (w1 != w2 || h1 != h2)
        return AV_PIX_FMT_NONE;

    if (w1 < w0 || h1 < h0 || w2 < w0 || h2 < h0) {
        plane_map[0] = 0;
        plane_map[1] = 1;
        plane_map[2] = 2;
        if (w1 == (w0 + 1) / 2 && h1 == (h0 + 1) / 2)
            return pick_depth(prec, AV_PIX_FMT_YUV420P, AV_PIX_FMT_YUV420P10LE,
                              AV_PIX_FMT_YUV420P12LE, AV_PIX_FMT_YUV420P16LE);
        if (w1 == (w0 + 1) / 2 && h1 == h0)
            return pick_depth(prec, AV_PIX_FMT_YUV422P, AV_PIX_FMT_YUV422P10LE,
                              AV_PIX_FMT_YUV422P12LE, AV_PIX_FMT_YUV422P16LE);
        if (w1 == w0 && h1 == (h0 + 1) / 2)
            return pick_depth(prec, AV_PIX_FMT_YUV440P, AV_PIX_FMT_YUV440P10LE,
                              AV_PIX_FMT_YUV440P12LE, AV_PIX_FMT_NONE);
        return AV_PIX_FMT_NONE;
    }

    if (w1 != w0 || h1 != h0)
        return AV_PIX_FMT_NONE;

    if (col == NVCOL_YUV) {
        plane_map[0] = 0;
        plane_map[1] = 1;
        plane_map[2] = 2;
        return pick_depth(prec, AV_PIX_FMT_YUV444P, AV_PIX_FMT_YUV444P10LE,
                          AV_PIX_FMT_YUV444P12LE, AV_PIX_FMT_YUV444P16LE);
    }
    plane_map[0] = 2;
    plane_map[1] = 0;
    plane_map[2] = 1;
    return pick_depth(prec, AV_PIX_FMT_GBRP, AV_PIX_FMT_GBRP10LE,
                      AV_PIX_FMT_GBRP12LE, AV_PIX_FMT_GBRP16LE);
}

static int check_components(AVCodecContext *avctx, const nvjpeg2kImageInfo_t *info,
                            const nvjpeg2kImageComponentInfo_t comp[], uint32_t ncomp)
{
    int prec;
    if (ncomp < 1 || ncomp > 4) {
        av_log(avctx, AV_LOG_WARNING,
               "nvjpeg2k: unsupported component count %u\n", ncomp);
        return AVERROR_PATCHWELCOME;
    }
    if (!info->image_width || !info->image_height)
        return AVERROR_INVALIDDATA;
    prec = comp[0].precision;
    if (prec < 1 || prec > 16 || comp[0].sgn) {
        av_log(avctx, AV_LOG_WARNING,
               "nvjpeg2k: unsupported precision %d sgn %u\n", prec, comp[0].sgn);
        return AVERROR_PATCHWELCOME;
    }
    if (comp[0].component_width != info->image_width ||
        comp[0].component_height != info->image_height)
        return AVERROR_PATCHWELCOME;
    for (uint32_t c = 0; c < ncomp; c++) {
        if (!comp[c].component_width || !comp[c].component_height)
            return AVERROR_INVALIDDATA;
        if (comp[c].sgn || comp[c].precision != prec) {
            av_log(avctx, AV_LOG_WARNING,
                   "nvjpeg2k: component %u precision/sign differs\n", c);
            return AVERROR_PATCHWELCOME;
        }
    }
    return 0;
}

static int ensure_buffers(AVCodecContext *avctx, NVJPEG2KContext *ctx,
                          const nvjpeg2kImageComponentInfo_t comp[],
                          uint32_t ncomp, int bpp, int need_host_buffers)
{
    CUdeviceptr new_dev[MAX_COMPONENTS] = { 0 };
    size_t new_pitch[MAX_COMPONENTS] = { 0 };
    size_t new_dev_size[MAX_COMPONENTS] = { 0 };
    size_t new_dev_h[MAX_COMPONENTS] = { 0 };
    void *new_host[MAX_COMPONENTS] = { NULL };
    size_t new_host_size[MAX_COMPONENTS] = { 0 };
    int needs_new_dev[MAX_COMPONENTS] = { 0 };
    int needs_new_host[MAX_COMPONENTS] = { 0 };
    int ret = 0;

    for (uint32_t c = 0; c < ncomp; c++) {
        uint32_t w = comp[c].component_width;
        uint32_t h = comp[c].component_height;
        size_t width_bytes;
        size_t pitch = 0;
        size_t total = 0;
        size_t needed_host;

        if (!w || !h || (size_t)bpp > SIZE_MAX / w) {
            ret = AVERROR(EINVAL);
            goto fail;
        }
        width_bytes = (size_t)w * (size_t)bpp;
        if (width_bytes > SIZE_MAX / 4) {
            ret = AVERROR(ENOMEM);
            goto fail;
        }

        /* Check if existing dev_buf can be reused */
        if (ctx->dev_buf[c] && width_bytes <= ctx->dev_pitch[c] &&
            (size_t)h <= ctx->dev_buf_h[c]) {
            needs_new_dev[c] = 0;
            pitch = ctx->dev_pitch[c];
        } else {
            CUdeviceptr dev = 0;
            CUresult cr;

            needs_new_dev[c] = 1;
            if (ctx->fn.MemAllocPitch) {
                cr = ctx->fn.MemAllocPitch(&dev, &pitch, width_bytes, h, 4);
                if (cr != CUDA_SUCCESS || !dev || pitch < width_bytes) {
                    if (dev && cuda_free_device_checked(ctx, dev,
                                                        "ensure_buffers/invalid_pitch") < 0)
                        retain_failed_device_free(ctx, dev, 0,
                                                  "ensure_buffers/invalid_pitch");
                    dev = 0;
                }
            }
            if (!dev) {
                pitch = (width_bytes + 255u) & ~(size_t)255;
                if (pitch < width_bytes || pitch > SIZE_MAX / h) {
                    ret = AVERROR(ENOMEM);
                    goto fail;
                }
                total = pitch * (size_t)h;
                if (!ctx->fn.MemAlloc) {
                    ret = AVERROR(ENOSYS);
                    goto fail;
                }
                cr = ctx->fn.MemAlloc(&dev, total);
                if (cr != CUDA_SUCCESS || !dev) {
                    av_log(avctx, AV_LOG_ERROR,
                           "nvjpeg2k: cuMemAlloc failed (%d)\n", (int)cr);
                    ret = AVERROR(ENOMEM);
                    goto fail;
                }
            } else {
                if (pitch > SIZE_MAX / h) {
                    if (cuda_free_device_checked(ctx, dev,
                                                "ensure_buffers/pitch_overflow") < 0)
                        retain_failed_device_free(ctx, dev, total,
                                                  "ensure_buffers/pitch_overflow");
                    ret = AVERROR(ENOMEM);
                    goto fail;
                }
                total = pitch * (size_t)h;
            }

            new_dev[c] = dev;
            new_pitch[c] = pitch;
            new_dev_size[c] = total;
            new_dev_h[c] = h;
        }

        if (need_host_buffers) {
            /* Check host buffer requirements only for the system-memory path. */
            if (pitch > SIZE_MAX / h) {
                ret = AVERROR(ENOMEM);
                goto fail;
            }
            needed_host = pitch * (size_t)h;

            if (ctx->host_buf[c] && ctx->host_buf_size[c] >= needed_host) {
                needs_new_host[c] = 0;
            } else {
                void *host = NULL;
                CUresult cr;

                needs_new_host[c] = 1;
                if (!ctx->fn.MemAllocHost) {
                    ret = AVERROR(ENOSYS);
                    goto fail;
                }
                cr = ctx->fn.MemAllocHost(&host, needed_host);
                if (cr != CUDA_SUCCESS || !host) {
                    av_log(avctx, AV_LOG_ERROR,
                           "nvjpeg2k: cuMemAllocHost failed (%d)\n", (int)cr);
                    ret = AVERROR(ENOMEM);
                    goto fail;
                }
                new_host[c] = host;
                new_host_size[c] = needed_host;
            }
        }
    }

    /* All allocations succeeded! Commit new buffers and free superseded ones. */
    for (uint32_t c = 0; c < ncomp; c++) {
        if (needs_new_dev[c]) {
            if (ctx->dev_buf[c]) {
                ret = cuda_free_device_checked(ctx, ctx->dev_buf[c],
                                               "ensure_buffers/replace_device");
                if (ret < 0)
                    goto fail;
            }
            ctx->dev_buf[c] = new_dev[c];
            new_dev[c] = 0;
            ctx->dev_pitch[c] = new_pitch[c];
            ctx->dev_buf_size[c] = new_dev_size[c];
            ctx->dev_buf_h[c] = new_dev_h[c];
        }
        if (needs_new_host[c]) {
            if (ctx->host_buf[c]) {
                ret = cuda_free_host_checked(ctx, ctx->host_buf[c],
                                             "ensure_buffers/replace_host");
                if (ret < 0)
                    goto fail;
            }
            ctx->host_buf[c] = new_host[c];
            new_host[c] = NULL;
            ctx->host_buf_size[c] = new_host_size[c];
        }
    }

    /* Free unused components if ncomp decreased */
    for (uint32_t c = ncomp; c < MAX_COMPONENTS; c++) {
        if (ctx->dev_buf[c]) {
            ret = cuda_free_device_checked(ctx, ctx->dev_buf[c],
                                           "ensure_buffers/shrink_device");
            if (ret < 0)
                goto fail;
            ctx->dev_buf[c] = 0;
            ctx->dev_buf_size[c] = 0;
            ctx->dev_pitch[c] = 0;
            ctx->dev_buf_h[c] = 0;
        }
        if (ctx->host_buf[c]) {
            ret = cuda_free_host_checked(ctx, ctx->host_buf[c],
                                         "ensure_buffers/shrink_host");
            if (ret < 0)
                goto fail;
            ctx->host_buf[c] = NULL;
            ctx->host_buf_size[c] = 0;
        }
    }

    return 0;

fail:
    /* Clean up any freshly allocated replacement buffers; keep old ones intact */
    for (int i = 0; i < MAX_COMPONENTS; i++) {
        if (new_dev[i]) {
            if (cuda_free_device_checked(ctx, new_dev[i],
                                         "ensure_buffers/rollback_device") < 0)
                retain_failed_device_free(ctx, new_dev[i], new_dev_size[i],
                                          "ensure_buffers/rollback_device");
            new_dev[i] = 0;
        }
        if (new_host[i]) {
            if (cuda_free_host_checked(ctx, new_host[i],
                                       "ensure_buffers/rollback_host") < 0)
                retain_failed_host_free(ctx, new_host[i], new_host_size[i],
                                        "ensure_buffers/rollback_host");
            new_host[i] = NULL;
        }
    }
    return ret;
}

/* Apply the same full-range mapping to the native decoder's packed gray,
 * gray-alpha and RGB output for unambiguous unsigned codestreams. */
static int normalize_sw_samples(AVCodecContext *avctx, AVFrame *frame,
                                const NVJPEG2KStreamSignature *sig)
{
    const AVPixFmtDescriptor *desc = av_pix_fmt_desc_get(frame->format);
    int depth, prec, shift, ret, ncomp = sig->ncomp;
    uint32_t src_max, dst_max;

    if (!sig->valid || ncomp < 1 || ncomp > 4 || sig->bad_jp2 ||
        sig->nlt_type_mask || !desc || desc->nb_components != ncomp ||
        (desc->flags & (AV_PIX_FMT_FLAG_PAL | AV_PIX_FMT_FLAG_BITSTREAM |
                        AV_PIX_FMT_FLAG_HWACCEL | AV_PIX_FMT_FLAG_BE)) ||
        (ncomp > 2 && !(desc->flags & AV_PIX_FMT_FLAG_RGB)))
        return 0;
    depth = desc->comp[0].depth;
    prec = sig->precision[0];
    if ((depth != 8 && depth != 16) || prec < 1 || prec >= depth)
        return 0;
    for (int c = 0; c < ncomp; c++)
        if (sig->sgn[c] || sig->precision[c] != prec ||
            desc->comp[c].depth != depth || desc->comp[c].shift)
            return 0;
    if (avctx->color_range == AVCOL_RANGE_MPEG && ncomp != 2 && ncomp != 4)
        return 0;
    ret = av_frame_make_writable(frame);
    if (ret < 0)
        return ret;
    /* Native YA16 stores intermediate-precision samples unshifted; RGB48,
     * RGBA64 and GRAY16 are left-aligned to sixteen bits. */
    shift = frame->format == AV_PIX_FMT_YA16LE ? 0 : depth - prec;
    src_max = (1u << prec) - 1;
    dst_max = (1u << depth) - 1;
    for (int c = 0; c < ncomp; c++) {
        const AVComponentDescriptor *comp = &desc->comp[c];
        int alpha = (desc->flags & AV_PIX_FMT_FLAG_ALPHA) && c == ncomp - 1;
        if (!alpha && avctx->color_range == AVCOL_RANGE_MPEG)
            continue;
        for (int y = 0; y < frame->height; y++) {
            uint8_t *row = frame->data[comp->plane] +
                           (ptrdiff_t)y * frame->linesize[comp->plane] + comp->offset;
            for (int x = 0; x < frame->width; x++) {
                uint8_t *p = row + (ptrdiff_t)x * comp->step;
                uint32_t v = (depth == 8 ? *p : AV_RL16(p)) >> shift;
                v = ((v & src_max) * dst_max + src_max / 2) / src_max;
                if (depth == 8)
                    *p = v;
                else
                    AV_WL16(p, v);
            }
        }
    }
    return 0;
}

static int sw_fallback(AVCodecContext *avctx, NVJPEG2KContext *ctx,
                       AVFrame *frame, int *got_frame, AVPacket *avpkt,
                       const NVJPEG2KStreamSignature *sig)
{
    const AVCodec *codec;
    int ret;

    *got_frame = 0;
    if (!ctx->setup_finished)
        av_buffer_unref(&avctx->hw_frames_ctx);

    if (!ctx->sw) {
        codec = avcodec_find_decoder_by_name("jpeg2000");
        if (!codec)
            return AVERROR_DECODER_NOT_FOUND;
        ctx->sw = avcodec_alloc_context3(codec);
        if (!ctx->sw)
            return AVERROR(ENOMEM);
        ctx->sw->flags = avctx->flags;
        ctx->sw->flags2 = avctx->flags2;
        ctx->sw->err_recognition = avctx->err_recognition;
        ctx->sw->skip_frame = avctx->skip_frame;
        ctx->sw->width = avctx->width;
        ctx->sw->height = avctx->height;
        ctx->sw->pix_fmt = AV_PIX_FMT_NONE;
        ctx->sw->profile = avctx->profile;
        ctx->sw->color_primaries = avctx->color_primaries;
        ctx->sw->color_trc = avctx->color_trc;
        ctx->sw->colorspace = avctx->colorspace;
        ctx->sw->color_range = avctx->color_range;
        ctx->sw->chroma_sample_location = avctx->chroma_sample_location;
        ctx->sw->pkt_timebase = avctx->pkt_timebase;
        ctx->sw->max_pixels = avctx->max_pixels;
        ctx->sw->thread_type = FF_THREAD_SLICE;
        if (avctx->active_thread_type & FF_THREAD_FRAME)
            ctx->sw->thread_count = 1;
        else
            ctx->sw->thread_count = avctx->thread_count > 0 ? avctx->thread_count : 0;
        ret = avcodec_open2(ctx->sw, codec, NULL);
        if (ret < 0) {
            avcodec_free_context(&ctx->sw);
            return ret;
        }
        av_log(avctx, AV_LOG_INFO,
               "nvjpeg2k: stream is not supported on the GPU, using software jpeg2000\n");
    }

    /* A decoder instance can switch between stream signatures.  Keep the
     * fallback context's metadata synchronized for every packet, not only
     * when the software decoder is first allocated. */
    ctx->sw->profile = avctx->profile;
    ctx->sw->color_primaries = avctx->color_primaries;
    ctx->sw->color_trc = avctx->color_trc;
    ctx->sw->colorspace = avctx->colorspace;
    ctx->sw->color_range = avctx->color_range;
    ctx->sw->chroma_sample_location = avctx->chroma_sample_location;
    ctx->sw->err_recognition = avctx->err_recognition;
    ctx->sw->skip_frame = avctx->skip_frame;

    av_frame_unref(frame);
    ret = avcodec_send_packet(ctx->sw, avpkt);
    if (ret < 0)
        return ret;
    ret = avcodec_receive_frame(ctx->sw, frame);
    if (ret == AVERROR(EAGAIN))
        return avpkt->size;
    if (ret < 0)
        return ret;
    ret = normalize_sw_samples(avctx, frame, sig);
    if (ret < 0)
        return ret;
    if (frame->format == AV_PIX_FMT_XYZ12LE)
        set_dcp_color_metadata(frame);

    ret = ff_attach_decode_data(avctx, frame);
    if (ret < 0)
        return ret;

    if (ctx->setup_finished) {
        ctx->late_fallback_frame = 1;
        ctx->late_pix_fmt = frame->format;
        ctx->late_width = frame->width;
        ctx->late_height = frame->height;
        ctx->late_profile = ctx->sw->profile;
        ctx->late_bits_per_raw_sample = ctx->sw->bits_per_raw_sample;
    } else {
        avctx->pix_fmt = frame->format;
        avctx->width = frame->width;
        avctx->height = frame->height;
        avctx->profile = ctx->sw->profile;
        avctx->bits_per_raw_sample = ctx->sw->bits_per_raw_sample;
    }

    *got_frame = 1;
    return avpkt->size;
}

static int pack_plane(const AVPixFmtDescriptor *desc, AVFrame *frame,
                      int plane, const void *src, size_t src_pitch, int bpp,
                      uint32_t W, uint32_t H, int prec, int normalize,
                      int *used_nt)
{
    int pw, ph, depth, dst_b, cw = 0, ch = 0;
    uint8_t *dst;
    int dstride;
    int ret;

    if (plane < 0 || plane >= desc->nb_components || !frame->data[plane])
        return AVERROR_INVALIDDATA;
    if (!(desc->flags & AV_PIX_FMT_FLAG_RGB) && plane > 0 && plane < 3) {
        cw = desc->log2_chroma_w;
        ch = desc->log2_chroma_h;
    }
    pw = AV_CEIL_RSHIFT(frame->width, cw);
    ph = AV_CEIL_RSHIFT(frame->height, ch);
    if ((int)W != pw || (int)H != ph)
        return AVERROR_PATCHWELCOME;
    depth = desc->comp[plane].depth;
    dst_b = depth > 8 ? 2 : 1;
    dst = frame->data[plane];
    dstride = frame->linesize[plane];
    if (normalize && depth > prec) {
        uint32_t src_max;
        uint32_t dst_max;

        if (!src || !W || !H || (bpp != 1 && bpp != 2) ||
            (dst_b != 1 && dst_b != 2) || prec < 1 || prec > 16 ||
            depth < 1 || depth > 16 || dstride < 0 ||
            W > SIZE_MAX / (size_t)bpp || W > SIZE_MAX / (size_t)dst_b ||
            (size_t)dstride < (size_t)W * (size_t)dst_b ||
            src_pitch < (size_t)W * (size_t)bpp ||
            (H > 1 && (src_pitch > SIZE_MAX / (H - 1) ||
                       (size_t)dstride > SIZE_MAX / (H - 1))))
            return AVERROR_PATCHWELCOME;
        src_max = (1u << prec) - 1;
        dst_max = (1u << depth) - 1;
        for (uint32_t y = 0; y < H; y++) {
            const uint8_t *s = (const uint8_t *)src + (size_t)y * src_pitch;
            uint8_t *d = dst + (size_t)y * (size_t)dstride;
            for (uint32_t x = 0; x < W; x++) {
                uint32_t v = bpp == 1 ? s[x] : AV_RL16(s + (size_t)x * 2u);
                v = ((v & src_max) * dst_max + src_max / 2) / src_max;
                if (dst_b == 1)
                    d[x] = (uint8_t)v;
                else
                    AV_WL16(d + (size_t)x * 2u, (uint16_t)v);
            }
        }
        ret = 0;
    } else {
        ret = nvjpeg2k_pack_plane_data_nofence(dst, dstride, src, src_pitch, bpp, dst_b,
                                               W, H, depth, prec, av_get_cpu_flags(),
                                               used_nt);
    }
    return ret < 0 ? AVERROR_PATCHWELCOME : 0;
}

static int pack_frame(AVCodecContext *avctx, NVJPEG2KContext *ctx, AVFrame *frame,
                      enum AVPixelFormat pix_fmt, const int *plane_map, uint32_t ncomp,
                      const nvjpeg2kImageComponentInfo_t comp[], int bpp,
                      enum NVColor col, nvjpeg2kColorSpace_t jp2_cs)
{
    const AVPixFmtDescriptor *desc = av_pix_fmt_desc_get(pix_fmt);
    int ret;

    if (!desc)
        return AVERROR_INVALIDDATA;
    if (pix_fmt == AV_PIX_FMT_XYZ12LE) {
        uint32_t W = comp[0].component_width;
        uint32_t H = comp[0].component_height;
        int dstride = frame->linesize[0];
        if ((int)W != frame->width || (int)H != frame->height || !frame->data[0])
            return AVERROR_PATCHWELCOME;
        ret = nvjpeg2k_pack_xyz12le(frame->data[0], dstride,
                                    ctx->host_buf[0], ctx->dev_pitch[0],
                                    ctx->host_buf[1], ctx->dev_pitch[1],
                                    ctx->host_buf[2], ctx->dev_pitch[2],
                                    W, H, av_get_cpu_flags());
        if (ret < 0)
            return AVERROR_PATCHWELCOME;
        set_color_metadata(avctx, frame, desc, col, jp2_cs, ncomp);
        return 0;
    }
    if (pix_fmt == AV_PIX_FMT_YA8 || pix_fmt == AV_PIX_FMT_YA16LE) {
        uint32_t W = comp[0].component_width;
        uint32_t H = comp[0].component_height;
        if (ncomp != 2 || W != (uint32_t)frame->width ||
            H != (uint32_t)frame->height ||
            comp[1].component_width != W || comp[1].component_height != H ||
            !frame->data[0])
            return AVERROR_PATCHWELCOME;
        ret = nvjpeg2k_pack_ya_data(frame->data[0], frame->linesize[0],
                                    ctx->host_buf[0], ctx->dev_pitch[0],
                                    ctx->host_buf[1], ctx->dev_pitch[1],
                                    bpp, W, H, desc->comp[0].depth,
                                    comp[0].precision,
                                    (avctx->color_range != AVCOL_RANGE_MPEG ? 1 : 0) | 2);
        if (ret < 0)
            return AVERROR_PATCHWELCOME;
        set_color_metadata(avctx, frame, desc, col, jp2_cs, ncomp);
        return 0;
    }

    int used_nt = 0;
    for (uint32_t c = 0; c < ncomp; c++) {
        ret = pack_plane(desc, frame, plane_map[c], ctx->host_buf[c],
                         ctx->dev_pitch[c], bpp,
                         comp[c].component_width, comp[c].component_height,
                         comp[c].precision,
                         ((ncomp == 1 || (desc->flags & AV_PIX_FMT_FLAG_RGB)) &&
                          avctx->color_range != AVCOL_RANGE_MPEG) ||
                         (ncomp == 4 && c == 3), &used_nt);
        if (ret < 0) {
            if (used_nt)
                nvjpeg2k_sfence();
            return ret;
        }
    }
    if (used_nt)
        nvjpeg2k_sfence();
    set_color_metadata(avctx, frame, desc, col, jp2_cs, ncomp);
    return 0;
}

static size_t nvjpeg2k_round_alloc_size(size_t size)
{
    size_t align;
    if (!size)
        return 0;
    align = size >= 65536u ? 65536u : 4096u;
    if (size > SIZE_MAX - (align - 1u))
        return size;
    return (size + (align - 1u)) & ~(align - 1u);
}

static int nv_cache_take_best_fit(NVJPEG2KCachedBlock *cache, int *count,
                                  size_t size, void **ptr)
{
    int best = -1;
    size_t best_size = 0;

    for (int i = 0; i < *count; i++) {
        size_t bsz = cache[i].size;
        if (bsz >= size && bsz / 2 <= size) {
            if (best < 0 || bsz < best_size) {
                best = i;
                best_size = bsz;
            }
        }
    }
    if (best < 0)
        return 0;
    *ptr = cache[best].ptr;
    cache[best] = cache[--(*count)];
    return 1;
}

static int nv_cache_find_smallest(const NVJPEG2KCachedBlock *cache, int count,
                                  int *index, size_t *size)
{
    int min_idx = 0;
    size_t min_size;

    if (count <= 0)
        return 0;
    min_size = cache[0].size;
    for (int i = 1; i < count; i++) {
        if (cache[i].size < min_size) {
            min_size = cache[i].size;
            min_idx = i;
        }
    }
    if (index)
        *index = min_idx;
    if (size)
        *size = min_size;
    return 1;
}

static int nv_dev_malloc(void *opaque, void **ptr, size_t size, void *stream)
{
    NVJPEG2KContext *ctx = opaque;
    CUdeviceptr dptr = 0;
    size_t alloc_size;
    (void)stream;
    if (nv_cache_take_best_fit(ctx->dev_cache, &ctx->dev_cache_count, size, ptr))
        return 0;
    alloc_size = nvjpeg2k_round_alloc_size(size);
    if (!ctx->fn.MemAlloc || ctx->fn.MemAlloc(&dptr, alloc_size) != CUDA_SUCCESS)
        return -1;
    *ptr = (void *)(uintptr_t)dptr;
    return 0;
}

static int nv_dev_free(void *opaque, void *ptr, size_t size, void *stream)
{
    NVJPEG2KContext *ctx = opaque;
    size_t rounded = nvjpeg2k_round_alloc_size(size);
    int min_idx;
    size_t min_size;
    CUresult cr;
    (void)stream;
    if (!ptr)
        return 0;
    if (ctx->dev_cache_count < NVJPEG2K_ALLOC_CACHE_SLOTS) {
        ctx->dev_cache[ctx->dev_cache_count++] = (NVJPEG2KCachedBlock){ ptr, rounded };
        return 0;
    }
    if (!nv_cache_find_smallest(ctx->dev_cache, ctx->dev_cache_count,
                                &min_idx, &min_size))
        return -1;
    if (rounded <= min_size) {
        cr = ctx->fn.MemFree ?
             ctx->fn.MemFree((CUdeviceptr)(uintptr_t)ptr) : (CUresult)-1;
        if (cr != CUDA_SUCCESS)
            retain_failed_device_free(ctx, (CUdeviceptr)(uintptr_t)ptr, rounded,
                                      "nv_dev_free/direct");
        return cr == CUDA_SUCCESS ? 0 : -1;
    }
    cr = ctx->fn.MemFree ?
         ctx->fn.MemFree((CUdeviceptr)(uintptr_t)ctx->dev_cache[min_idx].ptr) :
         (CUresult)-1;
    if (cr != CUDA_SUCCESS) {
        retain_failed_device_free(ctx, (CUdeviceptr)(uintptr_t)ptr, rounded,
                                  "nv_dev_free/evict");
        return -1;
    }
    ctx->dev_cache[min_idx] = (NVJPEG2KCachedBlock){ ptr, rounded };
    return 0;
}

static int nv_pinned_malloc(void *opaque, void **ptr, size_t size, void *stream)
{
    NVJPEG2KContext *ctx = opaque;
    size_t alloc_size;
    (void)stream;
    if (nv_cache_take_best_fit(ctx->pinned_cache, &ctx->pinned_cache_count, size, ptr))
        return 0;
    alloc_size = nvjpeg2k_round_alloc_size(size);
    if (!ctx->fn.MemAllocHost || ctx->fn.MemAllocHost(ptr, alloc_size) != CUDA_SUCCESS)
        return -1;
    return 0;
}

static int nv_pinned_free(void *opaque, void *ptr, size_t size, void *stream)
{
    NVJPEG2KContext *ctx = opaque;
    size_t rounded = nvjpeg2k_round_alloc_size(size);
    int min_idx;
    size_t min_size;
    CUresult cr;
    (void)stream;
    if (!ptr)
        return 0;
    if (ctx->pinned_cache_count < NVJPEG2K_ALLOC_CACHE_SLOTS) {
        ctx->pinned_cache[ctx->pinned_cache_count++] =
            (NVJPEG2KCachedBlock){ ptr, rounded };
        return 0;
    }
    if (!nv_cache_find_smallest(ctx->pinned_cache, ctx->pinned_cache_count,
                                &min_idx, &min_size))
        return -1;
    if (rounded <= min_size) {
        cr = ctx->fn.MemFreeHost ? ctx->fn.MemFreeHost(ptr) : (CUresult)-1;
        if (cr != CUDA_SUCCESS)
            retain_failed_host_free(ctx, ptr, rounded, "nv_pinned_free/direct");
        return cr == CUDA_SUCCESS ? 0 : -1;
    }
    cr = ctx->fn.MemFreeHost ? ctx->fn.MemFreeHost(ctx->pinned_cache[min_idx].ptr) :
         (CUresult)-1;
    if (cr != CUDA_SUCCESS) {
        retain_failed_host_free(ctx, ptr, rounded, "nv_pinned_free/evict");
        return -1;
    }
    ctx->pinned_cache[min_idx] = (NVJPEG2KCachedBlock){ ptr, rounded };
    return 0;
}

static av_cold int nvjpeg2k_decode_init(AVCodecContext *avctx)
{
    NVJPEG2KContext *ctx = avctx->priv_data;
    int ret;
    nvjpeg2kStatus_t st;
    CUresult cr;
    CUcontext saved = NULL;
    int major = -1, minor = -1, patch = -1;
    int switched = -1;

    ret = nvjpeg2k_thread_state_init(ctx);
    if (ret < 0)
        return ret;

    ctx->nvjpeg2k_dll = load_nvjpeg_dll();
    if (!ctx->nvjpeg2k_dll) {
        av_log(avctx, AV_LOG_INFO,
               "nvjpeg2k: nvjpeg2k_0.dll not found\n");
        return AVERROR_DECODER_NOT_FOUND;
    }
    ctx->nvcuda_dll = LoadLibraryExW(L"nvcuda.dll", NULL, LOAD_LIBRARY_SEARCH_SYSTEM32);
    if (!ctx->nvcuda_dll) {
        av_log(avctx, AV_LOG_INFO, "nvjpeg2k: nvcuda.dll not found\n");
        return AVERROR_DECODER_NOT_FOUND;
    }

    LOAD_SYM(ctx->nvjpeg2k_dll, "nvjpeg2k_0.dll", CreateSimple, "nvjpeg2kCreateSimple");
    LOAD_SYM(ctx->nvjpeg2k_dll, "nvjpeg2k_0.dll", Destroy, "nvjpeg2kDestroy");
    LOAD_SYM(ctx->nvjpeg2k_dll, "nvjpeg2k_0.dll", DecodeStateCreate, "nvjpeg2kDecodeStateCreate");
    LOAD_SYM(ctx->nvjpeg2k_dll, "nvjpeg2k_0.dll", DecodeStateDestroy, "nvjpeg2kDecodeStateDestroy");
    LOAD_SYM(ctx->nvjpeg2k_dll, "nvjpeg2k_0.dll", StreamCreate, "nvjpeg2kStreamCreate");
    LOAD_SYM(ctx->nvjpeg2k_dll, "nvjpeg2k_0.dll", StreamDestroy, "nvjpeg2kStreamDestroy");
    LOAD_SYM(ctx->nvjpeg2k_dll, "nvjpeg2k_0.dll", StreamParse, "nvjpeg2kStreamParse");
    LOAD_SYM(ctx->nvjpeg2k_dll, "nvjpeg2k_0.dll", StreamGetImageInfo, "nvjpeg2kStreamGetImageInfo");
    LOAD_SYM(ctx->nvjpeg2k_dll, "nvjpeg2k_0.dll", StreamGetImageComponentInfo, "nvjpeg2kStreamGetImageComponentInfo");
    LOAD_SYM(ctx->nvjpeg2k_dll, "nvjpeg2k_0.dll", Decode, "nvjpeg2kDecode");
    LOAD_SYM(ctx->nvjpeg2k_dll, "nvjpeg2k_0.dll", GetProperty, "nvjpeg2kGetProperty");
    LOAD_SYM(ctx->nvjpeg2k_dll, "nvjpeg2k_0.dll", StreamGetColorSpace, "nvjpeg2kStreamGetColorSpace");
    load_sym(avctx, ctx->nvjpeg2k_dll, "nvjpeg2k_0.dll",
             "nvjpeg2kCreateV2", (void **)&ctx->fn.CreateV2);
    load_sym(avctx, ctx->nvjpeg2k_dll, "nvjpeg2k_0.dll",
             "nvjpeg2kStreamGetComponentNLTInfo",
             (void **)&ctx->fn.StreamGetComponentNLTInfo);

    LOAD_SYM(ctx->nvcuda_dll, "nvcuda.dll", Init, "cuInit");
    LOAD_SYM(ctx->nvcuda_dll, "nvcuda.dll", DeviceGet, "cuDeviceGet");
    LOAD_SYM(ctx->nvcuda_dll, "nvcuda.dll", PrimaryCtxRetain, "cuDevicePrimaryCtxRetain");
    LOAD_SYM(ctx->nvcuda_dll, "nvcuda.dll", PrimaryCtxRelease, "cuDevicePrimaryCtxRelease_v2");
    load_sym(avctx, ctx->nvcuda_dll, "nvcuda.dll",
             "cuDevicePrimaryCtxSetFlags_v2", (void **)&ctx->fn.PrimaryCtxSetFlags);
    LOAD_SYM(ctx->nvcuda_dll, "nvcuda.dll", CtxGetCurrent, "cuCtxGetCurrent");
    LOAD_SYM(ctx->nvcuda_dll, "nvcuda.dll", CtxSetCurrent, "cuCtxSetCurrent");
    LOAD_SYM(ctx->nvcuda_dll, "nvcuda.dll", MemAlloc, "cuMemAlloc_v2");
    LOAD_SYM(ctx->nvcuda_dll, "nvcuda.dll", MemAllocPitch, "cuMemAllocPitch_v2");
    LOAD_SYM(ctx->nvcuda_dll, "nvcuda.dll", MemFree, "cuMemFree_v2");
    LOAD_SYM(ctx->nvcuda_dll, "nvcuda.dll", MemAllocHost, "cuMemAllocHost_v2");
    LOAD_SYM(ctx->nvcuda_dll, "nvcuda.dll", MemFreeHost, "cuMemFreeHost");
    LOAD_SYM(ctx->nvcuda_dll, "nvcuda.dll", MemcpyDtoHAsync, "cuMemcpyDtoHAsync_v2");
    LOAD_SYM(ctx->nvcuda_dll, "nvcuda.dll", CtxSynchronize, "cuCtxSynchronize");
    load_sym(avctx, ctx->nvcuda_dll, "nvcuda.dll",
             "cuStreamCreate", (void **)&ctx->fn.StreamCreateCU);
    load_sym(avctx, ctx->nvcuda_dll, "nvcuda.dll",
             "cuStreamDestroy_v2", (void **)&ctx->fn.StreamDestroyCU);
    load_sym(avctx, ctx->nvcuda_dll, "nvcuda.dll",
             "cuStreamSynchronize", (void **)&ctx->fn.StreamSynchronize);
    load_sym(avctx, ctx->nvcuda_dll, "nvcuda.dll",
             "cuEventCreate", (void **)&ctx->fn.EventCreate);
    load_sym(avctx, ctx->nvcuda_dll, "nvcuda.dll",
             "cuEventDestroy_v2", (void **)&ctx->fn.EventDestroy);
    load_sym(avctx, ctx->nvcuda_dll, "nvcuda.dll",
             "cuEventRecord", (void **)&ctx->fn.EventRecord);
    load_sym(avctx, ctx->nvcuda_dll, "nvcuda.dll",
             "cuEventSynchronize", (void **)&ctx->fn.EventSynchronize);
    load_sym(avctx, ctx->nvcuda_dll, "nvcuda.dll", "cuModuleLoadData", (void **)&ctx->fn.ModuleLoadData);
    load_sym(avctx, ctx->nvcuda_dll, "nvcuda.dll", "cuModuleGetFunction", (void **)&ctx->fn.ModuleGetFunction);
    load_sym(avctx, ctx->nvcuda_dll, "nvcuda.dll", "cuModuleUnload", (void **)&ctx->fn.ModuleUnload);
    load_sym(avctx, ctx->nvcuda_dll, "nvcuda.dll", "cuLaunchKernel", (void **)&ctx->fn.LaunchKernel);

    if (ctx->fn.GetProperty(NVJPEG2K_LIBRARY_MAJOR_VERSION, &major) != NVJPEG2K_STATUS_SUCCESS ||
        ctx->fn.GetProperty(NVJPEG2K_LIBRARY_MINOR_VERSION, &minor) != NVJPEG2K_STATUS_SUCCESS ||
        ctx->fn.GetProperty(NVJPEG2K_LIBRARY_PATCH_LEVEL, &patch) != NVJPEG2K_STATUS_SUCCESS ||
        major < 0 || minor < 0 || major > 32 || minor > 99 ||
        (major == 0 && minor < 8)) {
        av_log(avctx, AV_LOG_INFO,
               "nvjpeg2k: need nvJPEG2000 >= 0.8, got %d.%d.%d\n", major, minor, patch);
        return AVERROR_DECODER_NOT_FOUND;
    }

    /* Set the power mode BEFORE this process creates its CUDA context, so the
     * driver sees the profile as early as possible. */
    nvapi_apply_pstate(avctx, ctx, ctx->nvapi_pstate_mode);

    cr = ctx->fn.Init(0);
    if (cr != CUDA_SUCCESS) {
        av_log(avctx, AV_LOG_ERROR, "nvjpeg2k: cuInit failed (%d)\n", (int)cr);
        return AVERROR_EXTERNAL;
    }
    cr = ctx->fn.DeviceGet(&ctx->cuda_dev, ctx->gpu_device);
    if (cr != CUDA_SUCCESS) {
        av_log(avctx, AV_LOG_INFO,
               "nvjpeg2k: CUDA device %d is not available (%d)\n", ctx->gpu_device, (int)cr);
        return AVERROR_DECODER_NOT_FOUND;
    }
#if CONFIG_CUDA
    if (avctx->hw_device_ctx) {
        AVHWDeviceContext *hwdev = (AVHWDeviceContext *)avctx->hw_device_ctx->data;
        if (hwdev->type == AV_HWDEVICE_TYPE_CUDA) {
            AVCUDADeviceContext *cudadev = (AVCUDADeviceContext *)hwdev->hwctx;
            if (cudadev && cudadev->cuda_ctx) {
                ctx->cuda_ctx = cudadev->cuda_ctx;
                ctx->ext_hw_device_ref = av_buffer_ref(avctx->hw_device_ctx);
                if (!ctx->ext_hw_device_ref)
                    return AVERROR(ENOMEM);
                ctx->owns_cuda_ctx = 0;
                ctx->hw_mode = 1;
                av_log(avctx, AV_LOG_INFO,
                       "nvjpeg2k: using CUDA context supplied by FFmpeg hw device\n");
            }
        }
    }
    if (!ctx->cuda_ctx && avctx->hw_frames_ctx) {
        AVHWFramesContext *hwframes = (AVHWFramesContext *)avctx->hw_frames_ctx->data;
        AVHWDeviceContext *hwdev = hwframes && hwframes->device_ref ?
            (AVHWDeviceContext *)hwframes->device_ref->data : NULL;
        if (hwdev && hwdev->type == AV_HWDEVICE_TYPE_CUDA) {
            AVCUDADeviceContext *cudadev = (AVCUDADeviceContext *)hwdev->hwctx;
            if (cudadev && cudadev->cuda_ctx) {
                ctx->cuda_ctx = cudadev->cuda_ctx;
                ctx->ext_hw_device_ref = av_buffer_ref(hwframes->device_ref);
                if (!ctx->ext_hw_device_ref)
                    return AVERROR(ENOMEM);
                ctx->owns_cuda_ctx = 0;
                ctx->hw_mode = 1;
                av_log(avctx, AV_LOG_INFO,
                       "nvjpeg2k: using CUDA context supplied by FFmpeg hw frames\n");
            }
        }
    }
#endif
    if (!ctx->cuda_ctx) {
        if (ctx->fn.PrimaryCtxSetFlags) {
            unsigned ctx_flags = ((avctx->active_thread_type & FF_THREAD_FRAME) &&
                                  avctx->thread_count > 4) ?
                                 CU_CTX_SCHED_BLOCKING_SYNC : 0;
            CUresult flag_cr = ctx->fn.PrimaryCtxSetFlags(ctx->cuda_dev, ctx_flags);
            if (flag_cr != CUDA_SUCCESS)
                av_log(avctx, AV_LOG_VERBOSE,
                       "nvjpeg2k: cuDevicePrimaryCtxSetFlags(0x%x) returned %d\n",
                       ctx_flags, (int)flag_cr);
        }
        cr = ctx->fn.PrimaryCtxRetain(&ctx->cuda_ctx, ctx->cuda_dev);
        if (cr != CUDA_SUCCESS || !ctx->cuda_ctx) {
            av_log(avctx, AV_LOG_ERROR, "nvjpeg2k: cuDevicePrimaryCtxRetain failed (%d)\n", (int)cr);
            return AVERROR_EXTERNAL;
        }
        ctx->owns_cuda_ctx = 1;
    }
    switched = cuda_enter(avctx, ctx, &saved);
    if (switched < 0)
        return AVERROR_EXTERNAL;

    if (ctx->fn.CreateV2) {
        nvjpeg2kDeviceAllocatorV2_t dev_alloc = {
            .device_malloc = nv_dev_malloc,
            .device_free   = nv_dev_free,
            .device_ctx    = ctx,
        };
        nvjpeg2kPinnedAllocatorV2_t pin_alloc = {
            .pinned_malloc = nv_pinned_malloc,
            .pinned_free   = nv_pinned_free,
            .pinned_ctx    = ctx,
        };
        st = ctx->fn.CreateV2(NVJPEG2K_BACKEND_DEFAULT, &dev_alloc, &pin_alloc, &ctx->handle);
        if (st == NVJPEG2K_STATUS_IMPLEMENTATION_NOT_SUPPORTED)
            st = ctx->fn.CreateSimple(&ctx->handle);
    } else {
        st = ctx->fn.CreateSimple(&ctx->handle);
    }
    if (st == NVJPEG2K_STATUS_ARCH_MISMATCH) {
        av_log(avctx, AV_LOG_INFO, "nvjpeg2k: GPU architecture is not supported\n");
        cuda_leave(avctx, ctx, saved, switched);
        return AVERROR_DECODER_NOT_FOUND;
    }
    if (st != NVJPEG2K_STATUS_SUCCESS) {
        av_log(avctx, AV_LOG_ERROR, "nvjpeg2k: CreateSimple failed (%d)\n", (int)st);
        cuda_leave(avctx, ctx, saved, switched);
        return AVERROR_EXTERNAL;
    }
    st = ctx->fn.DecodeStateCreate(ctx->handle, &ctx->decode_state);
    if (st != NVJPEG2K_STATUS_SUCCESS) {
        av_log(avctx, AV_LOG_ERROR, "nvjpeg2k: DecodeStateCreate failed (%d)\n", (int)st);
        cuda_leave(avctx, ctx, saved, switched);
        return AVERROR_EXTERNAL;
    }
    st = ctx->fn.StreamCreate(&ctx->jpeg_stream);
    if (st != NVJPEG2K_STATUS_SUCCESS) {
        av_log(avctx, AV_LOG_ERROR, "nvjpeg2k: StreamCreate failed (%d)\n", (int)st);
        cuda_leave(avctx, ctx, saved, switched);
        return AVERROR_EXTERNAL;
    }
    if (ctx->fn.StreamCreateCU && ctx->fn.StreamDestroyCU && ctx->fn.StreamSynchronize) {
        cr = ctx->fn.StreamCreateCU(&ctx->cuda_stream, CU_STREAM_NON_BLOCKING);
        if (cr != CUDA_SUCCESS) {
            av_log(avctx, AV_LOG_WARNING,
                   "nvjpeg2k: cuStreamCreate failed (%d), using default stream\n", (int)cr);
            ctx->cuda_stream = NULL;
        }
    }
    if (ctx->cuda_stream && ctx->fn.EventCreate && ctx->fn.EventDestroy &&
        ctx->fn.EventRecord && ctx->fn.EventSynchronize) {
        /* Low-latency non-blocking event sync improves throughput at low-to-moderate
         * thread counts; keep blocking sync when >4 frame threads compete for CPU. */
        unsigned ev_flags = CU_EVENT_DISABLE_TIMING;
        if ((avctx->active_thread_type & FF_THREAD_FRAME) && avctx->thread_count > 4)
            ev_flags |= CU_EVENT_BLOCKING_SYNC;
        cr = ctx->fn.EventCreate(&ctx->sync_event, ev_flags);
        if (cr != CUDA_SUCCESS)
            ctx->sync_event = NULL;
    }
    if (cuda_leave(avctx, ctx, saved, switched) < 0)
        return AVERROR_EXTERNAL;
    av_log(avctx, AV_LOG_INFO,
           "nvjpeg2k: GPU JPEG 2000 decoder ready [nvjpeg2k-autotune-gpu-ready] "
           "(nvJPEG2000 %d.%d.%d, CUDA device %d)\n",
           major, minor, patch, ctx->gpu_device);

    return 0;
}

static int nvjpeg2k_decode_packet(AVCodecContext *avctx, AVFrame *frame,
                                 int *got_frame, AVPacket *avpkt)
{
    NVJPEG2KContext *ctx = avctx->priv_data;
    nvjpeg2kStatus_t st;
    nvjpeg2kImageInfo_t img_info;
    nvjpeg2kImageComponentInfo_t comp_info[MAX_COMPONENTS];
    nvjpeg2kImage_t decoded_img;
    void *pixel_data[MAX_COMPONENTS] = { NULL };
    size_t pitch_arr[MAX_COMPONENTS] = { 0 };
    int plane_map[MAX_COMPONENTS] = { 0, 1, 2, 3 };
    int ret = 0, switched = -1, fallback = 0, sticky = 0, have_meta = 0;
    int use_hw = 0, decode_pending = 0, decode_interval_open = 0;
    int sysmem_gpu_xyz12 = 0, sysmem_zc_xyz12 = 0;
    int sysmem_zc_planar = 0;
    AVBufferRef *zc_buf_ref = NULL;
    void *zc_host_ptr = NULL;
    size_t zc_total = 0;
    CUcontext saved = NULL;
    int rsiz = -1, mct = -1, bad_off = 0, bad_jp2 = 0, has_nlt3 = 0, bpp, prec;
    AVRational jp2_sar = { 0, 1 };
    uint32_t ncomp;
    enum AVPixelFormat pix_fmt;
    enum NVColor col;
    CUresult cr;
    NVJPEG2KStreamSignature sig;

    ctx->setup_finished = 0;
    ctx->late_fallback_frame = 0;
    *got_frame = 0;
    if (!avpkt->data || avpkt->size <= 0)
        return 0;

    parse_hints(avpkt->data, avpkt->size, &rsiz, &mct, &bad_off,
                &bad_jp2, &jp2_sar, &has_nlt3, &sig);

    /* Track the current codestream profile and JP2 SAR across format changes. */
    if (rsiz >= 0)
        avctx->profile = rsiz & 0x3fff;
    if (jp2_sar.num > 0 && jp2_sar.den > 0)
        avctx->sample_aspect_ratio = jp2_sar;

    /* A failed stream synchronization does not establish that the nvJPEG2K
     * state is safe to reuse. Keep decoding subsequent packets in software. */
    if (nvjpeg2k_thread_state_should_fallback(ctx, &sig))
        return sw_fallback(avctx, ctx, frame, got_frame, avpkt, &sig);

    if ((switched = cuda_enter(avctx, ctx, &saved)) < 0)
        return switched;

    if (bad_off) {
        av_log(avctx, AV_LOG_INFO,
               "nvjpeg2k: non-zero image/tile offset is not supported on the GPU\n");
        fallback = 1;
        sticky = 1;
        goto done;
    }
    if (bad_jp2) {
        av_log(avctx, AV_LOG_INFO,
               "nvjpeg2k: JP2 palette/channel definition is not supported on the GPU\n");
        fallback = 1;
        sticky = 1;
        goto done;
    }
    if (has_nlt3) {
        av_log(avctx, AV_LOG_INFO,
               "nvjpeg2k: NLT type 3 marker present in codestream, using software fallback\n");
        fallback = 1;
        sticky = 1;
        goto done;
    }

    /* NVIDIA documents both optional StreamParse flags as reserved and
     * requires them to be zero.  JP2 color-space metadata is queryable after
     * the ordinary parse; do not probe an undocumented mode and then lose the
     * metadata query when a future runtime rejects it. */
    st = ctx->fn.StreamParse(ctx->handle, avpkt->data, (size_t)avpkt->size,
                             0, 0, ctx->jpeg_stream);
    if (st == NVJPEG2K_STATUS_SUCCESS)
        have_meta = is_jp2_container(avpkt->data, avpkt->size);
    if (st != NVJPEG2K_STATUS_SUCCESS) {
        av_log(avctx, AV_LOG_WARNING, "nvjpeg2k: StreamParse failed (%d)\n", (int)st);
        if (status_is_unsupported(st)) {
            fallback = 1;
            sticky = 1;
        } else if (status_is_allocator_failure(st)) {
            av_log(avctx, AV_LOG_WARNING,
                   "nvjpeg2k: allocator failure during StreamParse, using software fallback\n");
            fallback = 1;
            sticky = 0;
        } else if (status_is_corrupt(st)) {
            fallback = 1;
            sticky = 0;
        } else if (status_is_unknown(st)) {
            av_log(avctx, AV_LOG_WARNING,
                   "nvjpeg2k: unknown nvjpeg2k status (%d), falling back to software jpeg2000\n",
                   (int)st);
            fallback = 1;
            sticky = 0;
        } else {
            ret = AVERROR_EXTERNAL;
        }
        goto done;
    }

    st = ctx->fn.StreamGetImageInfo(ctx->jpeg_stream, &img_info);
    if (st != NVJPEG2K_STATUS_SUCCESS) {
        if (status_is_unsupported(st)) {
            fallback = 1;
            sticky = 1;
        } else if (status_is_allocator_failure(st)) {
            av_log(avctx, AV_LOG_WARNING,
                   "nvjpeg2k: allocator failure during StreamGetImageInfo, using software fallback\n");
            fallback = 1;
            sticky = 0;
        } else if (status_is_corrupt(st)) {
            fallback = 1;
            sticky = 0;
        } else if (status_is_unknown(st)) {
            av_log(avctx, AV_LOG_WARNING,
                   "nvjpeg2k: unknown nvjpeg2k status (%d), falling back to software jpeg2000\n",
                   (int)st);
            fallback = 1;
            sticky = 0;
        } else {
            av_log(avctx, AV_LOG_ERROR, "nvjpeg2k: StreamGetImageInfo failed (%d)\n", (int)st);
            ret = AVERROR_INVALIDDATA;
        }
        goto done;
    }
    sig.width = img_info.image_width;
    sig.height = img_info.image_height;
    sig.ncomp = img_info.num_components;
    sig.valid = 1;

    ncomp = img_info.num_components;
    if (ncomp > MAX_COMPONENTS) {
        fallback = 1;
        sticky = 1;
        goto done;
    }
    for (uint32_t c = 0; c < ncomp; c++) {
        st = ctx->fn.StreamGetImageComponentInfo(ctx->jpeg_stream, &comp_info[c], c);
        if (st != NVJPEG2K_STATUS_SUCCESS) {
            av_log(avctx, AV_LOG_WARNING,
                   "nvjpeg2k: StreamGetImageComponentInfo failed (%d)\n", (int)st);
            if (status_is_unsupported(st)) {
                fallback = 1;
                sticky = 1;
            } else if (status_is_allocator_failure(st)) {
                av_log(avctx, AV_LOG_WARNING,
                       "nvjpeg2k: allocator failure during StreamGetImageComponentInfo, "
                       "using software fallback\n");
                fallback = 1;
                sticky = 0;
            } else if (status_is_corrupt(st)) {
                fallback = 1;
                sticky = 0;
            } else if (status_is_unknown(st)) {
                av_log(avctx, AV_LOG_WARNING,
                       "nvjpeg2k: unknown nvjpeg2k status (%d), falling back to software jpeg2000\n",
                       (int)st);
                fallback = 1;
                sticky = 0;
            } else {
                ret = AVERROR_INVALIDDATA;
            }
            goto done;
        }
    }
    for (uint32_t c = 0; c < MAX_COMPONENTS; c++) {
        sig.precision[c] = c < ncomp ? (uint8_t)comp_info[c].precision : 0;
        sig.sgn[c] = c < ncomp ? comp_info[c].sgn : 0;
    }
    ret = check_components(avctx, &img_info, comp_info, ncomp);
    if (ret == AVERROR_PATCHWELCOME) {
        fallback = 1;
        sticky = 1;
        ret = 0;
        goto done;
    }
    if (ret < 0)
        goto done;

    ret = ff_set_dimensions(avctx, (int)img_info.image_width,
                            (int)img_info.image_height);
    if (ret < 0)
        goto done;

    if (ctx->fn.StreamGetComponentNLTInfo) {
        for (uint32_t c = 0; c < ncomp; c++) {
            nvjpeg2kNLTInfo_t nlt_info;
            memset(&nlt_info, 0, sizeof(nlt_info));
            st = ctx->fn.StreamGetComponentNLTInfo(ctx->jpeg_stream, c, &nlt_info);
            if (st == NVJPEG2K_STATUS_SUCCESS && nlt_info.type == NVJPEG2K_NLT_TYPE3) {
                av_log(avctx, AV_LOG_INFO,
                       "nvjpeg2k: component %u uses NLT type 3 (floating-point), "
                       "using software fallback\n", c);
                sig.has_nlt3 = 1;
                sig.nlt_type_mask |= (uint8_t)(1u << NVJPEG2K_NLT_TYPE3);
                fallback = 1;
                sticky = 1;
                goto done;
            } else if (st != NVJPEG2K_STATUS_SUCCESS && status_is_allocator_failure(st)) {
                av_log(avctx, AV_LOG_WARNING,
                       "nvjpeg2k: allocator failure during StreamGetComponentNLTInfo, "
                       "using software fallback\n");
                fallback = 1;
                sticky = 0;
                goto done;
            } else if (st != NVJPEG2K_STATUS_SUCCESS && status_is_unknown(st)) {
                av_log(avctx, AV_LOG_WARNING,
                       "nvjpeg2k: unknown nvjpeg2k status (%d), falling back to software jpeg2000\n",
                       (int)st);
                fallback = 1;
                sticky = 0;
                goto done;
            }
        }
    }

    nvjpeg2kColorSpace_t jp2_cs = NVJPEG2K_COLORSPACE_UNKNOWN;
    if (have_meta && ctx->fn.StreamGetColorSpace) {
        st = ctx->fn.StreamGetColorSpace(ctx->jpeg_stream, &jp2_cs);
        if (st != NVJPEG2K_STATUS_SUCCESS && status_is_allocator_failure(st)) {
            av_log(avctx, AV_LOG_WARNING,
                   "nvjpeg2k: allocator failure during StreamGetColorSpace, using software fallback\n");
            fallback = 1;
            sticky = 0;
            goto done;
        }
        if (st != NVJPEG2K_STATUS_SUCCESS && status_is_unknown(st)) {
            av_log(avctx, AV_LOG_WARNING,
                   "nvjpeg2k: unknown nvjpeg2k status (%d), falling back to software jpeg2000\n",
                   (int)st);
            fallback = 1;
            sticky = 0;
            goto done;
        }
        if (st != NVJPEG2K_STATUS_SUCCESS)
            jp2_cs = NVJPEG2K_COLORSPACE_UNKNOWN;
    }

    prec = comp_info[0].precision;

    col = classify_color(avctx, jp2_cs, ncomp, prec, rsiz, mct,
                         ctx->jp2_yuv_hint);
    pix_fmt = select_pixel_format(ncomp, comp_info, col, plane_map);
    if (pix_fmt == AV_PIX_FMT_NONE) {
        av_log(avctx, AV_LOG_INFO, "nvjpeg2k: pixel format is not supported on the GPU\n");
        fallback = 1;
        sticky = 1;
        goto done;
    }

    ret = av_image_check_size2((int)img_info.image_width, (int)img_info.image_height,
                               avctx->max_pixels, pix_fmt, 0, avctx);
    if (ret < 0)
        goto done;

    const AVPixFmtDescriptor *output_desc = av_pix_fmt_desc_get(pix_fmt);
    int sample_shift = output_desc->comp[0].depth - prec;
    if (ctx->hw_mode && nvjpeg2k_hw_sw_format(pix_fmt, prec) != AV_PIX_FMT_NONE &&
        (!sample_shift || prepare_shift_kernel(avctx, ctx)) &&
        (pix_fmt != AV_PIX_FMT_XYZ12LE || prepare_xyz12_pack_kernel(avctx, ctx)) &&
        ((pix_fmt != AV_PIX_FMT_YA8 && pix_fmt != AV_PIX_FMT_YA16LE) ||
         prepare_ya_pack_kernel(avctx, ctx))) {
        enum AVPixelFormat selected;
        NVJPEG2KThreadState *thread_state = nvjpeg2k_thread_state(ctx);
        int force_system_memory = thread_state &&
            atomic_load_explicit(&thread_state->system_memory_output,
                                 memory_order_acquire);
        int need_neg = !ctx->neg_valid ||
                       ctx->neg_sw_pix_fmt != pix_fmt ||
                       ctx->neg_width != img_info.image_width ||
                       ctx->neg_height != img_info.image_height ||
                       (ctx->neg_selected == AV_PIX_FMT_CUDA && !avctx->hw_frames_ctx);

        avctx->sw_pix_fmt = pix_fmt;
        if (force_system_memory) {
            selected = pix_fmt;
            ctx->neg_sw_pix_fmt = pix_fmt;
            ctx->neg_selected = pix_fmt;
            ctx->neg_width = img_info.image_width;
            ctx->neg_height = img_info.image_height;
            ctx->neg_valid = 1;
            avctx->pix_fmt = pix_fmt;
        } else if (need_neg) {
            enum AVPixelFormat candidates[] = {
                AV_PIX_FMT_CUDA, pix_fmt, AV_PIX_FMT_NONE
            };
            selected = ff_get_format(avctx, candidates);
            av_log(avctx, AV_LOG_DEBUG, "nvjpeg2k: hw format negotiation selected %s\n",
                   av_get_pix_fmt_name(selected));
            ctx->neg_sw_pix_fmt = pix_fmt;
            ctx->neg_selected = selected;
            ctx->neg_width = img_info.image_width;
            ctx->neg_height = img_info.image_height;
            ctx->neg_valid = (selected != AV_PIX_FMT_NONE);
            if (selected == AV_PIX_FMT_NONE) {
                av_log(avctx, AV_LOG_ERROR,
                       "nvjpeg2k: format negotiation was explicitly rejected\n");
                ret = AVERROR(EINVAL);
                goto done;
            }
        } else {
            selected = ctx->neg_selected;
        }
        if (selected == AV_PIX_FMT_CUDA) {
            ret = nvjpeg2k_prepare_hw_frames(avctx, ctx, pix_fmt,
                                             img_info.image_width,
                                             img_info.image_height);
            if (ret < 0) {
                ctx->neg_valid = 0;
                av_log(avctx, AV_LOG_WARNING,
                       "nvjpeg2k: CUDA frame setup failed, using system-memory fallback\n");
                av_buffer_unref(&avctx->hw_frames_ctx);
            } else {
                ret = av_hwframe_get_buffer(ctx->hw_frames_ref, frame, 0);
                if (ret < 0) {
                    av_log(avctx, AV_LOG_WARNING,
                           "nvjpeg2k: CUDA frame allocation failed (%d), using system-memory output\n",
                           ret);
                    av_frame_unref(frame);
                    av_buffer_unref(&avctx->hw_frames_ctx);
                    av_buffer_unref(&ctx->hw_frames_ref);
                    ctx->hw_sw_format = AV_PIX_FMT_NONE;
                    ctx->neg_sw_pix_fmt = pix_fmt;
                    ctx->neg_selected = pix_fmt;
                    ctx->neg_width = img_info.image_width;
                    ctx->neg_height = img_info.image_height;
                    ctx->neg_valid = 1;
                    if (thread_state)
                        atomic_store_explicit(&thread_state->system_memory_output, 1,
                                              memory_order_release);
                    avctx->pix_fmt = pix_fmt;
                    avctx->sw_pix_fmt = pix_fmt;
                } else {
                    use_hw = 1;
                    avctx->pix_fmt = AV_PIX_FMT_CUDA;
                    avctx->bits_per_raw_sample = prec;
                    av_log(avctx, AV_LOG_DEBUG,
                           "nvjpeg2k: using CUDA frame planes for %ux%u\n",
                           img_info.image_width, img_info.image_height);
                }
            }
        } else {
            av_buffer_unref(&avctx->hw_frames_ctx);
            if (force_system_memory) {
                av_buffer_unref(&ctx->hw_frames_ref);
                ctx->hw_sw_format = AV_PIX_FMT_NONE;
            }
        }
    } else {
        ctx->neg_valid = 0;
        av_buffer_unref(&avctx->hw_frames_ctx);
    }

    bpp = prec <= 8 ? 1 : 2;
    if (use_hw && (pix_fmt == AV_PIX_FMT_XYZ12LE ||
                   pix_fmt == AV_PIX_FMT_YA8 || pix_fmt == AV_PIX_FMT_YA16LE)) {
        ret = free_sysmem_packed(ctx);
        if (ret < 0)
            goto done;
        ret = ensure_buffers(avctx, ctx, comp_info, ncomp, bpp, 0);
        if (ret < 0)
            goto done;
    } else if (use_hw) {
        ret = free_device_mem(ctx);
        if (ret < 0)
            goto done;
    } else if (pix_fmt == AV_PIX_FMT_XYZ12LE && prepare_xyz12_pack_kernel(avctx, ctx)) {
        uint32_t pw = comp_info[0].component_width;
        uint32_t ph = comp_info[0].component_height;
        size_t packed_row = 0, packed_pitch = 0, packed_total = 0;
        if (!pw || !ph || (size_t)pw > SIZE_MAX / 6u) {
            ret = AVERROR(ENOMEM);
            goto done;
        }
        packed_row = (size_t)pw * 6u;
        if (packed_row > SIZE_MAX - 255u) {
            ret = AVERROR(ENOMEM);
            goto done;
        }
        packed_pitch = (packed_row + 255u) & ~(size_t)255u;
        if (packed_pitch > SIZE_MAX / (size_t)ph) {
            ret = AVERROR(ENOMEM);
            goto done;
        }
        packed_total = packed_pitch * (size_t)ph;
        ret = ensure_buffers(avctx, ctx, comp_info, ncomp, bpp, 0);
        if (ret < 0)
            goto done;
        if (!ctx->sysmem_packed_dev || ctx->sysmem_packed_size < packed_total) {
            CUdeviceptr new_dev = 0;
            if (ctx->sysmem_packed_dev) {
                ret = cuda_free_device_checked(ctx, ctx->sysmem_packed_dev,
                                               "decode_packet/replace_packed_device");
                if (ret < 0)
                    goto done;
                ctx->sysmem_packed_dev = 0;
                ctx->sysmem_packed_pitch = 0;
                ctx->sysmem_packed_size = 0;
            }
            if (ctx->fn.MemAlloc && ctx->fn.MemAlloc(&new_dev, packed_total) == CUDA_SUCCESS && new_dev) {
                ctx->sysmem_packed_dev = new_dev;
                ctx->sysmem_packed_size = packed_total;
            }
        }
        if (ctx->sysmem_packed_dev && ctx->sysmem_packed_size >= packed_total &&
            packed_total <= (size_t)INT_MAX - AV_INPUT_BUFFER_PADDING_SIZE) {
            zc_buf_ref = nvjpeg2k_pinned_frame_alloc(ctx,
                                                     packed_total + AV_INPUT_BUFFER_PADDING_SIZE,
                                                     &zc_host_ptr);
            if (zc_buf_ref && zc_host_ptr) {
                ctx->sysmem_packed_pitch = packed_pitch;
                zc_total = packed_total;
                sysmem_gpu_xyz12 = 1;
                sysmem_zc_xyz12 = 1;
            }
        }
        if (!sysmem_zc_xyz12) {
            if (!ctx->sysmem_packed_host || ctx->sysmem_packed_host_size < packed_total) {
                void *new_host = NULL;
                if (ctx->sysmem_packed_host) {
                    ret = cuda_free_host_checked(ctx, ctx->sysmem_packed_host,
                                                 "decode_packet/replace_packed_host");
                    if (ret < 0)
                        goto done;
                    ctx->sysmem_packed_host = NULL;
                    ctx->sysmem_packed_host_size = 0;
                }
                if (ctx->fn.MemAllocHost && ctx->fn.MemAllocHost(&new_host, packed_total) == CUDA_SUCCESS && new_host) {
                    ctx->sysmem_packed_host = new_host;
                    ctx->sysmem_packed_host_size = packed_total;
                }
            }
            if (ctx->sysmem_packed_dev && ctx->sysmem_packed_host &&
                ctx->sysmem_packed_size >= packed_total && ctx->sysmem_packed_host_size >= packed_total) {
                ctx->sysmem_packed_pitch = packed_pitch;
                sysmem_gpu_xyz12 = 1;
            } else {
                ret = free_sysmem_packed(ctx);
                if (ret < 0)
                    goto done;
                ret = ensure_buffers(avctx, ctx, comp_info, ncomp, bpp, 1);
                if (ret < 0)
                    goto done;
            }
        }
    } else if (!use_hw && sample_shift == 0 && pix_fmt != AV_PIX_FMT_XYZ12LE &&
               pix_fmt != AV_PIX_FMT_YA8 && pix_fmt != AV_PIX_FMT_YA16LE &&
               output_desc && output_desc->nb_components == ncomp &&
               !(output_desc->flags & (AV_PIX_FMT_FLAG_PAL |
                                       AV_PIX_FMT_FLAG_BITSTREAM |
                                       AV_PIX_FMT_FLAG_HWACCEL |
                                       AV_PIX_FMT_FLAG_BE))) {
        int planar = 1;
        for (uint32_t c = 0; c < ncomp; c++) {
            int plane = plane_map[c];
            if (plane < 0 || plane >= output_desc->nb_components ||
                output_desc->comp[plane].step != bpp) {
                planar = 0;
                break;
            }
            for (uint32_t p = 0; p < c; p++) {
                if (plane_map[p] == plane) {
                    planar = 0;
                    break;
                }
            }
            if (!planar)
                break;
        }
        if (planar) {
            /* Keep device decode buffers, but defer host-frame allocation to
             * after Decode().  The pinned AVFrame path is attempted there;
             * allocation failure falls back to the existing staging path. */
            ret = free_sysmem_packed(ctx);
            if (ret < 0)
                goto done;
            ret = ensure_buffers(avctx, ctx, comp_info, ncomp, bpp, 0);
            if (ret < 0)
                goto done;
            sysmem_zc_planar = 1;
        } else {
            ret = free_sysmem_packed(ctx);
            if (ret < 0)
                goto done;
            ret = ensure_buffers(avctx, ctx, comp_info, ncomp, bpp, 1);
            if (ret < 0)
                goto done;
        }
    } else {
        ret = free_sysmem_packed(ctx);
        if (ret < 0)
            goto done;
        ret = ensure_buffers(avctx, ctx, comp_info, ncomp, bpp, 1);
        if (ret < 0)
            goto done;
    }

    if (!use_hw) {
        avctx->pix_fmt = pix_fmt;
        avctx->bits_per_raw_sample = prec;
    }

    for (uint32_t c = 0; c < ncomp; c++) {
        if (use_hw && (pix_fmt == AV_PIX_FMT_XYZ12LE ||
                       pix_fmt == AV_PIX_FMT_YA8 || pix_fmt == AV_PIX_FMT_YA16LE)) {
            pixel_data[c] = (void *)(uintptr_t)ctx->dev_buf[c];
            pitch_arr[c] = ctx->dev_pitch[c];
        } else if (use_hw) {
            int ls = frame->linesize[plane_map[c]];
            size_t min_row = (size_t)comp_info[c].component_width * (size_t)bpp;
            if (!frame->data[plane_map[c]] || ls <= 0 ||
                (size_t)ls < min_row || ((size_t)ls % (size_t)bpp) != 0) {
                av_log(avctx, AV_LOG_WARNING,
                       "nvjpeg2k: CUDA frame plane %u pitch %d violates SDK alignment "
                       "(min_row=%zu, bpp=%d), falling back to software\n",
                       c, ls, min_row, bpp);
                av_frame_unref(frame);
                fallback = 1;
                sticky = 0;
                goto done;
            }
            pixel_data[c] = frame->data[plane_map[c]];
            pitch_arr[c] = (size_t)ls;
        } else {
            pixel_data[c] = (void *)(uintptr_t)ctx->dev_buf[c];
            pitch_arr[c] = ctx->dev_pitch[c];
        }
    }
    decoded_img.pixel_data = pixel_data;
    decoded_img.pitch_in_bytes = pitch_arr;
    decoded_img.pixel_type = bpp == 1 ? NVJPEG2K_UINT8 : NVJPEG2K_UINT16;
    decoded_img.num_components = ncomp;

    if (!nvjpeg2k_thread_state_begin_decode(ctx)) {
        fallback = 1;
        goto done;
    }
    if (avctx->active_thread_type & FF_THREAD_FRAME) {
        ff_thread_finish_setup(avctx);
        ctx->setup_finished = 1;
    }
    decode_pending = 1;
    decode_interval_open = 1;
    av_log(avctx, AV_LOG_DEBUG, "nvjpeg2k: frame decode enter\n");
    st = ctx->fn.Decode(ctx->handle, ctx->decode_state, ctx->jpeg_stream,
                        &decoded_img, ctx->cuda_stream);
    nvjpeg2k_thread_state_end_decode(ctx);
    if (st != NVJPEG2K_STATUS_SUCCESS) {
        av_log(avctx, AV_LOG_WARNING, "nvjpeg2k: Decode failed (%d)\n", (int)st);
        if (status_is_unsupported(st)) {
            fallback = 1;
            /* Decode() can reject frame-level coding parameters that are not
             * part of the SIZ signature.  Fall back for this packet, then
             * retry CUDA on the next one with the same component layout. */
            sticky = 0;
        } else if (status_is_allocator_failure(st)) {
            av_log(avctx, AV_LOG_WARNING,
                   "nvjpeg2k: allocator failure during Decode, using software fallback\n");
            fallback = 1;
            sticky = 0;
        } else if (status_is_corrupt(st)) {
            fallback = 1;
            sticky = 0;
        } else if (status_is_unknown(st)) {
            av_log(avctx, AV_LOG_WARNING,
                   "nvjpeg2k: unknown nvjpeg2k status (%d), falling back to software jpeg2000\n",
                   (int)st);
            fallback = 1;
            sticky = 0;
        } else {
            ret = AVERROR_EXTERNAL;
        }
        goto done;
    }

    /* Overlap CPU system-memory frame allocation with asynchronous GPU decode.
     * On !use_hw && !sysmem_zc_xyz12, nvjpeg2kDecode writes into ctx->dev_buf[],
     * so frame->data[] is untouched until after stream synchronization. */
    if (!use_hw && !sysmem_zc_xyz12 && sysmem_zc_planar) {
        if (!nvjpeg2k_prepare_pinned_planar_frame(avctx, ctx, frame, pix_fmt,
                                                  plane_map, ncomp, comp_info)) {
            /* Pinned output is an optimization.  If the pool cannot supply
             * all planes, retain the device decode and use the established
             * pageable AVFrame plus pinned staging fallback. */
            sysmem_zc_planar = 0;
            ret = ensure_buffers(avctx, ctx, comp_info, ncomp, bpp, 1);
            if (ret < 0)
                goto done;
        }
    }
    if (!use_hw && !sysmem_zc_xyz12 && !sysmem_zc_planar) {
        ret = ff_get_buffer(avctx, frame, 0);
        if (ret < 0)
            goto done;
    } else if (!use_hw && sysmem_zc_xyz12) {
        av_frame_unref(frame);
        frame->width = (int)comp_info[0].component_width;
        frame->height = (int)comp_info[0].component_height;
        frame->format = pix_fmt;
        frame->data[0] = (uint8_t *)zc_host_ptr;
        frame->linesize[0] = (int)ctx->sysmem_packed_pitch;
        frame->buf[0] = zc_buf_ref;
        frame->extended_data = frame->data;
        zc_buf_ref = NULL;
        ret = ff_decode_frame_props(avctx, frame);
        if (ret < 0) {
            av_frame_unref(frame);
            goto done;
        }
    }

    if (use_hw && sample_shift) {
        for (uint32_t c = 0; c < ncomp; c++) {
            CUdeviceptr base = (CUdeviceptr)(uintptr_t)pixel_data[c];
            uint64_t pitch = pitch_arr[c];
            uint32_t width = comp_info[c].component_width;
            uint32_t height = comp_info[c].component_height;
            uint32_t bytes = bpp, mask = (1u << prec) - 1, shift = sample_shift;
            int normalize = ((ncomp == 1 || ncomp == 2 ||
                              (output_desc->flags & AV_PIX_FMT_FLAG_RGB)) &&
                             avctx->color_range != AVCOL_RANGE_MPEG) ||
                            (ncomp == 2 && c == 1) || (ncomp == 4 && c == 3);
            uint32_t full_max = normalize ?
                                (1u << output_desc->comp[0].depth) - 1 : 0;
            void *params[] = { &base, &pitch, &width, &height, &bytes, &mask, &shift,
                               &full_max };
            cr = ctx->fn.LaunchKernel(ctx->shift_kernel, (width + 31) / 32, (height + 7) / 8, 1,
                                      32, 8, 1, 0, ctx->cuda_stream, params, NULL);
            if (cr != CUDA_SUCCESS) {
                av_log(avctx, AV_LOG_ERROR, "nvjpeg2k: CUDA sample alignment failed (%d)\n", (int)cr);
                ret = AVERROR_EXTERNAL;
                goto done;
            }
        }
    }
    if (use_hw && pix_fmt == AV_PIX_FMT_XYZ12LE) {
        ret = pack_xyz12_cuda(avctx, ctx, frame,
                              comp_info[0].component_width,
                              comp_info[0].component_height);
        if (ret < 0)
            goto done;
    }
    if (use_hw && (pix_fmt == AV_PIX_FMT_YA8 || pix_fmt == AV_PIX_FMT_YA16LE)) {
        ret = pack_ya_cuda(avctx, ctx, frame,
                           comp_info[0].component_width,
                           comp_info[0].component_height, bpp);
        if (ret < 0)
            goto done;
    }
    if (!use_hw && sysmem_gpu_xyz12) {
        ret = pack_xyz12_cuda_buf(avctx, ctx, ctx->sysmem_packed_dev,
                                  (uint64_t)ctx->sysmem_packed_pitch,
                                  comp_info[0].component_width,
                                  comp_info[0].component_height);
        if (ret < 0)
            goto done;
    }
    if (use_hw) {
        ret = ff_decode_frame_props(avctx, frame);
        if (ret < 0) {
            av_frame_unref(frame);
            goto done;
        }
        set_color_metadata(avctx, frame, output_desc, col, jp2_cs, ncomp);
    }
    /* Keep frame-threaded system-memory output on the two-phase path. A large
     * XYZ12 DtoH transfer submitted before decode completion can otherwise
     * collapse WDDM Copy Engine throughput across workers. */
    int sysmem_single_sync = !use_hw &&
                             !(avctx->active_thread_type & FF_THREAD_FRAME);
    if (!sysmem_single_sync) {
        if (ctx->cuda_stream && ctx->sync_event && ctx->fn.EventRecord &&
            ctx->fn.EventSynchronize) {
            cr = ctx->fn.EventRecord(ctx->sync_event, ctx->cuda_stream);
            if (cr == CUDA_SUCCESS)
                cr = ctx->fn.EventSynchronize(ctx->sync_event);
            if (cr != CUDA_SUCCESS) {
                av_log(avctx, AV_LOG_ERROR, "nvjpeg2k: cuEventSynchronize failed (%d)\n", (int)cr);
                nvjpeg2k_thread_state_mark_cuda_unusable(ctx);
                ret = AVERROR_EXTERNAL;
                goto done;
            }
        } else if (ctx->cuda_stream && ctx->fn.StreamSynchronize) {
            cr = ctx->fn.StreamSynchronize(ctx->cuda_stream);
            if (cr != CUDA_SUCCESS) {
                av_log(avctx, AV_LOG_ERROR, "nvjpeg2k: cuStreamSynchronize failed (%d)\n", (int)cr);
                nvjpeg2k_thread_state_mark_cuda_unusable(ctx);
                ret = AVERROR_EXTERNAL;
                goto done;
            }
        } else {
            cr = ctx->fn.CtxSynchronize();
            if (cr != CUDA_SUCCESS) {
                av_log(avctx, AV_LOG_ERROR, "nvjpeg2k: cuCtxSynchronize failed (%d)\n", (int)cr);
                nvjpeg2k_thread_state_mark_cuda_unusable(ctx);
                ret = AVERROR_EXTERNAL;
                goto done;
            }
        }
        decode_pending = 0;
        av_log(avctx, AV_LOG_DEBUG, "nvjpeg2k: frame decode leave\n");
        decode_interval_open = 0;
    }

    if (!use_hw) {
        if (sysmem_zc_planar) {
            uint64_t batch_calls = 0;
            uint64_t batch_bytes = 0;
            cr = CUDA_SUCCESS;
            for (uint32_t c = 0; c < ncomp; c++) {
                size_t total = ctx->dev_pitch[c] * comp_info[c].component_height;
                int plane = plane_map[c];
                cr = ctx->fn.MemcpyDtoHAsync(frame->data[plane], ctx->dev_buf[c],
                                             total, ctx->cuda_stream);
                if (cr != CUDA_SUCCESS)
                    break;
                batch_calls++;
                batch_bytes += total;
            }
            if (cr == CUDA_SUCCESS) {
                if (ctx->cuda_stream && ctx->sync_event && ctx->fn.EventRecord &&
                    ctx->fn.EventSynchronize) {
                    cr = ctx->fn.EventRecord(ctx->sync_event, ctx->cuda_stream);
                    if (cr == CUDA_SUCCESS)
                        cr = ctx->fn.EventSynchronize(ctx->sync_event);
                } else if (ctx->cuda_stream && ctx->fn.StreamSynchronize) {
                    cr = ctx->fn.StreamSynchronize(ctx->cuda_stream);
                } else {
                    cr = ctx->fn.CtxSynchronize();
                }
            }
            if (cr != CUDA_SUCCESS) {
                av_log(avctx, AV_LOG_ERROR,
                       "nvjpeg2k: direct pinned planar DtoH failed (%d)\n", (int)cr);
                NVJPEG2KThreadState *tstate = nvjpeg2k_thread_state(ctx);
                if (tstate && tstate->pinned_frame_pool_ref) {
                    NVJPEG2KPinnedFramePool *pool =
                        (NVJPEG2KPinnedFramePool *)tstate->pinned_frame_pool_ref->data;
                    ff_mutex_lock(&pool->mutex);
                    pool->retain_on_error = 1;
                    ff_mutex_unlock(&pool->mutex);
                }
                nvjpeg2k_thread_state_mark_cuda_unusable(ctx);
                ret = AVERROR_EXTERNAL;
                goto done;
            }
            if (sysmem_single_sync) {
                decode_pending = 0;
                av_log(avctx, AV_LOG_DEBUG, "nvjpeg2k: frame decode leave\n");
                decode_interval_open = 0;
            }
            ctx->dtoh_calls += batch_calls;
            ctx->dtoh_bytes += batch_bytes;
            ctx->sysmem_zc_planar_frames++;
            for (uint32_t c = 0; c < ncomp; c++) {
                int plane = plane_map[c];
                size_t total = ctx->dev_pitch[c] * comp_info[c].component_height;
                memset(frame->data[plane] + total, 0, AV_INPUT_BUFFER_PADDING_SIZE);
            }
            set_color_metadata(avctx, frame, output_desc, col, jp2_cs, ncomp);
            ret = 0;
        } else if (sysmem_gpu_xyz12) {
            size_t total = ctx->sysmem_packed_pitch * comp_info[0].component_height;
            void *dst_host = sysmem_zc_xyz12 ? frame->data[0] : ctx->sysmem_packed_host;
            NVJPEG2KThreadState *tstate = nvjpeg2k_thread_state(ctx);
            cr = ctx->fn.MemcpyDtoHAsync(dst_host, ctx->sysmem_packed_dev,
                                         total, ctx->cuda_stream);
            if (cr == CUDA_SUCCESS) {
                if (ctx->cuda_stream && ctx->sync_event && ctx->fn.EventRecord &&
                    ctx->fn.EventSynchronize) {
                    cr = ctx->fn.EventRecord(ctx->sync_event, ctx->cuda_stream);
                    if (cr == CUDA_SUCCESS)
                        cr = ctx->fn.EventSynchronize(ctx->sync_event);
                } else if (ctx->cuda_stream && ctx->fn.StreamSynchronize) {
                    cr = ctx->fn.StreamSynchronize(ctx->cuda_stream);
                } else {
                    cr = ctx->fn.CtxSynchronize();
                }
            }
            if (cr != CUDA_SUCCESS) {
                av_log(avctx, AV_LOG_ERROR, "nvjpeg2k: deferred XYZ12 DtoH failed (%d)\n", (int)cr);
                nvjpeg2k_thread_state_mark_cuda_unusable(ctx);
                if (sysmem_zc_xyz12 && tstate && tstate->pinned_frame_pool_ref) {
                    NVJPEG2KPinnedFramePool *pool =
                        (NVJPEG2KPinnedFramePool *)tstate->pinned_frame_pool_ref->data;
                    ff_mutex_lock(&pool->mutex);
                    pool->retain_on_error = 1;
                    ff_mutex_unlock(&pool->mutex);
                }
                ret = AVERROR_EXTERNAL;
                goto done;
            }
            if (sysmem_single_sync) {
                decode_pending = 0;
                av_log(avctx, AV_LOG_DEBUG, "nvjpeg2k: frame decode leave\n");
                decode_interval_open = 0;
            }
            ctx->dtoh_calls++;
            ctx->dtoh_bytes += total;
            if (sysmem_zc_xyz12) {
                memset(frame->data[0] + zc_total, 0, AV_INPUT_BUFFER_PADDING_SIZE);
            } else {
                nvjpeg2k_copy_plane_nt(frame->data[0], frame->linesize[0],
                                       (const uint8_t *)ctx->sysmem_packed_host,
                                       (ptrdiff_t)ctx->sysmem_packed_pitch,
                                       (size_t)comp_info[0].component_width * 6u,
                                       comp_info[0].component_height,
                                       av_get_cpu_flags());
            }
            set_dcp_color_metadata(frame);
            ret = 0;
        } else {
            uint64_t batch_calls = 0;
            uint64_t batch_bytes = 0;
            cr = CUDA_SUCCESS;
            for (uint32_t c = 0; c < ncomp; c++) {
                size_t total = ctx->dev_pitch[c] * comp_info[c].component_height;
                cr = ctx->fn.MemcpyDtoHAsync(ctx->host_buf[c], ctx->dev_buf[c],
                                             total, ctx->cuda_stream);
                if (cr != CUDA_SUCCESS)
                    break;
                batch_calls++;
                batch_bytes += total;
            }
            if (cr == CUDA_SUCCESS) {
                if (ctx->cuda_stream && ctx->sync_event && ctx->fn.EventRecord &&
                    ctx->fn.EventSynchronize) {
                    cr = ctx->fn.EventRecord(ctx->sync_event, ctx->cuda_stream);
                    if (cr == CUDA_SUCCESS)
                        cr = ctx->fn.EventSynchronize(ctx->sync_event);
                } else if (ctx->cuda_stream && ctx->fn.StreamSynchronize) {
                    cr = ctx->fn.StreamSynchronize(ctx->cuda_stream);
                } else {
                    cr = ctx->fn.CtxSynchronize();
                }
            }
            if (cr != CUDA_SUCCESS) {
                av_log(avctx, AV_LOG_ERROR, "nvjpeg2k: deferred planar DtoH failed (%d)\n", (int)cr);
                nvjpeg2k_thread_state_mark_cuda_unusable(ctx);
                ret = AVERROR_EXTERNAL;
                goto done;
            }
            if (sysmem_single_sync) {
                decode_pending = 0;
                av_log(avctx, AV_LOG_DEBUG, "nvjpeg2k: frame decode leave\n");
                decode_interval_open = 0;
            }
            ctx->dtoh_calls += batch_calls;
            ctx->dtoh_bytes += batch_bytes;
            ret = pack_frame(avctx, ctx, frame, pix_fmt, plane_map, ncomp,
                             comp_info, bpp, col, jp2_cs);
        }
        if (ret >= 0 && !sysmem_zc_planar) {
            ctx->pack_calls++;
            for (uint32_t c = 0; c < ncomp; c++)
                ctx->pack_bytes += (uint64_t)comp_info[c].component_width *
                                   comp_info[c].component_height * bpp;
        }
    } else {
        ret = 0;
    }
    if (ret == AVERROR_PATCHWELCOME) {
        av_frame_unref(frame);
        fallback = 1;
        sticky = 1;
        ret = 0;
        goto done;
    }
    if (ret < 0) {
        av_frame_unref(frame);
        goto done;
    }

    frame->flags |= AV_FRAME_FLAG_KEY;
    frame->pict_type = AV_PICTURE_TYPE_I;
    *got_frame = 1;
    ret = avpkt->size;

done:
    /* nvjpeg2kDecode() submits asynchronous work even though it returns on
     * the host. Drain it on every exit before the state can be reused or
     * destroyed, including a failed DtoH enqueue. */
    if (decode_pending) {
        if (ctx->cuda_stream && ctx->fn.StreamSynchronize)
            cr = ctx->fn.StreamSynchronize(ctx->cuda_stream);
        else if (ctx->fn.CtxSynchronize)
            cr = ctx->fn.CtxSynchronize();
        else
            cr = (CUresult)-1;
        if (cr != CUDA_SUCCESS) {
            av_log(avctx, AV_LOG_ERROR,
                   "nvjpeg2k: CUDA work synchronization failed during error cleanup (%d)\n",
                   (int)cr);
            nvjpeg2k_thread_state_mark_cuda_unusable(ctx);
            ret = AVERROR_EXTERNAL;
            fallback = 0;
            sticky = 0;
        }
        decode_pending = 0;
        if (decode_interval_open) {
            av_log(avctx, AV_LOG_DEBUG, "nvjpeg2k: frame decode leave\n");
            decode_interval_open = 0;
        }
    }
    if (fallback && sticky && sig.valid) {
        int cleanup_ret = free_device_mem(ctx);
        if (cleanup_ret < 0) {
            av_log(avctx, AV_LOG_ERROR,
                   "nvjpeg2k: failed to release decoder-owned CUDA buffers during fallback\n");
            ret = ret < 0 ? ret : cleanup_ret;
            fallback = 0;
            sticky = 0;
        }
        cleanup_ret = free_device_cache(ctx);
        if (cleanup_ret < 0) {
            av_log(avctx, AV_LOG_ERROR,
                   "nvjpeg2k: failed to release decoder device cache during fallback\n");
            ret = ret < 0 ? ret : cleanup_ret;
            fallback = 0;
            sticky = 0;
        }
        cleanup_ret = free_pinned_cache(ctx);
        if (cleanup_ret < 0) {
            av_log(avctx, AV_LOG_ERROR,
                   "nvjpeg2k: failed to release decoder pinned cache during fallback\n");
            ret = ret < 0 ? ret : cleanup_ret;
            fallback = 0;
            sticky = 0;
        }
        if (sticky)
            nvjpeg2k_thread_state_mark_unsupported(ctx, &sig);
    }
    if (ret < 0 && !fallback)
        av_frame_unref(frame);
    av_buffer_unref(&zc_buf_ref);
    {
        int leave_ret = cuda_leave(avctx, ctx, saved, switched);
        if (leave_ret < 0) {
            av_frame_unref(frame);
            *got_frame = 0;
            ret = leave_ret;
            fallback = 0;
        }
    }
    if (fallback)
        ret = sw_fallback(avctx, ctx, frame, got_frame, avpkt, &sig);
    return ret;
}

static int nvjpeg2k_decode_frame(AVCodecContext *avctx, AVFrame *frame,
                                 int *got_frame, AVPacket *avpkt)
{
    int ret = nvjpeg2k_decode_packet(avctx, frame, got_frame, avpkt);
    if (ret >= 0 && *got_frame) {
        int metadata_ret = attach_jp2_icc_profile(avctx, frame, avpkt);
        if (metadata_ret < 0) {
            av_frame_unref(frame);
            *got_frame = 0;
            return metadata_ret;
        }
    }
    return ret;
}

static void nvjpeg2k_decode_flush(AVCodecContext *avctx)
{
    NVJPEG2KContext *ctx = avctx->priv_data;
    ctx->neg_valid = 0;
    NVJPEG2KThreadState *state = nvjpeg2k_thread_state(ctx);
    if (state)
        atomic_store_explicit(&state->system_memory_output, 0,
                              memory_order_release);
    if (ctx->sw)
        avcodec_flush_buffers(ctx->sw);
}

static av_cold int nvjpeg2k_decode_close(AVCodecContext *avctx)
{
    NVJPEG2KContext *ctx = avctx->priv_data;
    CUcontext saved = NULL;
    CUresult cr;
    int switched = -1;
    int in_context = 0;
    int cleanup_cuda = 0;
    int retain_cuda_dlls = 0;
    int close_ret = 0;

    if (ctx->dtoh_calls || ctx->pack_calls || ctx->sysmem_zc_planar_frames)
        av_log(avctx, AV_LOG_INFO,
               "nvjpeg2k: transfer counters: DtoH calls=%" PRIu64
               " bytes=%" PRIu64 ", CPU pack calls=%" PRIu64
               " bytes=%" PRIu64 ", pinned planar frames=%" PRIu64 "\n",
               ctx->dtoh_calls, ctx->dtoh_bytes,
               ctx->pack_calls, ctx->pack_bytes,
               ctx->sysmem_zc_planar_frames);

    avcodec_free_context(&ctx->sw);
    av_buffer_unref(&ctx->hw_frames_ref);

    if (ctx->cuda_ctx) {
        switched = cuda_enter(avctx, ctx, &saved);
        if (switched >= 0)
            in_context = 1;
        else {
            av_log(avctx, AV_LOG_WARNING,
                   "nvjpeg2k: first CUDA context entry failed during close; retrying resource destruction\n");
            switched = cuda_enter(avctx, ctx, &saved);
            if (switched >= 0)
                in_context = 1;
            else
                av_log(avctx, AV_LOG_WARNING,
                       "nvjpeg2k: unable to enter CUDA context for resource destruction\n");
        }
    }

    cleanup_cuda = in_context;
    if (cleanup_cuda) {
        if (nvjpeg2k_thread_state_cuda_unusable(ctx)) {
            if (ctx->cuda_stream && ctx->fn.StreamSynchronize)
                cr = ctx->fn.StreamSynchronize(ctx->cuda_stream);
            else if (ctx->fn.CtxSynchronize)
                cr = ctx->fn.CtxSynchronize();
            else
                cr = (CUresult)-1;
            if (cr != CUDA_SUCCESS) {
                av_log(avctx, AV_LOG_WARNING,
                       "nvjpeg2k: final CUDA synchronization failed during close (%d); retaining CUDA resources\n",
                       (int)cr);
                cleanup_cuda = 0;
            }
        }
    }

    if (cleanup_cuda) {
        if (ctx->pack_module && ctx->fn.ModuleUnload) {
            CUresult cr = ctx->fn.ModuleUnload(ctx->pack_module);
            if (cr != CUDA_SUCCESS) {
                av_log(avctx, AV_LOG_WARNING,
                       "nvjpeg2k: cuModuleUnload(pack) failed (%d)\n", (int)cr);
                close_ret = close_ret < 0 ? close_ret : AVERROR_EXTERNAL;
                retain_cuda_dlls = 1;
            } else {
                ctx->pack_module = NULL;
                ctx->shift_kernel = NULL;
            }
        }
        if (ctx->xyz12_pack_module && ctx->fn.ModuleUnload) {
            CUresult cr = ctx->fn.ModuleUnload(ctx->xyz12_pack_module);
            if (cr != CUDA_SUCCESS) {
                av_log(avctx, AV_LOG_WARNING,
                       "nvjpeg2k: cuModuleUnload(xyz12) failed (%d)\n", (int)cr);
                close_ret = close_ret < 0 ? close_ret : AVERROR_EXTERNAL;
                retain_cuda_dlls = 1;
            } else {
                ctx->xyz12_pack_module = NULL;
                ctx->xyz12_pack_kernel = NULL;
            }
        }
        if (ctx->ya_pack_module && ctx->fn.ModuleUnload) {
            CUresult cr = ctx->fn.ModuleUnload(ctx->ya_pack_module);
            if (cr != CUDA_SUCCESS) {
                av_log(avctx, AV_LOG_WARNING,
                       "nvjpeg2k: cuModuleUnload(ya) failed (%d)\n", (int)cr);
                close_ret = close_ret < 0 ? close_ret : AVERROR_EXTERNAL;
                retain_cuda_dlls = 1;
            } else {
                ctx->ya_pack_module = NULL;
                ctx->ya_pack_kernel = NULL;
            }
        }
        if (ctx->sync_event && ctx->fn.EventDestroy) {
            CUresult cr = ctx->fn.EventDestroy(ctx->sync_event);
            if (cr != CUDA_SUCCESS) {
                av_log(avctx, AV_LOG_WARNING, "nvjpeg2k: cuEventDestroy failed (%d)\n", (int)cr);
                close_ret = close_ret < 0 ? close_ret : AVERROR_EXTERNAL;
                retain_cuda_dlls = 1;
            }
            ctx->sync_event = NULL;
        }
        if (ctx->cuda_stream && ctx->fn.StreamDestroyCU) {
            CUresult cr = ctx->fn.StreamDestroyCU(ctx->cuda_stream);
            if (cr != CUDA_SUCCESS) {
                av_log(avctx, AV_LOG_WARNING, "nvjpeg2k: cuStreamDestroy failed (%d)\n", (int)cr);
                close_ret = close_ret < 0 ? close_ret : AVERROR_EXTERNAL;
                retain_cuda_dlls = 1;
            }
            ctx->cuda_stream = NULL;
        }
        if (ctx->jpeg_stream && ctx->fn.StreamDestroy) {
            nvjpeg2kStatus_t st = ctx->fn.StreamDestroy(ctx->jpeg_stream);
            if (st != NVJPEG2K_STATUS_SUCCESS) {
                av_log(avctx, AV_LOG_WARNING, "nvjpeg2k: StreamDestroy failed (%d)\n", (int)st);
                close_ret = close_ret < 0 ? close_ret : AVERROR_EXTERNAL;
                retain_cuda_dlls = 1;
            }
            ctx->jpeg_stream = NULL;
        }
        if (ctx->decode_state && ctx->fn.DecodeStateDestroy) {
            nvjpeg2kStatus_t st = ctx->fn.DecodeStateDestroy(ctx->decode_state);
            if (st != NVJPEG2K_STATUS_SUCCESS) {
                av_log(avctx, AV_LOG_WARNING, "nvjpeg2k: DecodeStateDestroy failed (%d)\n", (int)st);
                close_ret = close_ret < 0 ? close_ret : AVERROR_EXTERNAL;
                retain_cuda_dlls = 1;
            }
            ctx->decode_state = NULL;
        }
        if (ctx->handle && ctx->fn.Destroy) {
            nvjpeg2kStatus_t st = ctx->fn.Destroy(ctx->handle);
            if (st != NVJPEG2K_STATUS_SUCCESS) {
                av_log(avctx, AV_LOG_WARNING, "nvjpeg2k: nvjpeg2kDestroy failed (%d)\n", (int)st);
                close_ret = close_ret < 0 ? close_ret : AVERROR_EXTERNAL;
                retain_cuda_dlls = 1;
            }
            ctx->handle = NULL;
        }
        {
            int cleanup_ret = free_device_mem(ctx);
            if (cleanup_ret < 0) {
                av_log(avctx, AV_LOG_WARNING,
                       "nvjpeg2k: failed to release decoder-owned CUDA buffers during close\n");
                close_ret = close_ret < 0 ? close_ret : cleanup_ret;
                retain_cuda_dlls = 1;
            }
            cleanup_ret = free_device_cache(ctx);
            if (cleanup_ret < 0) {
                av_log(avctx, AV_LOG_WARNING,
                       "nvjpeg2k: failed to release decoder device cache during close\n");
                close_ret = close_ret < 0 ? close_ret : cleanup_ret;
                retain_cuda_dlls = 1;
            }
            cleanup_ret = free_pinned_cache(ctx);
            if (cleanup_ret < 0) {
                av_log(avctx, AV_LOG_WARNING,
                       "nvjpeg2k: failed to release decoder pinned cache during close\n");
                close_ret = close_ret < 0 ? close_ret : cleanup_ret;
                retain_cuda_dlls = 1;
            }
        }
        {
            NVJPEG2KThreadState *tstate = nvjpeg2k_thread_state(ctx);
            if (tstate && tstate->pinned_frame_pool_ref) {
                NVJPEG2KPinnedFramePool *pool =
                    (NVJPEG2KPinnedFramePool *)tstate->pinned_frame_pool_ref->data;
                int pool_free_failed = 0;
                ff_mutex_lock(&pool->mutex);
                pool->closed = 1;
                if (!pool->retain_on_error && pool->mem_free_host) {
                    int out = 0;
                    size_t retained_bytes = 0;
                    for (int i = 0; i < pool->count; i++) {
                        if (!pool->slots[i])
                            continue;
                        if (pool->mem_free_host(pool->slots[i]) != CUDA_SUCCESS) {
                            pool->slots[out] = pool->slots[i];
                            pool->slot_sizes[out] = pool->slot_sizes[i];
                            retained_bytes += pool->slot_sizes[i];
                            out++;
                            pool_free_failed = 1;
                        }
                    }
                    if (pool_free_failed)
                        pool->retain_on_error = 1;
                    pool->count = out;
                    pool->total_bytes = retained_bytes;
                } else if (pool->retain_on_error) {
                    pool_free_failed = 1;
                }
                ff_mutex_unlock(&pool->mutex);
                if (pool_free_failed) {
                    av_log(avctx, AV_LOG_WARNING,
                           "nvjpeg2k: failed to release pinned frame pool during close\n");
                    close_ret = close_ret < 0 ? close_ret : AVERROR_EXTERNAL;
                    retain_cuda_dlls = 1;
                }
            }
        }
    } else {
        NVJPEG2KThreadState *tstate = nvjpeg2k_thread_state(ctx);
        int retained_pool = 0;
        if (tstate && tstate->pinned_frame_pool_ref) {
            NVJPEG2KPinnedFramePool *pool =
                (NVJPEG2KPinnedFramePool *)tstate->pinned_frame_pool_ref->data;
            ff_mutex_lock(&pool->mutex);
            pool->closed = 1;
            pool->retain_on_error = 1;
            ff_mutex_unlock(&pool->mutex);
            retained_pool = 1;
        }
        /* Do not destroy asynchronous CUDA state when context entry or the
         * final stream synchronization failed. Keep its DLLs loaded so any
         * in-flight work cannot branch into unloaded NVIDIA code. */
        retain_cuda_dlls = ctx->handle || ctx->decode_state || ctx->jpeg_stream ||
                           ctx->cuda_stream || ctx->sync_event || ctx->pack_module ||
                           ctx->xyz12_pack_module || ctx->ya_pack_module ||
                           ctx->sysmem_packed_dev || ctx->sysmem_packed_host ||
                           ctx->dev_cache_count > 0 || ctx->pinned_cache_count > 0 ||
                           ctx->dev_failed_count > 0 || ctx->pinned_failed_count > 0 ||
                           retained_pool;
        for (int i = 0; i < MAX_COMPONENTS; i++)
            retain_cuda_dlls |= !!ctx->dev_buf[i] || !!ctx->host_buf[i];
        if (retain_cuda_dlls) {
            av_log(avctx, AV_LOG_WARNING,
                   "nvjpeg2k: retaining CUDA resources and DLL references until process teardown\n");
            close_ret = close_ret < 0 ? close_ret : AVERROR_EXTERNAL;
        }
        /* A DtoH copy may still reference host_buf when synchronization has
         * failed. Retain pinned destinations along with device buffers and
         * the decoder state; releasing them would assume completion that has
         * not been established. */
    }

    /* Restore prior context only if we switched away from a different context. */
    if (cuda_leave(avctx, ctx, saved, switched) < 0) {
        av_log(avctx, AV_LOG_WARNING,
               "nvjpeg2k: failed to restore the previous CUDA context during close\n");
        close_ret = close_ret < 0 ? close_ret : AVERROR_EXTERNAL;
        retain_cuda_dlls = 1;
    }

    if (ctx->cuda_ctx && ctx->owns_cuda_ctx && !retain_cuda_dlls && ctx->fn.PrimaryCtxRelease) {
        ctx->fn.PrimaryCtxRelease(ctx->cuda_dev);
        ctx->cuda_ctx = NULL;
    } else if (ctx->owns_cuda_ctx) {
        ctx->cuda_ctx = NULL;
    }
    if (!ctx->owns_cuda_ctx)
        ctx->cuda_ctx = NULL;
    if (ctx->nvcuda_dll && !retain_cuda_dlls) {
        FreeLibrary(ctx->nvcuda_dll);
        ctx->nvcuda_dll = NULL;
    }
    if (ctx->nvjpeg2k_dll && !retain_cuda_dlls) {
        FreeLibrary(ctx->nvjpeg2k_dll);
        ctx->nvjpeg2k_dll = NULL;
    }

    /* Optionally restore GPU Power Management Mode (nvapi_restore=1) */
    nvapi_restore_pstate(avctx, ctx);
    av_buffer_unref(&ctx->thread_state_ref);
    av_buffer_unref(&ctx->ext_hw_device_ref);

    return close_ret;
}

static int nvjpeg2k_update_thread_context(AVCodecContext *dst,
                                         const AVCodecContext *src)
{
    NVJPEG2KContext *dst_ctx = dst->priv_data;
    const NVJPEG2KContext *src_ctx = src->priv_data;
    int ret;

    if (dst == src)
        return 0;

    ret = av_buffer_replace(&dst_ctx->thread_state_ref, src_ctx->thread_state_ref);
    if (ret < 0)
        return ret;
    ret = av_buffer_replace(&dst_ctx->hw_frames_ref, src_ctx->hw_frames_ref);
    if (ret < 0)
        return ret;
    ret = av_buffer_replace(&dst_ctx->ext_hw_device_ref, src_ctx->ext_hw_device_ref);
    if (ret < 0)
        return ret;
    dst_ctx->hw_sw_format   = src_ctx->hw_sw_format;
    dst_ctx->neg_valid      = src_ctx->neg_valid;
    dst_ctx->neg_sw_pix_fmt = src_ctx->neg_sw_pix_fmt;
    dst_ctx->neg_selected   = src_ctx->neg_selected;
    dst_ctx->neg_width      = src_ctx->neg_width;
    dst_ctx->neg_height     = src_ctx->neg_height;
    if (nvjpeg2k_thread_state_disables_gpu(dst_ctx)) {
        av_buffer_unref(&dst->hw_frames_ctx);
        av_buffer_unref(&dst_ctx->hw_frames_ref);
        dst_ctx->neg_valid = 0;
    }
    return 0;
}

static int nvjpeg2k_update_thread_context_for_user(AVCodecContext *dst,
                                                   const AVCodecContext *src)
{
    const NVJPEG2KContext *src_ctx = src->priv_data;

    if (!src_ctx->late_fallback_frame)
        return 0;

    dst->pix_fmt = src_ctx->late_pix_fmt;
    dst->sw_pix_fmt = src_ctx->late_pix_fmt;
    dst->width = src_ctx->late_width;
    dst->height = src_ctx->late_height;
    dst->profile = src_ctx->late_profile;
    dst->bits_per_raw_sample = src_ctx->late_bits_per_raw_sample;
    av_buffer_unref(&dst->hw_frames_ctx);
    return 0;
}

#else

typedef struct NVJPEG2KContext {
    AVClass *av_class;
    int      gpu_device;
    int      hw_pool_size;
    int      jp2_yuv_hint;
    int      nvapi_pstate_mode;
    int      nvapi_restore;
} NVJPEG2KContext;

static av_cold int nvjpeg2k_decode_init(AVCodecContext *avctx)
{
    av_log(avctx, AV_LOG_INFO, "nvjpeg2k: implemented on Windows only\n");
    return AVERROR_DECODER_NOT_FOUND;
}

static int nvjpeg2k_decode_frame(AVCodecContext *avctx, AVFrame *frame,
                                 int *got_frame, AVPacket *avpkt)
{
    (void)avctx;
    (void)frame;
    (void)avpkt;
    *got_frame = 0;
    return AVERROR_DECODER_NOT_FOUND;
}

static av_cold int nvjpeg2k_decode_close(AVCodecContext *avctx)
{
    (void)avctx;
    return 0;
}

static void nvjpeg2k_decode_flush(AVCodecContext *avctx)
{
    (void)avctx;
}

#endif

#define OFFSET(x) offsetof(NVJPEG2KContext, x)
#define FLAGS AV_OPT_FLAG_VIDEO_PARAM | AV_OPT_FLAG_DECODING_PARAM

static const AVOption options[] = {
    { "gpu", "NVIDIA GPU index", OFFSET(gpu_device), AV_OPT_TYPE_INT,
      { .i64 = 0 }, 0, 15, FLAGS },
    { "nvapi_pstate", "NVAPI power management mode (0=Adaptive, 1=MaxPerf, -1=Disabled)",
      OFFSET(nvapi_pstate_mode), AV_OPT_TYPE_INT, { .i64 = -1 }, -1, 1, FLAGS },
    { "nvapi_restore", "Restore the previous NVAPI power mode when the decoder closes (0=keep, 1=restore)",
      OFFSET(nvapi_restore), AV_OPT_TYPE_INT, { .i64 = 0 }, 0, 1, FLAGS },
    { "hw_pool_size", "Initial CUDA frame pool size (0=auto: 2 + extra_hw_frames, "
                      "or thread_count + 1 + extra_hw_frames with frame threads)",
      OFFSET(hw_pool_size), AV_OPT_TYPE_INT, { .i64 = 0 }, 0, 16, FLAGS },
    { "jp2_yuv_hint", "Color interpretation for raw 3-component JPEG 2000 "
                       "without JP2 color metadata",
      OFFSET(jp2_yuv_hint), AV_OPT_TYPE_INT, { .i64 = NVJPEG2K_YUV_HINT_AUTO },
      NVJPEG2K_YUV_HINT_AUTO, NVJPEG2K_YUV_HINT_RGB, FLAGS, .unit = "jp2_yuv_hint" },
    { "auto", "Use explicit JP2 color metadata or default raw components to RGB", 0,
      AV_OPT_TYPE_CONST, { .i64 = NVJPEG2K_YUV_HINT_AUTO }, INT_MIN, INT_MAX, FLAGS,
      .unit = "jp2_yuv_hint" },
    { "container", "Prefer a recognized container YUV matrix over MCT for "
                   "ambiguous raw streams", 0,
      AV_OPT_TYPE_CONST, { .i64 = NVJPEG2K_YUV_HINT_CONTAINER }, INT_MIN, INT_MAX, FLAGS,
      .unit = "jp2_yuv_hint" },
    { "rgb", "Treat raw 3-component streams without JP2 color metadata as RGB", 0,
      AV_OPT_TYPE_CONST, { .i64 = NVJPEG2K_YUV_HINT_RGB }, INT_MIN, INT_MAX, FLAGS,
      .unit = "jp2_yuv_hint" },
    { NULL },
};

static const AVClass nvjpeg2k_class = {
    .class_name = "jpeg2000_nvjpeg",
    .item_name  = av_default_item_name,
    .option     = options,
    .version    = LIBAVUTIL_VERSION_INT,
};

static const enum AVPixelFormat nvjpeg2k_pix_fmts[] = {
    AV_PIX_FMT_XYZ12LE,
    AV_PIX_FMT_YA8, AV_PIX_FMT_YA16LE,
    AV_PIX_FMT_GBRP, AV_PIX_FMT_GBRP10LE, AV_PIX_FMT_GBRP12LE, AV_PIX_FMT_GBRP16LE,
    AV_PIX_FMT_GBRAP, AV_PIX_FMT_GBRAP10LE, AV_PIX_FMT_GBRAP12LE, AV_PIX_FMT_GBRAP16LE,
    AV_PIX_FMT_YUV420P, AV_PIX_FMT_YUV420P10LE, AV_PIX_FMT_YUV420P12LE, AV_PIX_FMT_YUV420P16LE,
    AV_PIX_FMT_YUVA420P, AV_PIX_FMT_YUVA420P10LE, AV_PIX_FMT_YUVA420P16LE,
    AV_PIX_FMT_YUV422P, AV_PIX_FMT_YUV422P10LE, AV_PIX_FMT_YUV422P12LE, AV_PIX_FMT_YUV422P16LE,
    AV_PIX_FMT_YUVA422P, AV_PIX_FMT_YUVA422P10LE, AV_PIX_FMT_YUVA422P12LE, AV_PIX_FMT_YUVA422P16LE,
    AV_PIX_FMT_YUV440P, AV_PIX_FMT_YUV440P10LE, AV_PIX_FMT_YUV440P12LE,
    AV_PIX_FMT_YUV444P, AV_PIX_FMT_YUV444P10LE, AV_PIX_FMT_YUV444P12LE, AV_PIX_FMT_YUV444P16LE,
    AV_PIX_FMT_YUVA444P, AV_PIX_FMT_YUVA444P10LE, AV_PIX_FMT_YUVA444P12LE, AV_PIX_FMT_YUVA444P16LE,
    AV_PIX_FMT_GRAY8, AV_PIX_FMT_GRAY10LE, AV_PIX_FMT_GRAY12LE, AV_PIX_FMT_GRAY16LE,
    AV_PIX_FMT_NONE
};

#if CONFIG_CUDA
static const AVCodecHWConfigInternal *const nvjpeg2k_hw_configs[] = {
    &(const AVCodecHWConfigInternal) {
        .public = {
            .pix_fmt     = AV_PIX_FMT_CUDA,
            .methods     = AV_CODEC_HW_CONFIG_METHOD_HW_DEVICE_CTX,
            .device_type = AV_HWDEVICE_TYPE_CUDA,
        },
    },
    NULL,
};
#endif

const FFCodec ff_jpeg2000_nvjpeg_decoder = {
    .p.name         = "jpeg2000_nvjpeg",
    CODEC_LONG_NAME("JPEG 2000 (NVIDIA GPU, nvJPEG2000)"),
    .p.type         = AVMEDIA_TYPE_VIDEO,
    .p.id           = AV_CODEC_ID_JPEG2000,
    /* Each frame-thread instance owns its nvJPEG2000 state, parsed stream,
     * CUDA stream, and hardware-frame references. Decode synchronizes before
     * returning; fallback state shared by all workers is refcounted and locked. */
    .p.capabilities = AV_CODEC_CAP_FRAME_THREADS,
    .p.priv_class   = &nvjpeg2k_class,
    .p.wrapper_name = "nvjpeg2k",
    CODEC_PIXFMTS_ARRAY(nvjpeg2k_pix_fmts),
#if CONFIG_CUDA
    .hw_configs     = nvjpeg2k_hw_configs,
#endif
    .priv_data_size = sizeof(NVJPEG2KContext),
    .init           = nvjpeg2k_decode_init,
    .close          = nvjpeg2k_decode_close,
    .flush          = nvjpeg2k_decode_flush,
#ifdef _WIN32
    UPDATE_THREAD_CONTEXT(nvjpeg2k_update_thread_context),
    UPDATE_THREAD_CONTEXT_FOR_USER(nvjpeg2k_update_thread_context_for_user),
#endif
    FF_CODEC_DECODE_CB(nvjpeg2k_decode_frame),
    .caps_internal  = FF_CODEC_CAP_NOT_INIT_THREADSAFE | FF_CODEC_CAP_INIT_CLEANUP |
                      FF_CODEC_CAP_ICC_PROFILES,
};
