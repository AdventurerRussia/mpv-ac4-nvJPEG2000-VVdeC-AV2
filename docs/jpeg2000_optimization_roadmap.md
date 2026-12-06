# JPEG 2000 (`jpeg2000_nvjpeg`) Optimization & Memory Roadmap

Target file: `src/ffmpeg-upstream/libavcodec/nvjpeg2kdec.c` (and `nvjpeg2k_loader.h` where applicable).

## Status Table

| № | Задача | Что улучшает | Сложность | Статус | Примечания / тестирование |
|---|---|---|---|---|---|
| 1 | Убрать `thread_count = 1` в `sw_fallback()` (`FF_THREAD_SLICE` + `avctx->thread_count`) | CPU скорость на fallback-потоках (`YA8`, `NLT3`, `bad_off`) | Низкая | `DONE` | В `sw_fallback()` выставляется `FF_THREAD_SLICE` и `avctx->thread_count > 1 ? avctx->thread_count : 0`; добавлен тест `tests/test_t19_sw_fallback_threads.c` (3/3 PASS, проверка синхронного e2e декодирования `YA8` через `avcodec-63.dll`), `run_all_tests.ps1` (16/16 PASS). |
| 2 | Освобождать `dev_buf` / `host_buf` при переходе в `use_hw == 1` или sticky `sw_fallback` | RAM (pinned) + VRAM | Низкая | `DONE` | Исправлено в `nvjpeg2kdec.c`; добавлен GPU-free набор тестов `tests/test_t16_mem_cleanup.c` (4/4 PASS). |
| 3 | Кэшировать результат `ff_get_format()` при неизменных `pix_fmt`, `width`, `height` | CPU overhead на каждом кадре | Низкая | `DONE` | Кэшируются `neg_sw_pix_fmt`, `neg_selected`, `neg_width`, `neg_height`; сброс при смене формата/разрешения, потере `hw_frames_ctx`, ошибке `prepare_hw_frames` и в `flush()`; добавлен тест `tests/test_t20_get_format_cache.c` (4/4 PASS), `run_all_tests.ps1` (17/17 PASS). |
| 4 | Заменить `NULL` stream + `cuCtxSynchronize()` на выделенный `CU_STREAM_NON_BLOCKING` `CUstream` + `cuStreamSynchronize()` | GPU + CPU (меньше stalls при работе с `mpv`) | Низкая / Средняя | `DONE` | Исправлено в `nvjpeg2k_loader.h` и `nvjpeg2kdec.c` (`cuStreamCreate`, `cuStreamDestroy_v2`, `cuStreamSynchronize`); добавлен набор тестов `tests/test_t17_cuda_stream.c` (3/3 PASS), полный прогон `run_all_tests.ps1` (14/14 PASS). |
| 5 | Пропускать `StreamParse(..., save_metadata=1)` для raw `.j2k` (когда `find_codestream` не нашёл JP2-бокс) | CPU (убирает двойной парсинг кадра) | Низкая | `DONE` | Добавлен `is_jp2_container()`; для raw J2K сразу вызывается `StreamParse(..., 0, 0, ...)`, для JP2 сохраняется `save_metadata=1` с fallback; добавлен тест `tests/test_t22_stream_parse_mode.c` (3/3 PASS), `run_all_tests.ps1` (19/19 PASS). |
| 6 | Настраиваемый / уменьшенный `initial_pool_size` в `nvjpeg2k_prepare_hw_frames()` | VRAM (особенно на 4K/8K) | Низкая | `DONE` | Базовый пул уменьшен с 4 до `2 + extra_hw_frames` (плюс опция `hw_pool_size`); добавлен тест `tests/test_t18_hw_pool_size.c` (3/3 PASS), `run_all_tests.ps1` (15/15 PASS), в скрытом `mpv` (`gpu-next` + `opengl` + `cuda[gbrp12]`, 10с) `DROPS:vo=0_dec=0`. |
| 7 | Расширить Zero-Copy (`use_hw`) на 8-bit, 10-bit и 16-bit форматы (`YUV420P`, `YUVA420P`, `YUV422P`, `YUV444P`, `YUV420P10LE`, `YUV422P10LE`, `YUV444P10LE`, `YUV444P16LE`) | CPU + GPU + PCIe + RAM (убирает DtoH и `pack_frame`) | Средняя | `DONE` | В `nvjpeg2k_hw_sw_format(pix_fmt, prec)` включены все 9 планарных форматов, зарегистрированных в `hwcontext_cuda.c` и `mpv`/`libplacebo` при точном совпадении `prec == depth` (`shift == 0`); добавлен тест `tests/test_t21_hw_formats.c` (3/3 PASS), `run_all_tests.ps1` (18/18 PASS), подтверждена побайтовая `sha256` идентичность и 0 DtoH/pack на GPU для `yuv420p`, `yuv420p10le`, `yuv422p`, `yuv444p`. |
| 8 | SIMD-веторизация (SSE2/AVX2) в `pack_plane()` и `XYZ12LE` в `pack_frame()` | CPU (системный вывод и DCP `XYZ12LE`) | Средняя | `DONE` | Добавлен общий `nvjpeg2k_pack.h` с runtime-dispatch через `av_get_cpu_flags()`: AVX2 → SSE2 → scalar fallback. T23 сравнивает production helper с независимым scalar-эталоном для разных глубин, сдвигов, pitch/stride, хвостов и `XYZ12LE`; все доступные режимы PASS. Focused A/B benchmark: `pack_plane()` +22.4% throughput, `XYZ12LE` +22.9%; полный decoder run не является packing-bound. |
| 9 | Double-buffering (2 `decode_state` + 2 `CUstream`) для перекрытия GPU decode и DtoH/pack | Общая пропускная способность (FPS) в system-memory режиме | Высокая | `OPEN` | Удваивает внутреннюю память `decode_state` в VRAM. |
| 10 | Кастомный пул аллокаторов через `nvjpeg2kCreateV2()` | VRAM / стабильность времени кадра при смене разрешений | Высокая | `OPEN` | Актуально при частой смене разрешений в плейлисте. |

