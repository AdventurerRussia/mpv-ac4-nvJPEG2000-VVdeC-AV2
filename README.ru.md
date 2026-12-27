**[English](README.md)** · **Русский**

# MPV-Andromeda — AC-4, NVIDIA nvJPEG2000, VVdeC, Dav1d и AV2 (Windows x64)

[![Скачать](https://img.shields.io/badge/download-latest%20release-blue?style=flat-square)](https://github.com/AdventurerRussia/mpv-ac4-nvJPEG2000-VVdeC-AV2/releases/latest)
[![Dolby AC-4](https://img.shields.io/badge/audio-Dolby%20AC--4-success?style=flat-square)](https://www.etsi.org/deliver/etsi_ts/103100_103199/10319001/01.03.01_60/ts_10319001v010301p.pdf)
[![NVIDIA nvJPEG2000](https://img.shields.io/badge/video-NVIDIA%20nvJPEG2000-76B900?style=flat-square&logo=nvidia&logoColor=white)](https://developer.nvidia.com/nvjpeg2000)
[![H.266 / VVC](https://img.shields.io/badge/video-H.266%20%2F%20VVC-2962FF?style=flat-square)](https://github.com/fraunhoferhhi/vvdec)
[![AV1 / dav1d](https://img.shields.io/badge/video-AV1%20%2F%20dav1d-5B6CFF?style=flat-square)](https://github.com/videolan/dav1d)
[![AV2 / dav2d](https://img.shields.io/badge/video-AV2%20%2F%20dav2d-FF6D00?style=flat-square)](https://code.videolan.org/videolan/dav2d)
[![Windows x64](https://img.shields.io/badge/platform-Windows%20x64-informational?style=flat-square)](https://github.com/AdventurerRussia/mpv-ac4-nvJPEG2000-VVdeC-AV2/releases)

Пользовательская **Windows x64 сборка [mpv](https://github.com/mpv-player/mpv)** с модифицированным мультимедийным конвейером FFmpeg и пятью дополнительными возможностями декодирования:

- **Аудио Dolby AC-4** — нативное декодирование в пользовательской сборке FFmpeg, включая стерео и многоканальные варианты воспроизведения.
- **Видео JPEG 2000 на NVIDIA GPU** — опциональный декодер CUDA на основе NVIDIA `nvJPEG2000`, с автоматическим переходом на программное декодирование и выводом из GPU-памяти для поддерживаемых RGB, YUV, grayscale, alpha и Digital Cinema XYZ форматов.
- **Видео H.266 / VVC** — программное декодирование через Fraunhofer HHI VVdeC (`libvvdec`). При отсутствии подходящего аппаратного декодера патч приоритета mpv выбирает VVdeC раньше встроенного декодера FFmpeg `vvc`; `vvc` остаётся доступным и может быть выбран через `--vd=vvc`.
- **Видео AV1 (`dav1d`)** — программное декодирование через VideoLAN `dav1d` 1.6.0 (`libdav1d`), статически подключённый к FFmpeg. Отдельный патч `mpv-0.42.0-dav1d-priority.patch` ставит `libdav1d` первым при обычном выборе AV1. В этой сборке FFmpeg встроенный декодер `av1` работает только с аппаратным ускорением и доступен при поддержке GPU и драйвера.
- **Видео AV2 (`dav2d`)** — программное декодирование через VideoLAN `dav2d` (`libdav2d`), статически подключённый к FFmpeg вместе с парсером AV2 и регистрацией контейнеров IVF, Matroska и MP4.

Точные версии компонентов и исходные коммиты записаны в release notes.

---

> **Экспериментальный проект**
>
> Это экспериментальный проект с использованием ИИ, созданный прежде всего для обучения и исследований. Реализация и тесты разработаны при помощи ИИ на основе соответствующей документации upstream-проектов и исходного кода.
>
> Проект предоставляется «как есть», без гарантий надёжности, полноты или совместимости. Он не является готовой для production заменой upstream-версиям mpv или FFmpeg.

---

## О проекте

Проект расширяет поддержку воспроизведения форматов в mpv, которые обычно отсутствуют в Windows-сборках mpv/FFmpeg.

### Dolby AC-4 в FFmpeg

Upstream-код FFmpeg умеет демультиплексировать потоки AC-4, но не содержит аудиодекодер AC-4, используемый в этой сборке. Декодер основан на реализации [Paul B Mahol (richardpl)](https://github.com/richardpl) из [librempeg](https://github.com/librempeg/librempeg) и адаптирован к API `FFCodec` и `FFCodecParser` из FFmpeg 9.0.

### NVIDIA nvJPEG2000

Опциональный декодер `jpeg2000_nvjpeg` использует NVIDIA nvJPEG2000 и API драйвера CUDA для декодирования поддерживаемых потоков JPEG 2000 на GPU. Portable-профиль Windows сначала выбирает его через `--vd=jpeg2000_nvjpeg`; при этом mpv сохраняет обычный декодер FFmpeg `jpeg2000` как fallback для AMD или систем без CUDA. Для аппаратного ускорения видео профиль использует `--gpu-api=d3d11 --hwdec=d3d11va,nvdec`: обычные кодеки сначала используют D3D11VA, а CUDA-only конфигурация JPEG 2000 автоматически выбирает NVDEC без отдельного launcher.

Нативный путь вывода mpv CUDA–D3D11 предоставляется патчем
`patches/mpv-0.42.0-cuda-d3d11-interop.patch`. Он отображает общие текстуры D3D11
в CUDA-массивы для `gpu-next`, сохраняя данные в памяти NVIDIA GPU
и оставляя упорядоченный fallback D3D11VA для других адаптеров.

Поддержка GPU намеренно ограничена. Неизвестная субдискретизация, знаковые компоненты, точности вне диапазона 1–16, неподдерживаемые нелинейные преобразования и ненулевые смещения изображения или тайла переводят поток на программный декодер. Неподдерживаемые потоки обрабатываются fallback-логикой из `src/nvjpeg2kdec.c`; один повреждённый пакет не считается причиной навсегда отключать GPU-декодирование.

#### Вывод CUDA без промежуточного копирования

Проверенные форматы вывода в памяти GPU включают:

- Планарный RGB (GBRP), RGB с alpha (GBRAP) и grayscale с глубиной 8, 10, 12 и 16 бит.
- Планарный YUV 4:2:0, 4:2:2 и 4:4:4 с глубиной 8, 10, 12 и 16 бит.
- Планарный YUV с alpha (YUVA) с той же глубиной, кроме YUVA 4:2:0, где используются контейнеры 8, 10 и 16 бит. Источники YUVA 4:2:0 с глубиной 11 или 12 бит используют 16-битный контейнер.

Для промежуточных точностей CUDA-ядро выравнивает значения непосредственно в памяти GPU. Также поддерживается упакованный grayscale с alpha (`YA8` и `YA16LE`). Поддерживаемые кадры могут проходить от декодера к D3D11 renderer без переноса GPU→CPU и без упаковки на CPU со стороны декодера. Кадры Digital Cinema `XYZ12LE` остаются в CUDA-памяти и преобразуются в `RGBA64` на GPU для вывода через D3D11. Проверенные потоки 4:4:0 отклоняются nvJPEG2000 0.12 и переходят на программное декодирование. В FFmpeg также нет стандартного 16-битного пиксельного формата YUV 4:4:0.

Если выделение CUDA-кадра не удалось, декодирование может продолжиться на GPU с переносом результата в системную память; после flush декодер снова пытается выделить CUDA-кадр. Это отдельный механизм от программного fallback. Для системного `XYZ12LE` могут использоваться пуловые pinned-буферы, чтобы избежать дополнительного копирования в памяти хоста.

Декодер сохраняет встроенные ICC-профили JP2 и метаданные Digital Cinema XYZ, включая программный fallback. Для необёрнутого трёхкомпонентного JPEG 2000 без явных JP2 color metadata режим `auto` интерпретирует неоднозначные компоненты полного разрешения как RGB. Для известного YCbCr-потока с распознанной матрицей контейнера выберите `--vd-lavc-o=jp2_yuv_hint=container` в mpv или `-jp2_yuv_hint container` в FFmpeg. Явные JP2 color metadata и распознавание Cinema XYZ имеют приоритет; `jp2_yuv_hint=rgb` принудительно выбирает RGB, если явные JP2 color metadata отсутствуют.

#### Автонастройка потоков JPEG 2000

Portable-пакет автоматически загружает `scripts/jpeg2000_autotune.lua`. До инициализации декодера скрипт классифицирует локальные файлы JPEG 2000 и выбирает путь CUDA/D3D11 (`hwdec=nvdec`, `gpu-api=d3d11`, `gpu-context=d3d11`), а после окончания файла восстанавливает настроенный профиль. Для подходящих локальных файлов JPEG 2000 скрипт использует bundled-инструменты FFmpeg, проверяет декодирование GPU с несколькими значениями числа потоков, ставит воспроизведение на паузу во время первого измерения без кэша, применяет результат к `hwdec-threads` и может сохранить его в `mpv/jpeg2000-thread-cache.json` для похожих профилей потока и GPU. Тот же проверенный скрипт распознаёт локальный ProRes до создания декодера и временно выбирает Vulkan Video в mpv (`hwdec=vulkan`, `gpu-api=vulkan`, `gpu-context=winvk`), восстанавливая настройки после окончания файла. Нажмите **F1**, чтобы показать или скрыть отчёт JPEG 2000 с результатами probe, данными о переносах декодера, состоянием renderer, статусом профиля NVAPI и доступной телеметрией NVIDIA. Счётчики переносов probe и состояние renderer описывают разные этапы воспроизведения.

Для автонастройки и определения кодека нужны `ffmpeg.exe` и `ffprobe.exe` из portable-пакета; при их отсутствии скрипт оставляет текущие настройки и не выбирает другой экземпляр из `PATH`. Список `d3d11va,nvdec` позволяет mpv автоматически выбрать CUDA-only конфигурацию JPEG 2000, даже если ранняя защита недоступна. `nvidia-smi.exe` необязателен и используется для телеметрии. Во время probe без кэша GUI опрашивает оборудование NVIDIA раз в секунду. После завершения тестов ядер отчёт закрывается и опрос прекращается; F1 может снова открыть последний отчёт и возобновить опрос, пока он видим. Поддержка Vulkan Video зависит от установленного драйвера GPU; если декодер ProRes Vulkan не запускается, mpv использует обычный программный fallback. Чтобы отключить автоматическое переключение ProRes, задайте `prores_vulkan=no` в `script-opts/jpeg2000-autotune.conf`. Скрипт учитывает ручное изменение количества потоков во время воспроизведения.

Для AV1 приоритет декодеров реализован внутри mpv. Если пользователь явно не выбрал декодер, mpv предпочитает `libdav1d`. В этой сборке FFmpeg встроенный декодер `av1` работает только с аппаратным ускорением и доступен при поддержке GPU и драйвера. При `hwdec=no` программным декодером служит `libdav1d`. Явный выбор `--vd=av1` сохраняется и запрашивает встроенный аппаратный декодер.

#### ProRes Vulkan Video

Для обычного воспроизведения release-профиль использует D3D11. При открытии локального файла ProRes проверенный скрипт запускается до создания декодера mpv, поэтому совместимые драйверы NVIDIA могут использовать Vulkan Video без отдельного launcher или профиля для конкретного файла. После окончания файла или перехода к следующему renderer возвращается к portable-настройкам D3D11.

### Fraunhofer VVdeC для H.266 / VVC

[VVdeC](https://github.com/fraunhoferhhi/vvdec) интегрирован в FFmpeg как `libvvdec`. Сопутствующий патч приоритета mpv выбирает `libvvdec` раньше встроенного декодера `vvc`, если подходящего аппаратного декодера нет. Встроенный декодер остаётся доступным через `--vd=vvc`.

### VideoLAN dav2d для AV2

[dav2d](https://code.videolan.org/videolan/dav2d) интегрирован как `libdav2d` и статически подключён к FFmpeg. Он поддерживает форматы и метаданные, реализованные в этой интеграции, а также регистрирует парсер AV2 и распространённые идентификаторы контейнеров IVF, Matroska и MP4.

### VideoLAN dav1d 1.6.0 для AV1

[dav1d](https://github.com/videolan/dav1d) 1.6.0 собирается как статическая библиотека и включается в FFmpeg параметром `--enable-libdav1d`. В portable-сборке появляется декодер AV1 `libdav1d`, при этом отдельная DLL dav1d не нужна. Встроенный декодер FFmpeg `av1` остаётся доступным для сравнения и явного выбора через `--vd=av1`.

Целевой тест производительности `tests/test_t90_dav1d_av1_benchmark.ps1` сравнивает встроенный аппаратный декодер `av1` (`-hwaccel auto`) с программным `libdav1d` (`-hwaccel none`). Он проверяет 1, 2, 4, 8 и автоматическое число потоков, повторяет каждый режим, записывает выбранный аппаратный backend, проверяет число декодированных кадров и сохраняет медианный, максимальный и минимальный FPS. Запуск:

```powershell
powershell -ExecutionPolicy Bypass -File .\agent\run_all_tests.ps1 -Only T90
```

Для другого файла или более длинного измерения можно напрямую передать тесту `-InputPath`, `-Frames` и `-Runs`. Результаты записываются в `tests/results/dav1d_av1_benchmark/latest/`.

Номера версий компонентов и upstream-коммиты зависят от конкретной сборки. Точные версии исходников для каждого release указаны в его notes.

### Компоненты

| Компонент | Назначение |
|---|---|
| [mpv](https://github.com/mpv-player/mpv) | Медиаплеер |
| [FFmpeg](https://github.com/FFmpeg/FFmpeg) | Модифицированная система декодирования и обработки медиа |
| [VVdeC](https://github.com/fraunhoferhhi/vvdec) | Программный декодер H.266 / VVC |
| [dav1d](https://github.com/videolan/dav1d) | Программный декодер AV1 1.6.0, статически подключённый к portable-сборке |
| [dav2d](https://code.videolan.org/videolan/dav2d) | Программный декодер AV2, статически подключённый к portable-сборке |
| [libplacebo](https://github.com/haasn/libplacebo) | GPU-рендеринг и обработка видео |
| [libass](https://github.com/libass/libass) | Рендеринг субтитров |
| [NVIDIA nvJPEG2000](https://developer.nvidia.com/nvjpeg2000) | Runtime GPU-декодера JPEG 2000 (`nvjpeg2k_0.dll`) |
| [yt-dlp](https://github.com/yt-dlp/yt-dlp) | Воспроизведение онлайн-медиа |

---

## Скачать готовый portable release

Готовые portable-пакеты для Windows x64 доступны в разделе [Releases](https://github.com/AdventurerRussia/mpv-ac4-nvJPEG2000-VVdeC-AV2/releases).

Скачайте Windows x64 ZIP из [последнего release](https://github.com/AdventurerRussia/mpv-ac4-nvJPEG2000-VVdeC-AV2/releases/latest), распакуйте его и запустите `mpv.exe`. Архив содержит необходимые runtime DLL; для декодирования на NVIDIA нужен совместимый драйвер NVIDIA. При недоступности CUDA остаётся программный fallback.

### Пример структуры пакета

```text
MPV-AC4-nvJPEG2000-Windows-x64/
├── installer/
│   ├── mpv-install.bat
│   └── mpv-uninstall.bat
├── fonts/
├── mpv/
├── script-opts/
├── scripts/
├── shaders/
├── ffmpeg.exe
├── ffprobe.exe
├── mpv.com
├── mpv.exe
├── yt-dlp.exe
├── nvjpeg2k_0.dll
├── libvvdec.dll
└── *.dll
```

В `scripts/` находится bundled-автонастройка JPEG 2000 и selector ProRes Vulkan, который mpv загружает автоматически. Каталоги `script-opts/`, `fonts/` и `shaders/` предназначены для пользовательской настройки. Точный состав архива можно проверить после распаковки.

---

## Технические детали

### Dolby AC-4

- `libavcodec/kbdwin.h` увеличивает `FF_KBD_WINDOW_MAX` с 1024 до 2048 точек для окна Kaiser–Bessel AC-4 длиной 2048 точек.
- `libavcodec/ac4dec.c` реализует внутренний скалярный helper FFT, необходимый для этого порта и не зависящий от приватных, неэкспортируемых DSP-символов FFmpeg.
- `libavcodec/ac4_parser.c` использует внутренний API parser FFmpeg 9.0.
- `ff_ac4_decoder` и `ff_ac4_parser` регистрируются через пути регистрации кодеков/parser и Makefiles FFmpeg.

### NVIDIA nvJPEG2000

- Опциональный декодер: `jpeg2000_nvjpeg`.
- `nvjpeg2k_0.dll` загружается из каталога приложения/модуля или System32 с использованием флагов поиска Windows, реализованных в `nvjpeg2kdec.c`; `nvcuda.dll` загружается из System32.
- CUDA Toolkit не нужен во время сборки. nvJPEG2000 является runtime-зависимостью.
- Версия библиотеки nvJPEG2000 проверяется через `nvjpeg2kGetProperty`; для runtime-инициализации требуется nvJPEG2000 0.8 или новее.
- Память устройства выделяется через CUDA pitched allocation или обычное CUDA-выделение как fallback. Поддерживаемые CUDA-кадры декодируются непосредственно в память GPU. Pinned host staging используется, когда нужен вывод в системную память.
- Переключение CUDA-контекстов отслеживается, а предыдущие контексты восстанавливаются только там, где их менял декодер.
- Поддерживаемые форматы вывода ограничены форматами из `nvjpeg2k_pix_fmts` и характеристиками потока/компонентов.
- Переходы между потоками с разными параметрами требуют нового выделения кадра FFmpeg и перенастройки downstream; это поддерживается для допустимых размеров, форматов и раскладок компонентов с учётом правил fallback выше.

Интеграция управления питанием NVAPI — необязательная функция только для Windows/NVIDIA:

- `-nvapi_pstate 1` запрашивает Prefer Maximum Performance (явное включение).
- `-nvapi_pstate 0` запрашивает Adaptive/Normal mode.
- `-nvapi_pstate -1` отключает управление режимом питания через NVAPI.
- `-nvapi_restore 0` оставляет изменённый режим после закрытия декодера (по умолчанию).
- `-nvapi_restore 1` пытается восстановить предыдущий режим при закрытии.

По умолчанию используется `-nvapi_pstate -1`: FFmpeg-декодер не меняет постоянный профиль NVIDIA неявно. Политика уровня плеера и обработка restart должны включаться отдельно.

Поведение NVAPI зависит от поддержки драйвера и прав доступа. Статусные сообщения могут сообщать, что настройка записана, но не подтверждена для текущего executable/profile.

Интеграция mpv предоставляется патчем `patches/mpv-0.42.0-nvapi-power-profile.patch`. Он добавляет `--nvapi-power=off|auto|max` (по умолчанию `off`). В режиме `auto` JPEG 2000 выбирает Prefer Maximum Performance, а остальные кодеки — Adaptive. Плеер использует профиль, принадлежащий executable, и защиту от restart, если для активации профиля нужен перезапуск mpv. Portable-пакет включает `nvapi-power=auto` в `mpv/mpv.conf`. Политика плеера независима от опции декодера FFmpeg. Профиль драйвера NVIDIA сохраняется, а mpv может перезапуститься для активации изменённого режима. Используйте `--nvapi-power=off`, чтобы отключить управление профилем питания плеером.

### VVdeC

`libvvdec.c` интегрирован через `patches/ffmpeg-9.0.2-libvvdec.patch`. Отдельные патчи приоритета mpv `patches/mpv-0.42.0-libvvdec-priority.patch` и `patches/mpv-0.42.0-dav1d-priority.patch` ставят соответственно `libvvdec` первым для VVC и `libdav1d` первым для AV1, если декодер не выбран явно. Точная версия VVdeC записана в [`third_party/vvdec.lock.json`](third_party/vvdec.lock.json). Доступность VVdeC и его поведение по потокам зависят от библиотек и флагов сборки.

### AV2 / dav2d

`libavcodec/libdav2d.c` и `libavcodec/av2_parser.c` добавляются патчем `patches/ffmpeg-9.0.2-libdav2d.patch`. Интеграцию следует считать программным декодером и parser, зависящими от конкретной сборки, а не функцией upstream FFmpeg.

Заявления о производительности и результаты тестов следует связывать с отдельными release notes и конкретным тестовым оборудованием. README не заявляет универсальную производительность для всех устройств и потоков.

---

## Сборка из исходников

Эти команды описывают сборку Windows UCRT64/MSYS2 и не являются полной автономной инструкцией. Установите совместимые зависимости, выберите версии исходников для нужной сборки и адаптируйте пути и параметры configure. Release-репозиторий не содержит полный поддерживаемый workspace, toolchain или тестовые медиафайлы.

### 1. Подготовка MSYS2/UCRT64

```bash
pacman -Syu --noconfirm
pacman -S --needed --noconfirm git base-devel mingw-w64-ucrt-x86_64-toolchain \
    mingw-w64-ucrt-x86_64-nasm mingw-w64-ucrt-x86_64-pkgconf \
    mingw-w64-ucrt-x86_64-meson mingw-w64-ucrt-x86_64-ninja \
    mingw-w64-ucrt-x86_64-python mingw-w64-ucrt-x86_64-libass \
    mingw-w64-ucrt-x86_64-libplacebo mingw-w64-ucrt-x86_64-cmake \
    mingw-w64-ucrt-x86_64-dav1d
```

### 2. Клонирование и применение патчей FFmpeg 9.0.2

Начните с чистого дерева исходников FFmpeg и применяйте только нужные для вашей сборки патчи:

```bash
git clone --depth 1 -b n9.0.2 https://github.com/FFmpeg/FFmpeg.git ffmpeg
cd ffmpeg

git apply ../patches/ffmpeg-9.0.2-ac4.patch
git apply ../patches/ffmpeg-9.0.2-nvjpeg2k.patch
git apply ../patches/ffmpeg-9.0.2-libvvdec.patch
git apply ../patches/ffmpeg-9.0.2-libdav2d.patch
```

Применение всех четырёх патчей нужно проверить на точно соответствующей версии исходников FFmpeg. Если какой-то патч не используется, удалите его и соответствующую опцию `--enable-*`.

Соберите закреплённую версию VVdeC до включения `--enable-libvvdec`:

```bash
git clone https://github.com/fraunhoferhhi/vvdec.git
git -C vvdec checkout --detach 87e001ab2f0620798143982fb32032834e5c8cd4
cmake -B vvdec/build -S vvdec \
    -G Ninja \
    -DBUILD_SHARED_LIBS=ON \
    -DCMAKE_INSTALL_PREFIX=/ucrt64 \
    -DVVDEC_ENABLE_LINK_TIME_OPT=OFF
ninja -C vvdec/build install
```

Установите совместимые сборки dav1d и dav2d и файлы `dav1d.pc` / `dav2d.pc` до включения `--enable-libdav1d` и `--enable-libdav2d`; configure FFmpeg проверяет их через `pkg-config`. Убедитесь, что headers, libraries и pkg-config-файлы VVdeC, dav1d и dav2d доступны toolchain UCRT64. Настройте и соберите FFmpeg:

```bash
./configure \
    --prefix=/install \
    --enable-shared \
    --disable-static \
    --disable-doc \
    --disable-debug \
    --enable-gpl \
    --enable-version3 \
    --enable-libvvdec \
    --enable-libdav1d \
    --enable-libdav2d

make -j$(nproc)
make install
cd ..
```

Опция `--enable-libdav1d` требует dav1d 1.6.0 (или совместимую сборку ветки 1.x) и файл `dav1d.pc`. Опция `--enable-libdav2d` должна соответствовать установленной сборке/конфигурации, добавленной патчем dav2d. Перед использованием команды проверьте `./configure --help`, `pkg-config --modversion dav1d` и сами патчи.

### 3. Применение патчей интеграции mpv

```bash
git clone https://github.com/mpv-player/mpv.git mpv
cd mpv
git checkout b7b815eabe3beb235afb02a209cd080a5053eca3
git apply ../patches/mpv-0.42.0-libvvdec-priority.patch
git apply ../patches/mpv-0.42.0-dav1d-priority.patch
git apply ../patches/mpv-0.42.0-nvjpeg2k-zero-copy.patch
git apply ../patches/mpv-0.42.0-nvapi-power-profile.patch
git apply ../patches/mpv-0.42.0-av2.patch
git apply ../patches/mpv-0.42.0-cuda-d3d11-interop.patch
cd ..
```

Все шесть патчей mpv являются обычными unified diff и применяются к указанной базовой версии в показанном порядке. Патчи приоритета VVdeC и Dav1d разделены и оба меняют `common/codecs.c`, поэтому патч Dav1d нужно применять после патча VVdeC. Изменения AV2 demux/timing отделены от патча CUDA-D3D11 interop. При изменении базовой версии проверьте всю цепочку патчей.

Патчу CUDA–D3D11 нужны возможности D3D11 и CUDA hwdec в mpv, а также headers `ffnvcodec`, включённые параметрами сборки. Release-конфигурация portable-пакета задаёт в `mpv/mpv.conf` `vd=jpeg2000_nvjpeg`, `hwdec=d3d11va,nvdec`, `hwdec-codecs=all`, `vo=gpu-next`, `gpu-api=d3d11`, `gpu-context=d3d11` и `nvapi-power=auto`.

### 4. Сборка mpv

```bash
export PKG_CONFIG_PATH="/install/lib/pkgconfig:$PKG_CONFIG_PATH"
export PATH="/install/bin:/ucrt64/bin:$PATH"

meson setup mpv-build mpv \
    --prefix=/install_prefix \
    --pkg-config-path=/install/lib/pkgconfig \
    -Dtests=false \
    -Dmanpage-build=disabled

ninja -C mpv-build
ninja -C mpv-build install
```

### 5. Упаковка

Для поддерживаемого Windows workspace, который отделён от standalone clone, сначала соберите актуальные артефакты и запускайте упаковку через release pipeline:

```powershell
powershell -ExecutionPolicy Bypass -File R:\agent\build_and_test.ps1 -Target All -BuildOnly
powershell -ExecutionPolicy Bypass -File R:\agent\prepare_release.ps1 -Version <version>
```

Pipeline выполняет preflight, regression-тесты, проверку samples, рекурсивный аудит DLL и стандартную ZIP-упаковку Deflate. Старые одноразовые helpers упаковки больше не поддерживаются; release-сборки используют скрипты из `agent/`, а в `scripts/` находится bundled `jpeg2000_autotune.lua`.

---

## Проверка и воспроизводимость

Перед публикацией сведений о работе или чисел benchmark проверьте сборку во время выполнения:

```bash
ffmpeg -hide_banner -decoders | grep -E 'jpeg2000|vvdec|dav1d|av1|dav2d|ac4'
mpv --vd=help | grep -E 'jpeg2000|vvdec|vvc|dav1d|av1|dav2d'
```

Для каждого release сохраняйте:

- точный коммит mpv;
- точный tag/commit FFmpeg;
- точный commit/tag VVdeC;
- точную версию/commit/tag dav1d;
- точный commit/tag dav2d;
- версию runtime nvJPEG2000;
- модель GPU и версию драйвера NVIDIA;
- версии Windows/MSYS2 toolchain;
- тестовые потоки и команды.

Оборудование, прошивки, драйверы и свойства потоков могут менять поведение декодирования и производительность.

---

## Авторы и лицензии

- [mpv](https://github.com/mpv-player/mpv): компоненты под GPLv2+ / LGPLv2.1+ в зависимости от конфигурации сборки.
- [FFmpeg](https://github.com/FFmpeg/FFmpeg): LGPL или GPL в зависимости от параметров configure и подключённых компонентов.
- Реализация декодера AC-4: [Paul B Mahol (richardpl)](https://github.com/richardpl), [librempeg](https://github.com/librempeg/librempeg).
- VVdeC / H.266-VVC: [Fraunhofer HHI](https://github.com/fraunhoferhhi/vvdec), BSD 3-Clause для VVdeC; атрибуция интеграционного патча указана в файле патча.
- [dav2d](https://code.videolan.org/videolan/dav2d): перед распространением ознакомьтесь с upstream-лицензией.
- NVIDIA nvJPEG2000: proprietary runtime NVIDIA, подпадающий под условия NVIDIA; `nvjpeg2k_0.dll` не покрывается LGPL/GPL FFmpeg или mpv.
- [libplacebo](https://github.com/haasn/libplacebo), [libass](https://github.com/libass/libass), yt-dlp и Windows installer scripts: ознакомьтесь с upstream-лицензиями и условиями распространения каждого компонента.

Репозиторий и скрипты упаковки не предоставляют права на распространение proprietary-бинарников сторонних производителей. Распространяйте актуальный пакет только после проверки применимых лицензий и условий NVIDIA.
