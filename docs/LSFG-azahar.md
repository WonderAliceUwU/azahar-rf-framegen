# Lossless Scaling frame generation in Azahar RF

Question: can the Android build of the azahar-rf fork (`io.github.rfandango.azahar[.rf120]`)
get a built-in Lossless Scaling Frame Generation (LSFG) pass, as Peanuts
Native has, so that Super Mario 3D Land with the real-60 mod from
[ds-3ds-60fps-120fps](https://github.com/WonderAliceUwU/ds-3ds-60fps-120fps) (logic every VBlank, 60 images/s)
is shown at 120 images/s on the Retroid's 120 Hz top screen? This replaces the "real 120" route
(120 emulated VBlanks/s), which keeps needing per-game fixes (camera, jumps, intro).

Status: built and running on the Retroid (December 2026). **Section 6 is how it works now**, the settings and
the measurements; sections 1-5 are the study it started from, kept as written.

## 1. How Peanuts Native does it

Peanuts Native (`igawa6/peanuts-native` on GitHub, GPL-3.0; a Switch "native port" host, not a DS
emulator) has a per-game option *Graphics → Speed → Frame generation*. Relevant files:

| File | Role |
|---|---|
| `dm/gfx/vk_android/lsfg/lsfg_dll.c` (~200 lines C) | Reads the user's own `Lossless.dll` (a PE image). Its RCDATA resources already hold the frame-gen shaders as SPIR-V: takes the 25 modules of the "performance" set (native-FP16 variants) and renumbers their bindings. No DXBC translator needed. |
| `dm/gfx/vk_android/lsfg/lsfg_chain.c` (~450 lines C) | The Vulkan compute chain (mipmaps, alpha, beta, gamma, delta, generate passes) on the app's own `VkDevice`. Input: RGBA8 image per game frame. Output: up to 3 generated RGBA8 storage images. `flow_scale` 0.25–1 sets the optical-flow resolution. |
| `dm/gfx/vk_android/lsfg/lsfg_pacer.c` (~150 lines C) | Decides how many frames to generate for each game frame from the measured frame interval (handles a game dropping to 30, a floor of 30 fps base, etc.). |
| `dm/gfx/vk_android/vka_framegen.c` (~370 lines C) | The glue: one call per game frame from the present thread (`vka_fg_frame`). Copies the frame into the chain input, records the passes in one command buffer on the game's queue, returns the generated images and how long to hold each; the present shows them before the real frame. Settings by env (`DM_LSFG`, `DM_LSFG_MULT` 2–4, `DM_LSFG_TARGET`, `DM_LSFG_FLOW`), changed live from the in-game panel. |
| `android/app/src/main/java/dev/nxnative/android/Lsfg.java` | Finds `Lossless.dll` in a few known storage paths (or the user picks it), keeps a private copy, passes its path to the native side. Defaults: 2x, flow 50 % (on an Adreno 740 at 1280x720, 100 % was too slow at 3x). |

Lineage: that C code is a port of **Eden**'s (Switch emulator) C++ implementation
(`src/video_core/frame_gen/{lossless_dll,lsfg_translate}.cpp`,
`src/video_core/renderer_vulkan/present/{frame_gen_pacer,lsfg_*}.cpp`), which builds on
`PancakeTAS/lsfg-vk` (the Linux Vulkan layer). All GPL-3.0-or-later.

Key point: **it is in-process**, a pass inside the emulator's own Vulkan present. That is the only way to
get low latency on Android: the alternative, the standalone **LSFG-Android** app
(`FrankBarretta/LSFG-Android`), cannot hook another app's swapchain (Android 12+ forbids loading code
into a non-debuggable process), so it captures the screen with MediaProjection and draws generated
frames in an overlay, at a cost of roughly 50–80 ms extra latency (its own README's figure), plus a
capture indicator and accessibility setup. It works with Azahar today with no code, so it is a cheap
way to *judge artifacts*, not something to play with.

What the player needs: their own copy of Lossless Scaling's `Lossless.dll` (bought on Steam). It is
never bundled, downloaded or redistributed, and it must never be committed here. Peanuts Native on the
Retroid already uses one, so the device has it.

## 1b. Prior art for Azahar: Azahar-Thor-Framegen

`slushiimusic/Azahar-Thor-Framegen`, branch `thor-framegen` (September 2026, GPLv2): **stock Azahar
2126.0** (not azahar-rf) plus 7 commits for the AYN Thor (Adreno 740). Prebuilt release:
`AzaharThor-2126.0-framegen.apk` (tag `2126.0-thor`). Its `README-THOR.md` reports Mario Kart 7 at 5x
internal resolution going 59 → 118 fps on screen, a steady 8.47 ms per output frame, 2 dropped captures
in 156 601, GPU at 61 % on its lowest clock.

How it works (commit `14c7fdc5`, ~1.3k lines):
- **No frame-gen code of its own.** It `dlopen`s `liblsfg-android.so`, the prebuilt render loop of the
  LSFG-Android app, by mangled C++ symbol (`initRenderLoop`, `setOutputSurface`,
  `extract_dll_to_spirv`, ...), with the config struct copied verbatim (`lsfg_abi.h`: an ABI contract
  with that binary). The source tree does not contain the `.so`; the release APK bundles it. That library
  comes from the LSFG-Android subtree, whose license forbids commercial use and app stores.
- **Capture in-process instead of MediaProjection**: `vk_lsfg_capture.cpp` blits each composited
  `Frame::image` into one of 3 AHardwareBuffers inside `PresentWindow::CopyToSwapchain` (the same hook
  point as in section 2), in the same command buffer, and pushes it to the library when its fence
  signals.
- **Output on its own surface**: a `SurfaceView` (`surfaceLsfg`, `setZOrderMediaOverlay(true)`) laid over
  the emulator's in `fragment_emulation.xml`; the library presents real + generated frames there at
  120 Hz while Azahar keeps presenting its own swapchain underneath.
- Fixed settings: 2x, **flow scale 1.0**, performance shaders; a "quality" toggle (anti-artifacts) that
  the author measured as too slow (118 → 89 fps on the Thor).
- Thor-specific pacing (commit `264aa6eb`): pins the emulation window to the 60 or 120 Hz mode and paces
  emulation to the panel's *measured* rate (the Thor's "60/120 Hz" are 59.568/118.01 Hz). Paths are
  hard-coded: `/sdcard/Azahar/lsfg/Lossless.dll` (the settings picker copies it there),
  `/sdcard/Azahar/lsfg/shaders` (SPIR-V cache).
