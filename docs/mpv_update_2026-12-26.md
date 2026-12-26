# mpv upstream update report (2026-12-26)

## Revision and scope

The project moved the maintained mpv source from `fc265aa34` to `1df7813ca`.

The upstream clean base moved from `bb4823e5f0eb92a830242e60dfdcc50d1f2e0410` to `b7b815eabe3beb235afb02a209cd080a5053eca3` (`origin/master`, fetched 2026-12-26). The upstream delta contains 260 commits, 119 changed files, 6,653 insertions and 3,957 deletions. The upstream tree reports `MPV_VERSION=0.42.0`; the built binary is `v0.42.0-dev-g1df7813ca`.

The five project patches were applied in the existing order without conflicts and remain separate commits:

1. `9718696` — libvvdec priority
2. `d22cb02` — nvJPEG2000 zero-copy frame negotiation
3. `9fe8f7b` — NVAPI power profile persistence
4. `ac69fda` — AV2 decoded frame rate
5. `1df7813` — CUDA–D3D11 interop and XYZ12 validation

## Upstream changes grouped by area

### GPU-next and libmpv rendering

- Moved the gpu-next renderer implementation into `video/out/gpu_next/video.c` and separated renderer state, setup, queueing, frame mapping, rendering and teardown into smaller units.
- Added libmpv renderer selection and a gpu-next render backend; gpu-next is the default renderer for the libmpv render API.
- Added direct OpenGL rendering support and updated the RA context and swapchain lifecycle.
- Added motion interpolation and motion estimation options, queue retry behavior, reference-white updates, screenshot subtitle redraw, and frame drop/reset helpers.
- Added embedded ICC handling that preserves the source color space and sRGB curve, including documentation for ICC/display double conversion.

### Presentation timing and playback pacing

- Reworked presentation feedback, timestamp unrounding, frame queue timing, A/V difference tracking, presentation delay reporting, VRR handling and display sync correction.
- Added display-sync graphs and related options to `stats.lua`.
- Updated D3D11 presentation timing to use display refresh information and reported presents.
- Adjusted timer slack and frame pacing to reduce timing jitter.

### Windows window and lifecycle handling

- Fixed resize, fullscreen, maximize/minimize, DWM and snapped-window edge cases in `w32_common.c`.
- Preserved `WM_QUIT` during window dragging and applied pending resize/geometry changes in the correct order.
- Updated file associations and disc document registration on Windows and macOS.

### Vulkan and graphics context handling

- Reworked Vulkan queue-family discovery and loader access for hwdec and gpu-next contexts.
- Added the extra queue-family lookup through `mpvk_ctx` and removed the old hard requirement for a separate `pl_vk_inst`.
- Pinned the CI Vulkan loader and updated Windows/Vulkan build details.

### Demuxing, disc navigation and playback options

- Preserved Matroska content-encoding buffers and grew zlib output buffers geometrically.
- Propagated disc aspect ratios across title jumps and exposed container display aspect ratio consistently.
- Added `term-show-tracks` and `term-show-editions` options.
- Improved timed DVD/Blu-ray still handling and title transitions.
- Corrected EDL error text and several timestamp/audio-start corner cases.

### Platform, CI and documentation

- Added build-details reporting to the CI scripts and development release links.
- Updated macOS menu/context handling, input path passing, deprecated API usage and CI runners.
- Updated Windows, macOS and cross-platform dependency pins.
- Removed obsolete input-mode documentation and fixed current manual typos.

## Compatibility review of project features

The custom patch chain applied cleanly to the new upstream tree. The CUDA–D3D11 source still registers shared D3D11 textures, maps/copies/unmaps each plane, validates interop symbols and XYZ12 dimensions/pitches, and sets the RGBA64 destination representation to `sample_depth=16`, `color_depth=16`, `bit_shift=0`. The AV2 and libvvdec patches remain in their own files and scopes.

The only test maintenance needed was T72's source path: upstream moved the renderer from `video/out/vo_gpu_next.c` to `video/out/gpu_next/video.c`. The test now accepts the new location and still checks the same `repr.bits` data flow.

## Verification