## Дополнительная интеграционная работа

Оптимизационные задачи 9 и 10 остаются `OPEN`. Отдельно завершена интеграция вывода CUDA-фреймов в D3D11 для mpv:

- добавлен native backend `src/mpv/video/out/hwdec/hwdec_cuda_d3d11.c`;
- shared D3D11 textures регистрируются через `cuGraphicsD3D11RegisterResource` и мапятся в CUDA arrays без CPU/DtoH-копирования;
- перед каждой CUDA-копией ресурс мапится, после копии размэпивается, а ошибки частичной инициализации очищают `CUgraphicsResource` ровно один раз;
- explicit `--cuda-decode-device` проверяется против D3D11 display GPU и больше не игнорируется молча;
- добавлен `tests/test_t25_cuda_d3d11_interop.ps1` в общий `agent/run_all_tests.ps1`;
- добавлен `tests/test_t27_mpvs_patch_chain.ps1`, который применяет весь mpv patch chain к чистому дереву и проверяет отсутствие захваченного stderr;
- NVIDIA RTX 4070 SUPER: T25 подтвердил выбор `jpeg2000_nvjpeg`, формат `cuda[gbrp12]`, успешное 10-секундное воспроизведение и отсутствие `transfer counters`, `DtoH calls` и `CPU pack calls`;
- release-профиль теперь единый для Windows: `--gpu-api=d3d11 --hwdec=nvdec,d3d11va`; на NVIDIA первым выбирается CUDA/NVDEC, на AMD или при отказе CUDA — D3D11VA;
- T26 дополнительно проверяет автоматический список и отдельный D3D11VA H.264 playback.