- Also: MAILBOX swapchain for the second display (fixes emulation stalls caused by it), pipeline cache
  warm-up before emulation starts, optional black frame insertion.

What it proves: an LSFG pass bolted onto Azahar's Vulkan present works and holds a clean 2x on a
dual-screen Android handheld. What it does not give: source for the frame-gen itself, a flow-scale
setting (the Retroid's Adreno 722 is weaker than the Thor's 740), azahar-rf's pacer and present modes,
or this fork's `refresh` patch.

Field report from the Retroid: the LSFG-Android overlay app (MediaProjection) does **not** play well on
it, while Peanuts Native's built-in frame gen at about 50 % flow runs games that start at 60 fps very
well. That is the best GPU-budget evidence available: the in-process pass at flow 50 % fits on this SoC.

## 2. Where Azahar RF presents (fork `rfandango/azahar-rf`, branch `experimental`, commit 9fa3232)

Android uses the Vulkan renderer (OpenGL ES exists too; frame gen only makes sense on Vulkan, see below).

- `src/video_core/renderer_vulkan/renderer_vulkan.cpp`
  - `RendererVulkan::Compose()` (called per emulated VBlank via `SwapBuffers` / `ComposeFrame(vblank)`):
    skips a VBlank whose image is unchanged (`ShouldPresentImage`), then `RenderToWindow(main_present_window, layout)`
    and, **on Android, `RenderToWindow(*secondary_present_window_ptr, secondary_layout)` for the second display**.
  - `RenderToWindow` → `DrawScreens` (`DrawTopScreen`, `DrawBottomScreen`, `RunShaderPresets` = librashader
    post-processing) into a `Frame`, then `PresentWindow::Present(frame, vblank)`.
