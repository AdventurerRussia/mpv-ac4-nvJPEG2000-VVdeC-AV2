#!/usr/bin/env python3
"""Create a temporary nvjpeg2kdec.c variant with opt-in fault hooks."""

from __future__ import annotations

import argparse
import sys
from pathlib import Path


def replace_once(text: str, old: str, new: str, label: str) -> str:
    count = text.count(old)
    if count != 1:
        raise ValueError(f"expected one injection anchor for {label}, found {count}")
    return text.replace(old, new, 1)


def overlay(source: str, mutation: str = "None") -> str:
    if "NVJ2K_FI" in source or "NVJ2K_FAULT_INJECTION" in source:
        raise ValueError("base decoder source already contains fault-injection markers")

    source = replace_once(
        source,
        "#include <stdatomic.h>\n",
        "#include <stdatomic.h>\n#ifdef NVJ2K_FAULT_INJECTION\n"
        "#include <limits.h>\n#include <stdlib.h>\n"
        "#include \"libavutil/avstring.h\"\n#endif\n",
        "standard includes",
    )
    source = replace_once(
        source,
        "#define NVJPEG2K_ALLOC_CACHE_SLOTS 64\n",
        "#define NVJPEG2K_ALLOC_CACHE_SLOTS 64\n"
        "#ifdef NVJ2K_FAULT_INJECTION\n"
        "/* Shrink only the diagnostic cache so an eviction reaches cuMemFree. */\n"
        "#undef NVJPEG2K_ALLOC_CACHE_SLOTS\n"
        "#define NVJPEG2K_ALLOC_CACHE_SLOTS 1\n"
        "#endif\n",
        "FI allocator cache size",
    )
    source = replace_once(
        source,
        "    atomic_int system_memory_output;\n"
        "    /* Shared zero-copy pinned output pool for system-memory frames. */\n"
        "    AVBufferRef *pinned_frame_pool_ref;\n} NVJPEG2KThreadState;",
        "    atomic_int system_memory_output;\n"
        "#ifdef NVJ2K_FAULT_INJECTION\n"
        "    atomic_int fi_packet_index;\n"
        "#endif\n"
        "    /* Shared zero-copy pinned output pool for system-memory frames. */\n"
        "    AVBufferRef *pinned_frame_pool_ref;\n"
        "} NVJPEG2KThreadState;",
        "shared packet index",
    )
    source = replace_once(
        source,
        "typedef struct NVJPEG2KCachedBlock {\n    void  *ptr;\n    size_t size;\n} NVJPEG2KCachedBlock;\n",
        "typedef struct NVJPEG2KCachedBlock {\n    void  *ptr;\n    size_t size;\n} NVJPEG2KCachedBlock;\n"
        "#ifdef NVJ2K_FAULT_INJECTION\n"
        "#define NVJPEG2K_FI_MAX_POINTS 8\n"
        "typedef struct NVJPEG2KFaultPoint {\n"
        "    char name[32];\n    int start_frame;\n    int count;\n    int value;\n"
        "} NVJPEG2KFaultPoint;\n#endif\n",
        "fault point type",
    )
    source = replace_once(
        source,
        "    int                   nvapi_prev_exists;    /* setting was present before we changed it */\n} NVJPEG2KContext;",
        "    int                   nvapi_prev_exists;    /* setting was present before we changed it */\n"
        "#ifdef NVJ2K_FAULT_INJECTION\n"
        "    NVJPEG2KFaultPoint    fi_points[NVJPEG2K_FI_MAX_POINTS];\n"
        "    int                   fi_point_count;\n    int                   fi_frame;\n"
        "#endif\n} NVJPEG2KContext;",
        "fault point context fields",
    )

    helpers = r'''#ifdef NVJ2K_FAULT_INJECTION
static int nvjpeg2k_fi_parse_int(const char *text, int *value)
{
    char *end = NULL;
    long parsed;
    if (!text || !*text)
        return 0;
    parsed = strtol(text, &end, 10);
    if (!end || *end || parsed < INT_MIN || parsed > INT_MAX)
        return 0;
    *value = (int)parsed;
    return 1;
}

static int nvjpeg2k_fi_known_point(const char *name)
{
    return !strcmp(name, "hwbuf_alloc") || !strcmp(name, "parse_status") ||
           !strcmp(name, "decode_status") || !strcmp(name, "cuda_enter_close") ||
           !strcmp(name, "thread_ids") || !strcmp(name, "free_status") ||
           !strcmp(name, "owned_free_status");
}

static void nvjpeg2k_fi_init(AVCodecContext *avctx, NVJPEG2KContext *ctx)
{
    const char *setting = getenv("NVJ2K_FI");
    char *copy, *save = NULL, *entry;
    ctx->fi_frame = -1;
    if (!setting || !*setting)
        return;
    copy = av_strdup(setting);
    if (!copy) {
        av_log(avctx, AV_LOG_WARNING, "NVJ2K_FI: unable to copy fault-injection configuration\n");
        return;
    }
    entry = av_strtok(copy, ";", &save);
    while (entry && ctx->fi_point_count < NVJPEG2K_FI_MAX_POINTS) {
        char *field_save = NULL;
        char *name = av_strtok(entry, ":", &field_save);
        char *frame_text = av_strtok(NULL, ":", &field_save);
        char *count_text = av_strtok(NULL, ":", &field_save);
        char *value_text = av_strtok(NULL, ":", &field_save);
        NVJPEG2KFaultPoint point = { 0 };
        if (name && nvjpeg2k_fi_known_point(name) &&
            nvjpeg2k_fi_parse_int(frame_text, &point.start_frame) &&
            nvjpeg2k_fi_parse_int(count_text, &point.count) &&
            point.count > 0 && point.start_frame >= 0 &&
            (!value_text || nvjpeg2k_fi_parse_int(value_text, &point.value))) {
            av_strlcpy(point.name, name, sizeof(point.name));
            ctx->fi_points[ctx->fi_point_count++] = point;
        } else {
            av_log(avctx, AV_LOG_WARNING, "NVJ2K_FI: ignoring invalid fault point '%s'\n", entry);
        }
        entry = av_strtok(NULL, ";", &save);
    }
    if (ctx->fi_point_count)
        av_log(avctx, AV_LOG_INFO, "NVJ2K_FI: configured %d fault point(s)\n", ctx->fi_point_count);
    av_free(copy);
}

static int nvjpeg2k_fi_should_fire(NVJPEG2KContext *ctx, const char *name,
                                    int frame, int *value)
{
    for (int i = 0; i < ctx->fi_point_count; i++) {
        NVJPEG2KFaultPoint *point = &ctx->fi_points[i];
        if (!strcmp(point->name, name) && frame >= point->start_frame &&
            frame - point->start_frame < point->count) {
            if (value)
                *value = point->value;
            return 1;
        }
    }
    return 0;
}

static int nvjpeg2k_fi_thread_ids_enabled(NVJPEG2KContext *ctx)
{
    return nvjpeg2k_fi_should_fire(ctx, "thread_ids", 0, NULL);
}

static void nvjpeg2k_fi_log_thread(NVJPEG2KContext *ctx, const char *event)
{
    if (nvjpeg2k_fi_thread_ids_enabled(ctx))
        av_log(NULL, AV_LOG_INFO, "NVJ2K_FI thread_ids event=%s ctx=%p tid=%lu\n",
               event, (void *)ctx, (unsigned long)GetCurrentThreadId());
}
#endif
'''
    source = replace_once(
        source,
        "} NVJPEG2KContext;\n\n\nstatic enum AVPixelFormat nvjpeg2k_hw_sw_format",
        "} NVJPEG2KContext;\n\n\n" + helpers + "\nstatic enum AVPixelFormat nvjpeg2k_hw_sw_format",
        "FI helpers",
    )

    source = replace_once(
        source,
        "static int cuda_free_device_checked(NVJPEG2KContext *ctx, CUdeviceptr ptr,\n"
        "                                    const char *where)\n{\n"
        "    CUresult cr;\n\n"
        "    if (!ptr)\n        return 0;\n",
        "static int cuda_free_device_checked(NVJPEG2KContext *ctx, CUdeviceptr ptr,\n"
        "                                    const char *where)\n{\n"
        "    CUresult cr;\n\n"
        "    if (!ptr)\n        return 0;\n"
        "#ifdef NVJ2K_FAULT_INJECTION\n"
        "    if (nvjpeg2k_fi_should_fire(ctx, \"owned_free_status\", ctx->fi_frame, NULL)) {\n"
        "        av_log(NULL, AV_LOG_WARNING,\n"
        "               \"NVJ2K_FI: owned_free_status device (%s)\\n\", where);\n"
        "        return AVERROR_EXTERNAL;\n"
        "    }\n"
        "#endif\n",
        "decoder-owned device free failure injection",
    )
    source = replace_once(
        source,
        "static int cuda_free_host_checked(NVJPEG2KContext *ctx, void *ptr,\n"
        "                                  const char *where)\n{\n"
        "    CUresult cr;\n\n"
        "    if (!ptr)\n        return 0;\n",
        "static int cuda_free_host_checked(NVJPEG2KContext *ctx, void *ptr,\n"
        "                                  const char *where)\n{\n"
        "    CUresult cr;\n\n"
        "    if (!ptr)\n        return 0;\n"
        "#ifdef NVJ2K_FAULT_INJECTION\n"
        "    if (nvjpeg2k_fi_should_fire(ctx, \"owned_free_status\", ctx->fi_frame, NULL)) {\n"
        "        av_log(NULL, AV_LOG_WARNING,\n"
        "               \"NVJ2K_FI: owned_free_status host (%s)\\n\", where);\n"
        "        return AVERROR_EXTERNAL;\n"
        "    }\n"
        "#endif\n",
        "decoder-owned host free failure injection",
    )

    source = replace_once(
        source,
        "    atomic_init(&state->system_memory_output, 0);\n",
        "    atomic_init(&state->system_memory_output, 0);\n"
        "#ifdef NVJ2K_FAULT_INJECTION\n"
        "    atomic_init(&state->fi_packet_index, 0);\n"
        "#endif\n",
        "shared packet index initialization",
    )
    source = replace_once(
        source,
        "    ret = nvjpeg2k_thread_state_init(ctx);\n    if (ret < 0)\n        return ret;\n",
        "    ret = nvjpeg2k_thread_state_init(ctx);\n    if (ret < 0)\n        return ret;\n"
        "#ifdef NVJ2K_FAULT_INJECTION\n    nvjpeg2k_fi_init(avctx, ctx);\n#endif\n",
        "FI configuration read in init",
    )

    callback_anchors = (
        ("static int nv_dev_malloc(void *opaque, void **ptr, size_t size, void *stream)\n{\n"
         "    NVJPEG2KContext *ctx = opaque;\n", "nv_dev_malloc", "nv_dev_malloc"),
        ("static int nv_dev_free(void *opaque, void *ptr, size_t size, void *stream)\n{\n"
         "    NVJPEG2KContext *ctx = opaque;\n", "nv_dev_free", "nv_dev_free"),
        ("static int nv_pinned_malloc(void *opaque, void **ptr, size_t size, void *stream)\n{\n"
         "    NVJPEG2KContext *ctx = opaque;\n", "nv_pinned_malloc", "nv_pinned_malloc"),
        ("static int nv_pinned_free(void *opaque, void *ptr, size_t size, void *stream)\n{\n"
         "    NVJPEG2KContext *ctx = opaque;\n", "nv_pinned_free", "nv_pinned_free"),
    )
    for anchor, event, label in callback_anchors:
        source = replace_once(
            source,
            anchor,
            anchor + "#ifdef NVJ2K_FAULT_INJECTION\n"
            f"    nvjpeg2k_fi_log_thread(ctx, \"{event}\");\n"
            "#endif\n",
            label + " thread marker",
        )

    source = replace_once(
        source,
        "    if (rounded <= min_size) {\n"
        "        cr = ctx->fn.MemFree ?\n"
        "             ctx->fn.MemFree((CUdeviceptr)(uintptr_t)ptr) : (CUresult)-1;\n",
        "    if (rounded <= min_size) {\n"
        "#ifdef NVJ2K_FAULT_INJECTION\n"
        "        if (nvjpeg2k_fi_should_fire(ctx, \"free_status\", ctx->fi_frame, NULL)) {\n"
        "            av_log(NULL, AV_LOG_WARNING, \"NVJ2K_FI: free_status device\\n\");\n"
        "            cr = (CUresult)1;\n"
        "        } else\n"
        "#endif\n"
        "        cr = ctx->fn.MemFree ?\n"
        "             ctx->fn.MemFree((CUdeviceptr)(uintptr_t)ptr) : (CUresult)-1;\n",
        "device direct free failure injection",
    )
    source = replace_once(
        source,
        "    cr = ctx->fn.MemFree ?\n"
        "         ctx->fn.MemFree((CUdeviceptr)(uintptr_t)ctx->dev_cache[min_idx].ptr) :\n"
        "         (CUresult)-1;\n",
        "#ifdef NVJ2K_FAULT_INJECTION\n"
        "    if (nvjpeg2k_fi_should_fire(ctx, \"free_status\", ctx->fi_frame, NULL)) {\n"
        "        av_log(NULL, AV_LOG_WARNING, \"NVJ2K_FI: free_status device\\n\");\n"
        "        cr = (CUresult)1;\n"
        "    } else\n"
        "#endif\n"
        "    cr = ctx->fn.MemFree ?\n"
        "         ctx->fn.MemFree((CUdeviceptr)(uintptr_t)ctx->dev_cache[min_idx].ptr) :\n"
        "         (CUresult)-1;\n",
        "device cache eviction failure injection",
    )
    source = replace_once(
        source,
        "    if (rounded <= min_size) {\n"
        "        cr = ctx->fn.MemFreeHost ? ctx->fn.MemFreeHost(ptr) : (CUresult)-1;\n",
        "    if (rounded <= min_size) {\n"
        "#ifdef NVJ2K_FAULT_INJECTION\n"
        "        if (nvjpeg2k_fi_should_fire(ctx, \"free_status\", ctx->fi_frame, NULL)) {\n"
        "            av_log(NULL, AV_LOG_WARNING, \"NVJ2K_FI: free_status pinned\\n\");\n"
        "            cr = (CUresult)1;\n"
        "        } else\n"
        "#endif\n"
        "        cr = ctx->fn.MemFreeHost ? ctx->fn.MemFreeHost(ptr) : (CUresult)-1;\n",
        "pinned direct free failure injection",
    )
    source = replace_once(
        source,
        "    cr = ctx->fn.MemFreeHost ? ctx->fn.MemFreeHost(ctx->pinned_cache[min_idx].ptr) :\n"
        "         (CUresult)-1;\n",
        "#ifdef NVJ2K_FAULT_INJECTION\n"
        "    if (nvjpeg2k_fi_should_fire(ctx, \"free_status\", ctx->fi_frame, NULL)) {\n"
        "        av_log(NULL, AV_LOG_WARNING, \"NVJ2K_FI: free_status pinned\\n\");\n"
        "        cr = (CUresult)1;\n"
        "    } else\n"
        "#endif\n"
        "    cr = ctx->fn.MemFreeHost ? ctx->fn.MemFreeHost(ctx->pinned_cache[min_idx].ptr) :\n"
        "         (CUresult)-1;\n",
        "pinned cache eviction failure injection",
    )

    source = replace_once(
        source,
        "    if (!avpkt->data || avpkt->size <= 0)\n        return 0;\n\n    parse_hints(avpkt->data, avpkt->size, &rsiz, &mct, &bad_off,\n",
        "    if (!avpkt->data || avpkt->size <= 0)\n        return 0;\n"
        "#ifdef NVJ2K_FAULT_INJECTION\n"
        "    {\n        NVJPEG2KThreadState *state = nvjpeg2k_thread_state(ctx);\n"
        "        ctx->fi_frame = state ? atomic_fetch_add_explicit(&state->fi_packet_index, 1,\n"
        "                                                          memory_order_relaxed) : 0;\n    }\n"
        "#endif\n\n    parse_hints(avpkt->data, avpkt->size, &rsiz, &mct, &bad_off,\n",
        "packet frame index",
    )

    source = replace_once(
        source,
        "    st = ctx->fn.StreamParse(ctx->handle, avpkt->data, (size_t)avpkt->size,\n"
        "                             0, 0, ctx->jpeg_stream);\n",
        "    st = ctx->fn.StreamParse(ctx->handle, avpkt->data, (size_t)avpkt->size,\n"
        "                             0, 0, ctx->jpeg_stream);\n"
        "#ifdef NVJ2K_FAULT_INJECTION\n"
        "    {\n        int injected_status;\n"
        "        if (nvjpeg2k_fi_should_fire(ctx, \"parse_status\", ctx->fi_frame, &injected_status)) {\n"
        "            av_log(avctx, AV_LOG_WARNING, \"NVJ2K_FI: parse_status frame=%d status=%d\\n\",\n"
        "                   ctx->fi_frame, injected_status);\n"
        "            st = (nvjpeg2kStatus_t)injected_status;\n        }\n    }\n#endif\n",
        "parse status injection",
    )
    source = replace_once(
        source,
        "                ret = av_hwframe_get_buffer(ctx->hw_frames_ref, frame, 0);\n",
        "#ifdef NVJ2K_FAULT_INJECTION\n"
        "                if (nvjpeg2k_fi_should_fire(ctx, \"hwbuf_alloc\", ctx->fi_frame, NULL)) {\n"
        "                    ret = AVERROR(ENOMEM);\n"
        "                    av_log(avctx, AV_LOG_WARNING, \"NVJ2K_FI: hwbuf_alloc frame=%d error=%d\\n\",\n"
        "                           ctx->fi_frame, ret);\n"
        "                } else {\n"
        "                    ret = av_hwframe_get_buffer(ctx->hw_frames_ref, frame, 0);\n                }\n"
        "#else\n                ret = av_hwframe_get_buffer(ctx->hw_frames_ref, frame, 0);\n#endif\n",
        "CUDA frame allocation injection",
    )
    source = replace_once(
        source,
        "    av_log(avctx, AV_LOG_DEBUG, \"nvjpeg2k: frame decode enter\\n\");\n"
        "    st = ctx->fn.Decode(ctx->handle, ctx->decode_state, ctx->jpeg_stream,\n"
        "                        &decoded_img, ctx->cuda_stream);\n",
        "    av_log(avctx, AV_LOG_DEBUG, \"nvjpeg2k: frame decode enter\\n\");\n"
        "#ifdef NVJ2K_FAULT_INJECTION\n    nvjpeg2k_fi_log_thread(ctx, \"decode\");\n#endif\n"
        "    st = ctx->fn.Decode(ctx->handle, ctx->decode_state, ctx->jpeg_stream,\n"
        "                        &decoded_img, ctx->cuda_stream);\n"
        "#ifdef NVJ2K_FAULT_INJECTION\n"
        "    {\n        int injected_status;\n"
        "        if (nvjpeg2k_fi_should_fire(ctx, \"decode_status\", ctx->fi_frame, &injected_status)) {\n"
        "            av_log(avctx, AV_LOG_WARNING, \"NVJ2K_FI: decode_status frame=%d status=%d\\n\",\n"
        "                   ctx->fi_frame, injected_status);\n"
        "            st = (nvjpeg2kStatus_t)injected_status;\n        }\n    }\n#endif\n",
        "decode status injection",
    )
    source = replace_once(
        source,
        "    nvjpeg2k_thread_state_end_decode(ctx);\n",
        "    nvjpeg2k_thread_state_end_decode(ctx);\n"
        "#ifdef NVJ2K_FAULT_INJECTION\n    nvjpeg2k_fi_log_thread(ctx, \"decode_end\");\n#endif\n",
        "Decode callback scope end marker",
    )
    source = replace_once(
        source,
        "    if (ctx->cuda_ctx) {\n        switched = cuda_enter(avctx, ctx, &saved);\n",
        "    if (ctx->cuda_ctx) {\n#ifdef NVJ2K_FAULT_INJECTION\n"
        "        if (nvjpeg2k_fi_should_fire(ctx, \"cuda_enter_close\", 0, NULL)) {\n"
        "            switched = AVERROR_EXTERNAL;\n"
        "            av_log(avctx, AV_LOG_WARNING, \"NVJ2K_FI: cuda_enter_close first entry failed\\n\");\n"
        "        } else {\n            switched = cuda_enter(avctx, ctx, &saved);\n        }\n"
        "#else\n        switched = cuda_enter(avctx, ctx, &saved);\n#endif\n",
        "close context entry injection",
    )
    if mutation == "R5":
        source = replace_once(
            source,
            "                    av_log(avctx, AV_LOG_WARNING,\n"
            "                           \"nvjpeg2k: CUDA frame allocation failed (%d), using system-memory output\\n\",\n"
            "                           ret);\n"
            "                    av_frame_unref(frame);\n"
            "                    av_buffer_unref(&avctx->hw_frames_ctx);\n"
            "                    av_buffer_unref(&ctx->hw_frames_ref);\n"
            "                    ctx->hw_sw_format = AV_PIX_FMT_NONE;\n"
            "                    ctx->neg_sw_pix_fmt = pix_fmt;\n"
            "                    ctx->neg_selected = pix_fmt;\n"
            "                    ctx->neg_width = img_info.image_width;\n"
            "                    ctx->neg_height = img_info.image_height;\n"
            "                    ctx->neg_valid = 1;\n"
            "                    if (thread_state)\n"
            "                        atomic_store_explicit(&thread_state->system_memory_output, 1,\n"
            "                                              memory_order_release);\n"
            "                    avctx->pix_fmt = pix_fmt;\n"
            "                    avctx->sw_pix_fmt = pix_fmt;",
            "                    av_log(avctx, AV_LOG_WARNING,\n"
            "                           \"nvjpeg2k: CUDA frame allocation failed (%d)\\n\", ret);\n"
            "                    goto done;",
            "R5 pre-fix allocation failure mutation",
        )
    elif mutation == "R4":
        source = replace_once(
            source,
            "            sticky = 0;\n"
            "        } else if (status_is_corrupt(st)) {\n"
            "            fallback = 1;\n"
            "            sticky = 0;\n"
            "        } else {\n",
            "            sticky = 1;\n"
            "        } else if (status_is_corrupt(st)) {\n"
            "            fallback = 1;\n"
            "            sticky = 0;\n"
            "        } else {\n",
            "R4 pre-fix sticky Decode mutation",
        )
    elif mutation == "R10":
        source = replace_once(
            source,
            "           st == NVJPEG2K_STATUS_IMPLEMENTATION_NOT_SUPPORTED ||\n"
            "           st == NVJPEG2K_STATUS_TILE_TOO_LARGE;",
            "           st == NVJPEG2K_STATUS_IMPLEMENTATION_NOT_SUPPORTED;",
            "R10 pre-fix unknown status mutation",
        )
    elif mutation == "R12":
        source = replace_once(
            source,
            "            nvjpeg2kStatus_t st = ctx->fn.DecodeStateDestroy(ctx->decode_state);\n",
            "            nvjpeg2kStatus_t st = ctx->fn.DecodeStateDestroy(ctx->decode_state);\n"
            "#ifdef NVJ2K_FAULT_INJECTION\n"
            "            if (nvjpeg2k_fi_should_fire(ctx, \"free_status\", ctx->fi_frame, NULL)) {\n"
            "                av_log(NULL, AV_LOG_WARNING, \"NVJ2K_FI: free_status decode_state\\n\");\n"
            "                st = NVJPEG2K_STATUS_ALLOCATOR_FAILURE;\n"
            "            }\n"
            "#endif\n",
            "R12 allocator destruction failure injection",
        )
        source = replace_once(
            source,
            "        cr = ctx->fn.MemFree ?\n"
            "             ctx->fn.MemFree((CUdeviceptr)(uintptr_t)ptr) : (CUresult)-1;\n"
            "        return cr == CUDA_SUCCESS ? 0 : -1;\n",
            "        cr = ctx->fn.MemFree ?\n"
            "             ctx->fn.MemFree((CUdeviceptr)(uintptr_t)ptr) : (CUresult)-1;\n"
            "        return 0;\n",
            "R12 pre-fix device free error masking mutation",
        )
        source = replace_once(
            source,
            "    if (cr != CUDA_SUCCESS)\n"
            "        return -1;\n"
            "    ctx->dev_cache[min_idx] = (NVJPEG2KCachedBlock){ ptr, rounded };\n",
            "    if (cr != CUDA_SUCCESS)\n"
            "        return 0;\n"
            "    ctx->dev_cache[min_idx] = (NVJPEG2KCachedBlock){ ptr, rounded };\n",
            "R12 pre-fix device eviction error masking mutation",
        )
        source = replace_once(
            source,
            "        cr = ctx->fn.MemFreeHost ? ctx->fn.MemFreeHost(ptr) : (CUresult)-1;\n"
            "        return cr == CUDA_SUCCESS ? 0 : -1;\n",
            "        cr = ctx->fn.MemFreeHost ? ctx->fn.MemFreeHost(ptr) : (CUresult)-1;\n"
            "        return 0;\n",
            "R12 pre-fix pinned free error masking mutation",
        )
        source = replace_once(
            source,
            "    if (cr != CUDA_SUCCESS)\n"
            "        return -1;\n"
            "    ctx->pinned_cache[min_idx] = (NVJPEG2KCachedBlock){ ptr, rounded };\n",
            "    if (cr != CUDA_SUCCESS)\n"
            "        return 0;\n"
            "    ctx->pinned_cache[min_idx] = (NVJPEG2KCachedBlock){ ptr, rounded };\n",
            "R12 pre-fix pinned eviction error masking mutation",
        )
    elif mutation == "R9":
        source = replace_once(
            source,
            "        if (switched >= 0)\n"
            "            in_context = 1;\n"
            "        else {\n"
            "            av_log(avctx, AV_LOG_WARNING,\n"
            "                   \"nvjpeg2k: first CUDA context entry failed during close; retrying resource destruction\\n\");\n"
            "            switched = cuda_enter(avctx, ctx, &saved);\n"
            "            if (switched >= 0)\n"
            "                in_context = 1;\n"
            "            else\n"
            "                av_log(avctx, AV_LOG_WARNING,\n"
            "                       \"nvjpeg2k: unable to enter CUDA context for resource destruction\\n\");\n"
            "        }",
            "        if (switched >= 0)\n"
            "            in_context = 1;\n"
            "        else {\n"
            "            av_log(avctx, AV_LOG_WARNING,\n"
            "                   \"NVJ2K_FI: mutated close path skips retry and cleanup\\n\");\n"
            "        }",
            "R9 pre-fix close retry mutation",
        )
    source = replace_once(
        source,
        "        if (ctx->handle && ctx->fn.Destroy) {\n            nvjpeg2kStatus_t st = ctx->fn.Destroy(ctx->handle);\n",
        "        if (ctx->handle && ctx->fn.Destroy) {\n#ifdef NVJ2K_FAULT_INJECTION\n"
        "            nvjpeg2k_fi_log_thread(ctx, \"destroy\");\n#endif\n"
        "            nvjpeg2kStatus_t st = ctx->fn.Destroy(ctx->handle);\n",
        "Destroy thread marker",
    )
    source = replace_once(
        source,
        "            ctx->handle = NULL;\n        }\n        {\n            int cleanup_ret = free_device_mem(ctx);",
        "            ctx->handle = NULL;\n"
        "#ifdef NVJ2K_FAULT_INJECTION\n            nvjpeg2k_fi_log_thread(ctx, \"destroy_end\");\n#endif\n        }\n"
        "        {\n            int cleanup_ret = free_device_mem(ctx);",
        "Destroy callback scope end marker",
    )
    source = replace_once(
        source,
        "        {\n            NVJPEG2KThreadState *tstate = nvjpeg2k_thread_state(ctx);\n",
        "#ifdef NVJ2K_FAULT_INJECTION\n"
        "        {\n            int remaining_dev_bufs = 0, remaining_host_bufs = 0;\n"
        "            for (int i = 0; i < MAX_COMPONENTS; i++) {\n"
        "                remaining_dev_bufs += !!ctx->dev_buf[i];\n"
        "                remaining_host_bufs += !!ctx->host_buf[i];\n"
        "            }\n"
        "            av_log(avctx, AV_LOG_INFO, \"NVJ2K_FI: close_cleanup_complete dev_bufs=%d host_bufs=%d dev_cache=%d pinned_cache=%d cuda_stream=%d jpeg_stream=%d decode_state=%d handle=%d\\n\",\n"
        "                   remaining_dev_bufs, remaining_host_bufs, ctx->dev_cache_count,\n"
        "                   ctx->pinned_cache_count, !!ctx->cuda_stream, !!ctx->jpeg_stream,\n"
        "                   !!ctx->decode_state, !!ctx->handle);\n        }\n"
        "#endif\n        {\n            NVJPEG2KThreadState *tstate = nvjpeg2k_thread_state(ctx);\n",
        "close cleanup counter marker",
    )
    return source


def main() -> int:
    parser = argparse.ArgumentParser()
    parser.add_argument("--source", type=Path, required=True)
    parser.add_argument("--output", type=Path, required=True)
    parser.add_argument("--mutation", choices=("None", "R4", "R5", "R9", "R10", "R12"), default="None")
    args = parser.parse_args()
    try:
        content = overlay(args.source.read_text(encoding="utf-8", errors="replace"), args.mutation)
        args.output.parent.mkdir(parents=True, exist_ok=True)
        args.output.write_text(content, encoding="utf-8", newline="")
    except (OSError, ValueError) as exc:
        print(f"FI overlay error: {exc}", file=sys.stderr)
        return 1
    print(f"temporary fault-injection decoder source written: {args.output}")
    return 0


if __name__ == "__main__":
    sys.exit(main())