- Full `agent/run_all_tests.ps1`: **63 passed, 0 failed, 0 skipped**.
- T25, T27, T30, T71, T72, T73 and T74 all passed.
- Final post-rebuild smoke (`T25,T30,T72`): **3 passed, 0 failed, 0 skipped**.
- T25: CUDA → D3D11 `cuda[gbrp12]`, 48 frames, balanced map/copy/unmap and zero DtoH/CPU-pack counters.
- T30: JPEG 2000, VVC through libvvdec and AV2 each decoded 12 frames.
- T71: all 9 CUDA–D3D11 fault checks passed.
- T72: CUDA `repr.bits=16/16/0`, software `repr.bits=16/12/4`; max source sample 4095; same-path noise 0; CUDA/software maximum delta 38 with tolerance 40.

The updated production and portable binaries have identical SHA-256:

`E787A06C1FC2D3B6C814C86425B423F7B1B6612B7B5CF723FA747E82991D5DA4`

## Complete upstream commit list

```text
b7b815e DOCS/man/mpv: fix typo
af4a2cd DOCS/man/options: note the double conversion with display ICC profiles
380937c DOCS/man/options: mark --icc-force-contrast as vo_gpu only
9bf2d3b vo_gpu_next: keep the sRGB curve of embedded ICC profiles in the output
eeaffa4 vo_gpu_next: take the source color space from the embedded ICC profile
fa37792 vo_gpu_next: respect --use-embedded-icc-profile
1447c33 vo_gpu_next: preserve sRGB shadows with sRGB display profiles
4898236 ci: bump python/mypy from 2.4.1 to 2.5.0
ec87451 mac/title: remove deprecated materials
240055d cocoa-cb: silence deprecation for old atomic drawing function
f6aa268 cocoa-cb: silence OpenGL deprecations
956743f mac/vulkan: explicitly flush transaction on property changes when needed
be0032f mac/vulkan: don't initialise DtD pixel formats on every log call
77b71d7 mac/title: remove old macOS 10.10 double click setting fallback
87b83eb mac/title: remove obsolete workaround for mouse down event propagation
af46702 vo_gpu_next: try a failed motion interpolation again on option changes
55030c6 vo_gpu_next: add options for the motion estimation
62fb262 vo_gpu_next: add options for the motion interpolation
6f64869 vo_gpu_next: add --interpolation=motion
3f95ea9 vo_gpu_next: report the motion estimation passes in vo-passes
a9a701f vo: raise the pass limit of the performance data to 128
700302a vo_gpu_next: don't abort on unknown render stages
9880c3f vo_gpu_next/context: swap OpenGL buffers through libplacebo
412645e sub/packer: use pool for packaged images
075e1ff ci/mac: pin macos-15-intel homebrew to a better matching version
99ea3db ci/mac: pin macos-26-intel homebrew to a better matching version
b8a3ac8 ci/mac: explicitly checkout homebrew/core
e0b9328 ci/mac: remove old pkg-config homebrew name collision workaround
84b0d8b ci/mac: remove old python intel runner workaround
55de5f1 chmap_avchannel: describe maps not in native order with a custom order
8093e94 chmap_avchannel: convert custom order layouts to channel maps
2973caf vo_gpu_next: don't hold the DR lock while destroying a buffer
fa29e01 vo_gpu_next: queue the frames at un-rounded timestamps
a3d084d common: move the un-rounding of a timestamp to mp_pts_unround()
e217f76 ci/win32: pin Vulkan to v1.4.369
afd3864 Revert "wayland_common: guard against negative configure sizes"
fb46e8f wayland: reselect current output when its removed
dd35630 wayland: extract surface output tracking into helpers
aaabad1 wayland: clear current output before removing it
052ff5d wayland: store configure bounds in surface local coordinates
a070d98 wayland: reuse seat_handle_caps when removing a seat
1de7a87 wayland: release outputs and input devices when possible
82671ee wayland: destroy cursor shape device on seat pointer capability lost
d56d953 wayland: fix output name/make/model string lifetimes
b1a900f wayland: don't derive output rectangle until done event
b1e88fe video/{opengl,vulkan}/wayland: don't commit on render opts update
38e3ff3 wayland: don't pick mutually exclusive resize axes
bddb4bc wayland: don't use safe wl_list iterator
b4f1bbe wayland: fix guard for wl_fixes.destroy
2a10615 hwdec_vulkan: take the extra queue families from mpvk_ctx
6628009 hwdec_vulkan: ask loader for vkGetPhysicalDeviceQueueFamilyProperties2
0983b93 vulkan: pass mppl_vulkan_params to mppl_create_vulkan()
848054c hwdec_vulkan: don't require a pl_vk_inst
dad3076 vulkan: look up mpvk_ctx through the ra
fada47d demux_mkv: keep the buffers of the content encodings
36aa55d demux_mkv: grow the zlib output buffer geometrically
97f1d50 osxbundle: add an option to list the libraries that get bundled
c1a0b00 ci/publish-release: link the build details of the development build
b950032 ci/mac: write the build details
ed4faa8 ci/mingw64-full: write the build details
ef1bc5f ci/mingw64-full: keep the downloaded cppwinrt archive
87ca8f6 ci/mingw: write the build details
9bc4d8f ci/win32: write the build details
b341f92 ci: add build_details to the common build script
00fcf1f ci: add a script that lists what a build was made from
6a98198 player/loadfile: remove stray spaces
33b4c05 mac/input: pass file paths to load commands as arguments
47535d8 mac/input: remove unnecessary @objc attribute
2b81a6c ci/mac: link libplacebo before installing ffmpeg-full
86efc96 mac/menu_context: add support for chapter timestamps
c22fb50 mac/menu_context: add support for shortcuts
70f78d0 mac/menu: deactivate auto localization of shortcuts
1eab28e misc/io_utils: use 0666 creation mode for mp_save_to_file
6c32abf misc/io_utils: add mp_mkostemps_mode
04b1afc DOCS: remove references to input mode (the old slave mode)
d32c910 DOCS/man/options: clarify --keep-open documentation
35efcf5 player/loadfile: add `term-show-{tracks,editions}` options
c47ba38 ci/win32: pin libaom to last working version
1eb941f wayland: don't use old viewport after scale changes
c2a42f4 csputils: fix target-gamut=auto limiting the gamut to BT.709
da09f09 ci: bump cross-platform-actions/action from 1.7.0 to 1.8.0
6460efb osc.lua: remove the logo when idlescreen or the OSC is turned off
09cf7a1 vo_gpu_next: map queued frames again when the reference white changes
67e895e demux_edl: remove stray quote from two error messages
19f31e2 vo_gpu_next: render the blended subtitles again after a screenshot
37d7b13 cocoa-cb: add option to make libmpv renderer selectable
3e8aa53 libmpv: use the gpu-next renderer by default in the render API
eb565a2 libmpv: add renderer selection to the render API
ad9d850 libmpv: add a gpu-next render backend
aeae42b vo_gpu_next: add a function to drop the queued frames
98793c3 vo_gpu_next: factor out the queue reset
54f8cff vo_gpu_next: allow render without an OSD source
690c6d1 libmpv_gpu: factor out the creation of the API context
8c28311 vo_libmpv: tell the render backend about pause
65ca7af vo_libmpv: keep frame IDs increasing across VO instances
731927f stream_bluray: hold timed stills in menus
69e6157 stream_dvdnav: hold timed stills
dd828eb player/discnav: end timed disc stills
21e0f5c stream_dvdnav: treat a move into another title as a jump
59af683 demux_disc: update the aspect ratio at disc jumps
e4c1b61 demux_disc: give the disc aspect ratio as display aspect ratio
cf389b1 command: derive demux-par from a container display aspect ratio
699bf0c f_decoder_wrapper: apply a container display aspect ratio
a9ec329 stream: give the disc aspect ratio as integers
7f505de mac/view: fix inverted isOpaque property
ac85b4e ci/mac: move lowest supported target test runner to newest image
3c77045 ci/mac: add macOS 26 intel runner
33185c5 mac/menu_context: add support for disabled menu items
5355bb5 mac/menu_context: add support for checked menu items
7bf74ef mac/menu_context: add native macOS context menu support
e7b565e mac/menu: split generic menu creation from menu bar functionality
e0ec371 mac/menu: use a computed property for InputHelper too
3ea5a87 cocoa-cb: remove GLLayer.displayLock to correct a recursive deadlock
d11ffba stats.lua: remove the vsync graphs of the first page
4a794fd stats.lua: add the plot_sync_every_frame script-opt
3baddc1 stats.lua: add the plot_sync_band script-opt
4fcb42c stats.lua: add the plot_sync_dashes script-opt
1d69450 stats.lua: graph the vsync ratio and jitter on the sync page
6724398 stats.lua: graph the speed corrections of display sync
38c098c stats.lua: show the distribution of the sync values
bdccf1b stats.lua: add a page with graphs of the sync values
23af718 stats.lua: let a page be drawn as an overlay
ba59d2d stats.lua: set the ASS formatting where a page is printed
ef06c28 stats.lua: keep the units of the sync values in a table
3f7c7f1 stats.lua: show the mean and deviation of the sync values
a4a2e38 stats.lua: show the presentation delay
5e2e28a stats.lua: show the A/V difference in milliseconds
8e74ff4 vo: announce the presentation delay when it changes
ee54be6 player/video: low-pass the A/V difference in display time
9983e20 player/command: apply an audio-delay change to a delayed audio start
21f9c64 vo: don't read the frame after handing it to a VO that frees it
59e00d3 stream_bluray: don't read past the RLE elements of a menu object
94127e1 vo_gpu_next: support direct rendering with OpenGL
4b7217b vo_gpu_next: leave the thread safety of get_image to the caller
7852114 vo: use get_image when get_image_ts returns no image
b733952 wayland: convert the presentation time from the compositor's clock
ee85c7d wayland: request the presentation feedback for every swap
2fe4065 vo: take the vsync of a display synced flip from the vsync grid
4952e93 vo: trust presentation engine if VRR is enabled
9a4c334 drm: report a fixed refresh rate while VRR is off
d1e5c1c video/out: report whether the display refreshes with the presents
dbbd382 vo: disable vsync estimate for VRR
67d8a97 vo: wait exactly on a display that refreshes with the presents
dbc10cb vo: time frames at their pts on a display that shows presents exactly
ffb7e7b vo: hide the lateness of timed frames in the swapchain
8da8f71 vo: estimate the presentation delay of a frame without a reported time
0bba09d vo: present timed frames half a vsync before the nearest vsync
329c6eb vo: track the vsync grid of the display
f5e41aa vo: expose the presentation delay of timed frames as a property
657fb2e vo: remove last_queue_display_time from the presentation feedback
a9ec6d7 mac: report the next vsync as the estimated display time of the swap
d305b3f drm: tag the page flip with the swap of its frame
8b9d040 present_sync: report which swap was displayed and when
7cecdee osdep/timer: add mp_time_ns_from_clock()
d252a89 d3d11: take the vsync duration from the refresh rate
e9729d5 d3d11: report the displayed present instead of a prediction
3b840aa vo: predict the display time of a swap from a displayed one
55d1d25 f_decoder_wrapper: follow the audio timestamps without steps
ceb2d6b player/video: pace the frames by their un-rounded timestamps
ba548d9 common: give the tolerance of the timestamp un-rounding a name
627c3d7 player: count the gap of a delayed audio start, not a frame
e6f49dd vo: set the lowest timer slack on the VO thread
9403489 osdep/threads: add mp_thread_set_min_timer_slack()
a29b8aa vo: improve timed frames precision
1aaf57e vo: use mp_sleep_ns() to wait for the frame time
5c59a0c vo: remove VO_EVENT_LIVE_RESIZING
90dcec7 vo_drm: queue the buffer of the mode set as the frame on screen
9f2b206 player/video: reset the display sync phase at a speed change
c90350a player/video: spread display sync drops and repeats over the frame
25e7b13 player/video: count display sync drops and repeats in display time
96d62b6 player/video: show the first display synced frame at its target time
483e4a8 player/audio: time a delayed audio start from the playback start
e305dff player/video: keep the A/V difference while display timing is unknown
3df3893 vo: end a display-synced frame one vsync after its last one starts
fe3db0f w32_common: add a workaround for snapped fullscreen on Windows 10 1809
6796cd5 w32_common: don't give a minimized window a client area
d6be1f1 w32_common: don't lose WM_QUIT in the window dragging loop
f45f9bc w32_common: apply a new video size after the window is dropped
bbd5fc2 w32_common: set moving for the whole move and size loop
2138010 w32_common: take the pending resize before applying it
74ba372 w32_common: keep the DWM frame rendering enabled
a2c3032 w32_common: enter fullscreen right after a DWM composition pass
b94b1d8 w32_common: wait for DWM when leaving fullscreen
7281b38 w32_common: don't mark the first window placement as pending
34cd423 w32_common: apply a resize of a maximized window to its restore rect
e66137f w32_common: fit the window size with the borders of the normal window
a8f0ac8 w32_common: keep the invisible borders of the normal window
fa7ea9c w32_common: don't restore to maximized after a geometry change
b9f904a w32_common: write both window state options in WM_SIZE
d05f113 w32_common: apply --show-in-taskbar=no at window creation
13dcb2e w32_common: apply border changes to a maximized window
6611c75 w32_common: don't cut the maximized size with the track size
48edc98 w32_common: keep the frame styles with --border=no
2711fb8 w32_common: apply a fullscreen change to a minimized window
0d00bee w32_common: leave the maximized state in one step on fullscreen change
ffe530e w32_common: remove pending_maximize
1b7985a w32_common: pass work area coordinates to SetWindowPlacement
7a2931d w32_common: keep the size set while maximized or minimized
a7546d0 w32_common: use the borders of the normal window for the restore rect
5f614f5 w32_common: add update_restore_rect()
3f0628b w32_common: pass the maximized state to the border helpers
542f7df w32_common: update the corner preference on every fullscreen change
9c3a0f9 wayland: keep the fallback color when only the representation changes
f92afa7 vo_gpu_next/context: wrap the framebuffer of a ra_gl texture
eb6582c ra_gl: add a getter for the framebuffer object of a texture
3322fa2 vo_gpu_next: move the ra_tex wrapping to the context
92fea3f vo_gpu_next/context: create the swapchain on request
90b43df vo_gpu_next: create the ra_ctx in the VO
0096fd8 vo_gpu_next/context: split the swapchain creation from the GPU creation
b6a0dee vo_gpu_next/context: take the options from the ra_ctx
543a8c2 ci/mingw: update dependency versions
3d73d07 osdep/w32_register: don't set the default verb
faa7bd9 osdep/w32_register: remove the name from the file handler
a29643f osdep/w32_register: remove the previous registration before registering
b8eac6a osdep/w32_register: factor out the removal of the registration
11fa279 osdep/w32_register: notify the shell after changing associations
140fabe osdep/w32_register: register disc images and disc folder files
0360607 osxbundle: add a disc document type
55a67c8 etc/mpv.desktop: add DVD, Blu-ray and disc image types
b7fed9d stream_bluray: open the disc from index.bdmv
9f5c8b2 stream_dvda: open the disc from any of its IFO files
3d9e06b stream_dvdnav: open the disc from any of its IFO files
ae78064 osxbundle: remove the vcd URL scheme
2b362ce DOCS/man/options: mention the DVD-Audio AutoPlay handler
331ddd7 vo_gpu_next: move the renderer to gpu_next/video.c
f066dc3 vo_gpu_next: name the renderer functions after the struct
7aa49cf vo_gpu_next: move the renderer state into its own struct
5d98c0c vo_gpu_next: split the renderer teardown out of uninit()
74b13e8 vo_gpu_next: split the renderer setup out of preinit()
ced6a8e vo_gpu_next: read the options for the alpha request of a new context
f5f56d4 vo_gpu_next: factor out the alpha request
97abe73 vo_gpu_next: drop the checks for a partial init from uninit()
53f462d vo_gpu_next: don't run uninit() when the context can't be created
a507683 vo_gpu_next: pass priv to configure_queue()
15af0c0 vo_gpu_next: access the renderer state through functions
e6b5ca0 vo_gpu_next: factor out the check for an automatic ICC profile
69d8609 vo_gpu_next: split the option update out of control()
d02b531 vo_gpu_next: split get_image() from its vo callback
a982309 vo_gpu_next: split the format check out of query_format()
764e8f6 vo_gpu_next: split the rectangle update out of resize()
1ae97e7 vo_gpu_next: pass the framebuffer depth to render_frame()
1c41ed7 vo_gpu_next: pass the display state to begin_frame()
6969f2a vo_gpu_next: split the rendering out of draw_frame()
9f874b2 vo_gpu_next: put an externally set color space into the swapchain frame
45bb1d5 vo_gpu_next: compute the target params outside of the lock
e996050 vo_gpu_next: split the color space hint out of draw_frame()
ab888ac vo_gpu_next: split the queue update out of draw_frame()
82adc08 vo_gpu_next: factor out the render parameters of a frame
61523e5 vo_gpu_next: keep the framebuffer depth in priv
eb91f3d vo_gpu_next: read the display state once per frame
cc401bc vo_gpu_next: pass priv to video_screenshot()
6e68790 vo_gpu_next: pass priv to the option update functions
eb2d132 vo_gpu_next: set the frame queue size from the VO callbacks
3f34fc6 vo_gpu_next: keep the image params from reconfig
d6d356c vo_gpu_next: pass priv to update_overlays()
50d30a4 vo_gpu_next: keep the OSD source in priv
fc64eaf vo_gpu_next: rename the local struct osd_state
dde82e2 vo_gpu_next: reference priv from frame_priv
51cf0a5 vo_gpu_next: pass priv to helpers that don't need the vo
839bf44 vo_gpu_next: update the options before the alpha request
```