- `src/video_core/renderer_vulkan/vk_present_window.cpp`
  - `Present()` asks `VideoCore::FramePacer` (`src/video_core/frame_pacer.cpp`) for a display time per image
    (`desired_time`, `VK_GOOGLE_display_timing`), from the VBlank number: VBlanks n apart are shown n
    refreshes apart; one VBlank per refresh or per whole number of refreshes.
  - Three ways to reach the screen, chosen in the constructor:
    1. **Copy path**: `PresentThread` → `CopyToSwapchain(frame)` blits the composited `Frame::image` into a
       swapchain image. This is where a frame-gen pass fits.
    2. **Draws into swapchain** (`draws_into_swapchain`, async presentation on Android): the screens are
       drawn straight into the acquired swapchain image (`DirectPresentThread`, `BindLate`). There is no
       intermediate image to interpolate from, so frame gen must turn this off.
    3. **Front buffer** (`vk_front_buffer.cpp`, ASurfaceControl + front-buffer AHardwareBuffer, used on
       eligible displays): also bypasses the swapchain; frame gen must turn this off too.
- Two screens: on a dual-display device (the Retroid Pocket Duo) the top screen is the main window and the
  bottom screen is the second window, each its own `PresentWindow` and swapchain. **Frame gen belongs only
  on the main window**: the HUD inside the top screen is interpolated with it (fine), the bottom screen
  stays untouched at 60 (no artifacts on the touch screen, no GPU spent on it). In a single-display layout
  (both screens in one window) the whole window would be interpolated; the bottom screen is mostly static
  so the cost is wasted GPU more than visible artifacts, but a later step could copy only the top screen's
  rectangle into the chain.

## 3. Plan

Port Peanuts Native's C files (or Eden's C++ originals, whose Vulkan style is close to Azahar's, both
descending from yuzu/Citra) into `src/video_core/renderer_vulkan/frame_gen/`:

1. **DLL + chain** (`lsfg_dll`, `lsfg_chain`): replace the `vka.h` helpers with Azahar's `Instance`,
   `Scheduler`, VMA allocations and descriptor code. Check device support at start (FP16, storage image
   formats, `StorageImageWriteWithoutFormat`, null descriptors / `VK_EXT_robustness2`); if missing, say so
   in the log and keep presenting normally.
2. **Present hook** in `PresentWindow` (main window only, copy path only): for each new `Frame`, copy
   `frame->image` into the chain input, run the shared passes, generate one image between the previous and
   this frame, present the generated image, then the real one. Without FG settings nothing changes; with
   FG on, force `draws_into_swapchain = false` and no front buffer.
3. **Pacing**: the RF `FramePacer` already supports "one VBlank per two refreshes". With FG the real image
   of VBlank n keeps its `desired_time` T and the generated one gets T − one refresh (8.3 ms). When the
   game repeats an image (`ShouldPresentImage` false, or a 30 fps scene) generate nothing rather than
   interpolate between identical images. Peanuts Native's `lsfg_pacer` covers the variable case and can be
   adopted later.
4. **Settings** (Kotlin): an "LSFG" toggle (per game via `config/custom/<TID>.ini`), multiplier fixed at
   2x, flow scale (default 50 %), and a picker for `Lossless.dll` copied into app-private storage (same
   rule as Peanuts Native: never in the APK). JNI to pass the path and live changes.
5. **Display mode**: with FG on and a 60 VBlank/s game, ask for the 120 Hz mode, the way the
   `external-refresh` patch does with `getRefreshMultiplier()` (`EmulationActivity.kt`); FG on means
   "display multiplier 2" while the core's VBlank multiplier stays 1.
6. **Measure on the Retroid**: GPU time of the chain (Azahar already reports GPU time,
   `ReportGpuTime`), shown fps, and pacing misses, in SM3DL (busy level, camera pan) at the internal
   resolution the player uses; then flow 25/50/75 %.

License: Azahar is GPLv2-or-later, the LSFG code GPLv3-or-later; the combined APK is GPLv3 (allowed by
"or later"). Fine for a personal build and for publishing the source; an upstream PR to azahar-rf would
need its maintainer to accept that, and the feature must be built so the APK works with no DLL.

## 4. Effort and risks

**Effort**: about 1.5–2k lines (≈800 ported, ≈500 glue in `PresentWindow`/pacer, ≈300 Kotlin/JNI) and
several days of work, most of it pacing and device bring-up rather than the chain itself. The APK build is
already set up (~25 min per build). It cannot be tested on the Mac bench
(the libretro core has no Android present path); every check is on the Retroid.

**GPU cost** (the main risk). The Retroid Pocket Duo has a Qualcomm Q-7790 (Adreno 722, a mid-range
GPU, very roughly half an Adreno 740). Peanuts Native needed flow 50 % on an Adreno 740 at 1280x720.
Here the main window is the 1080p top panel: the chain would run at window size (the composited image).
Mitigations, in order: flow 25–50 %; feed the chain the top screen at **internal resolution** (e.g.
400x240 x3 = 1200x720) instead of the 1080p window, which needs the generated image to go through the
final upscale/blit; lower the internal resolution. If emulation plus FG does not fit in 8.3 ms of GPU per
output frame, the game itself starts dropping VBlanks and the result is worse than plain 60.
Requirement noted by LSFG-Android: `VK_EXT_robustness2` (Adreno 7xx class), which the 722 should have.

**Latency**: interpolation needs the next real image before it can show the in-between one, so each real
image reaches the screen about half a base frame (≈8 ms) plus the chain's GPU time later than without FG:
≈10–15 ms added. Fine for a platformer; **not** for rhythm games (Project Mirai DX keeps its own
tick-based 60/120 mods).

**Artifacts**: LSFG estimates motion from two images only. Expected: shimmering at the edges of the HUD
(coin counter, timer) over a moving background, around Mario during fast camera turns, and at screen
edges. The bottom screen, on its own display, is unaffected. Scene cuts and loading screens produce a
one-frame blend (the pacer's warm-up after a stall hides most of it).

**Present modes**: FG forces the copy path, giving up RF's direct-to-swapchain and front-buffer paths,
which exist to cut latency; part of that latency comes back.

**Maintenance**: azahar-rf `experimental` moves fast (present code, pacer); a patch this size touching
`vk_present_window.cpp` will need rebasing often.

## 5. Recommendation

Build it, **on azahar-rf**. The GPU-cost doubt is mostly settled by Peanuts Native running well at flow
~50 % on the Retroid itself. The base has to be azahar-rf, not stock Azahar: on the Retroid it runs some
games 30–40 fps faster than stock, and that headroom is what makes a steady 60 base (and room for the
frame-gen pass) possible. Thor's fork is stock 2126.0, so it is a reference, not a base. Steps:

1. **Optional: try the Thor APK** (no code, only with the player's OK to install a third-party APK)
   just to see LSFG's artifacts on SM3DL; its speed says nothing, since it lacks azahar-rf's gains. The
   SM3DL real-60 mod is a `code.ips` that needs only 60 VBlanks/s, so it runs on stock Azahar 2126.0.
   Check its package id before installing so it does not replace another Azahar. It judges the artifacts
   and latency of in-process LSFG on this game. Expect it to be heavier than needed (flow fixed at 1.0)
   and its pacing to be tuned to the Thor's panel, so a stutter there is not a verdict on the approach.
2. **Port to azahar-rf with Peanuts Native's GPL source** (section 3), not Thor's prebuilt
   `liblsfg-android.so`: own source (rebuildable, no binary ABI tied to mangled symbols, no
   non-commercial blob in the APK), flow scale as a setting (default 50 %, as on Peanuts Native), and
   generated frames presented in Azahar's own swapchain through RF's `FramePacer` (no second surface).
   Take from Thor: the capture point (`CopyToSwapchain`, main window), the `Lossless.dll` picker flow,
   and its secondary-display MAILBOX fix if RF does not already cover it.
3. **Measure** on the Retroid in SM3DL: GPU time, output fps, pacing misses, flow 25/50/75 %.

Compared with real 120: FG is generic (any 60 VBlank game, no per-game bug hunting) but adds latency and
artifacts and depends on GPU headroom; real 120 is exact and latency-free but per-game work. For SM3DL
the FG route is the better bet if step 2's numbers fit.

## 6. What was built, December 2026

On the `framegen` branch of this fork, on top of azahar-rf's `experimental`: emulated display refresh for
external mods (`load/mods/<TID>/refresh`), a package id and name of its own (Azahar RF 120, installs next to
azahar-rf), a build fix, and frame generation. `experimental` here is kept equal to azahar-rf's.

To bring in azahar-rf's latest changes and build:

    tools/update-framegen.sh [--install]

It merges azahar-rf's `experimental` into `framegen`. On a conflict it stops: fix it, commit, run it again
with `--build`. The most likely places are `vk_present_window.cpp` and the FPS overlay in
`EmulationFragment.kt` (the one conflict met going from 9fa3232 to c6b535d, 23 commits). If azahar-rf gets
frame generation of its own, revert the "Frame generation (LSFG)" commit.

Needs NDK 27.3.13750724, JDK 21 and CMake 3.25 or later.

What it adds:
- `src/video_core/renderer_vulkan/frame_gen/`: Peanuts Native's `lsfg.h`, `lsfg_chain.c`, `lsfg_dll.c`
  (GPL-3.0-or-later, with its `LICENSE.md`/`COPYING`; only the include of its host header changed) and
  `lsfg_shim.{h,c}`, which fills the entry points and device the chain expects (`vk`, `V`, three helpers)
  from Azahar's device. Built only for Android (`src/video_core/CMakeLists.txt`).
- `vk_frame_gen.{h,cpp}` (`Vulkan::FrameGen`): loads the DLL's shaders once, makes the chain at the
  window's size (output images of its own), and records per composited image: blit into the chain input,
  shared passes, one generation at t = 0.5 (2x) into `Output()`.
- `vk_instance.cpp`: enables `shaderFloat16` (`VK_KHR_shader_float16_int8`), 16-bit storage,
  `shaderStorageImageExtendedFormats`, `shaderStorageImageWriteWithoutFormat`; `IsFrameGenCapable()`
  (those + null descriptors).
- `vk_present_window.cpp`: when frame gen is asked for, the main window uses the copy path (no
  draw-into-swapchain, no front buffer). `PresentGenerated()` runs in `CopyToSwapchain` before the real
  image: one submission waits for the image's `render_ready` and feeds the chain, before a swapchain image is
  asked for; from the second image on, another blits the generated image into its own swapchain image and
  presents it. Its present id carries bit 31, so the pacer ignores its timings. The real image then goes out as before, without waiting for
  `render_ready` again (queue order covers it). No display times: see the results below. Each window has its
  own chain, so the bottom screen can generate too; a display slower than ~83 Hz is left out.
- `heuristics/frame_gen_pacing_policy.h` (`FrameGenPacingPolicy`): keeps the emulation in step with the
  display while frame gen is on, in place of the pacer. The speed is matched to two refreshes per VBlank
  (about 0.5 % on a 120.28 Hz display) and corrected by up to 0.3 % so that generated images are ready about
  2 ms before the display needs them. Where they all wait a refresh or more, generated images are left out to
  take the queue off at once, frames still waiting to be presented included. Where the GPU is what is behind,
  none are. The display's presentation deadline comes from Android (`RefreshRateUtil.kt`).
- FPS overlay: `FPS: 60 (FG: 120)`, the second number being the images the top display reports as shown.
- `EmulationActivity.kt`: with frame gen on, the display mode is at least 2 × 60 Hz.

Settings: Graphics > Frame generation (LSFG), global or per game, off by default:
- screens: off / top / both (switching on takes effect when the game starts; the rest is live);
- motion estimation resolution (flow), 25-100 %, default 25;
- generation resolution, 50-100 % of the window, default 100;
- fixed elements (HUD) threshold, LSFG's `uiThreshold`, default 50 %. Experimental, effect not checked.

The player's own `Lossless.dll` is read from `/sdcard/Azahar/lsfg/`, then `/sdcard/Download/LSFG/`, then
`/sdcard/Download/`. Log: `Render_Vulkan` lines starting "Frame generation"; chain errors under logcat tag
`AzaharLSFG`.

Not tested yet: both screens, generation resolution below 100 %, and the HUD threshold.

### Results on the Retroid (2026-12-20, SM3DL EUR, real-60 release build, 4.5x internal resolution)

The chain loads the player's `Lossless.dll` (25 shaders) and is made in 0.6–0.9 s (once per window size).
The display's own timings (`VK_GOOGLE_display_timing`), logged every 5 s by `NoteShownForStats`:

| Present mode | Shown / s | Generated + real in 5 s | Gaps of 1 / 2 / 3+ refreshes |
|---|---|---|---|
| frame gen off (`lsfg/off`) | 59.9 | 0 + 300 | 0 / 297 / 3 |
| on, each image with a display time (first version) | 75–89 | ~270 + 150–250 | ~290 / ~140 / ~10 |
| on, plain FIFO, pacer off for the main window | **119.5–119.7** | 299 + 299 | 594 / 4 / 0 |

Emulation stays at 60 VBlanks/s in all cases. Lessons:
- **Do not give the two images display times.** With `desiredPresentTime` the compositor drops a real image
  whose time has passed once the next generated one is ready; the generated image's GPU work delays the real
  one (same queue), and the pacer does not know about it. Plain FIFO shows every image, one a refresh. The
  cost: RF's pacer is off for the main window while frame gen is on (`FrameGenPacingPolicy` trims the speed).
- **The mod must be real-60** (60 VBlanks/s, no `refresh` file). With the real-120 mod (`refresh` = 2)
  each real image still takes two refreshes, so emulation falls to 60 VBlanks/s and the game runs at half
  speed.
- The player saw no typical frame-gen artifacts at flow 50 %.
- **GPU cost** (Vulkan timestamps around the chain's work, `GpuSpanMeter`, sampled; Retroid with its
  high-performance mode off, chain at the window's 1012x1800, emulation at 4.5x internal resolution):

  | Flow | GPU per generated image | Shown / s | Emulation |
  |---|---|---|---|
  | 50 % | 11.4–11.8 ms | 90–109 (drops) | 56–58 VBlanks/s: too slow |
  | 25 % | 4.7 ms | 120.3 (602 of 602 after 1 refresh) | 60 |
  | off | 0 | 59.8 | 60 |

  Flow 50 % costs ~70 % of the GPU at 60 images/s and slows the emulation unless the high-performance mode
  is on; **flow 25 % is the default to use** on this device (Peanuts Native's 50 % default is for Switch
  games at lower output rates). Next saving if needed: run the chain on the top screen at internal
  resolution instead of the window's size.
- **Battery** (2026-12-20, Monster Hunter 3 Ultimate, a static scene, on battery; a logger on the device
  sampled `power_supply/battery` current x voltage every second; frame gen alternated every 60 s):

  | Setup | Battery power |
  |---|---|
  | azahar-rf release, the game's 120 FPS mod (~83 fps reached) | 5.26 W |
  | rf120 + LSFG prototype, 60 FPS mod + frame gen (flow 25 %, chain 1080x1920) | 4.94 W |
  | rf120, 60 FPS mod, frame gen off | 4.03 W |

  Frame gen costs ~0.9 W over plain 60; the 120 mod costs ~1.2 W and still falls short of 120 (~83 fps).
  Against that partial 120 frame gen saves only ~0.3 W (~6 %), but in this game it is the only way to a full
  120 in the device's normal mode: a real 120 needs the high-performance mode (higher clocks and voltages), whose
  power was not measured and can only be higher than 5.26 W. (The kgsl GPU busy and
  clock files read constant values on this device: not usable for this.)
- **Monster Hunter 3 Ultimate on c6b535d, settings UI build** (flow 25 %, top screen, 5.2-5.5 ms of GPU an
  image): 119.3-119.7 images/s in free roam. Before that, in one busier stretch, only 190-225 of 300 real
  images were shown in 5 s (95-105 images/s). Cause not established: the player reported moments locked to
  30, but with generation paused right after, 300 of 300 real images were shown, with uneven gaps. A
  schedule of display times with a margin (~2 refreshes) was written as a fix and dropped unmeasured: the
  player does not want added latency.
- **Pacing policy** (2026-12-21, Monster Hunter 3 Ultimate, flow 25 %, normal mode, the same recorded button
  presses replayed from the game's start, one run each; latency is from hand-over to display):

  | | One left out at a time | Whole queue at once (current) |
  |---|---|---|
  | Talking to the chief after a load (GPU nearly full), images/s | 112-117 | 114-119 |
  | Same, average latency | 117-130 ms | 52-102 ms |
  | First 10 s of the hunting area after its load, average latency | 133, then 96 ms | 65, then 47 ms |
  | Hunting area afterwards, average latency | 36-49 ms | 38-47 ms |
  | Hunting area afterwards, images/s | 118-120 | 118-120 |

  Tried and dropped: a high-priority queue for the generation, waiting for the GPU before presenting, leaving
  images out whenever they come late, and holding a refresh where taking it off does not last. All showed fewer
  images while talking to the chief (under 100 a second in the worst stretches). Scenes the game locks to
  30 fps are shown at 60 with uneven gaps. Only tested with this game.
- Changing flow, resolution or threshold rebuilds the chain (~0.6-1 s stall).
- Live A/B: `touch /sdcard/Azahar/lsfg/off` pauses generation within a second, `rm` resumes it.

## Sources

- Peanuts Native: https://github.com/igawa6/peanuts-native (`dm/gfx/vk_android/lsfg/`,
  `dm/gfx/vk_android/vka_framegen.c`, `android/app/src/main/java/dev/nxnative/android/Lsfg.java`)
- Eden: https://git.eden-emu.dev/eden-emu/eden (`src/video_core/frame_gen/`, `renderer_vulkan/present/`)
- lsfg-vk: https://github.com/PancakeTAS/lsfg-vk
- LSFG-Android: https://github.com/FrankBarretta/LSFG-Android
- Azahar-Thor-Framegen: https://github.com/slushiimusic/Azahar-Thor-Framegen/tree/thor-framegen
  (`README-THOR.md`, commits `14c7fdc5` capture + render loop, `25f408c6` settings, `264aa6eb` pacing)
- azahar-rf: https://github.com/rfandango/azahar-rf
- Retroid Pocket Duo specs: https://www.notebookcheck.net/Retroid-shares-more-Pocket-Duo-details-alongside-surprise-reveal-of-the-Pocket-Duo-Lite.1394642.0.html
