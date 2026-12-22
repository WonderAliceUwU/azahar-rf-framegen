# WideMelon at 120 Hz on the Retroid Pocket Duo (feasibility)

Question: can WideMelon (a melonDS fork that renders DS 3D in real widescreen) use the 120 Hz of the
Retroid's two screens, and is it worth building?

Status: research only (2026-12-21), from reading the source. Nothing was built, installed or measured on
the device. Points marked **(check)** need the Retroid connected.

## Short answer

- **Do not build frame generation or real 120 fps.** Frame generation adds latency, and WideMelon's
  widescreen only exists in its OpenGL renderer, while the frame-gen code is Vulkan.
- **Showing each frame twice needs little or no work.** The app already redraws on every display refresh,
  so if Android runs the panel at 120 Hz it does this today. What it never does is *ask* for 120 Hz, and
  Android may hold it at 60 because it declares itself a game.
- Next step: check which rate it really gets (section 5). Only if it is 60, make a small patch
  (about 50-100 lines) that asks for 120.

## 1. What it is and how it paces frames

There are two repositories:

| Repository | Platforms | Frontend |
|---|---|---|
| `pruefsumme/widemelon` (read at `6ff56eb`) | Windows, macOS, Linux. **No Android build** | Qt/SDL, desktop OpenGL |
| `pruefsumme/widemelon-android` (`fcfb30c`, v1.1.0) + core `pruefsumme/melonDS-android-lib`, branch `widemelon` (`6fd7f09`) | **Android**, APK in its releases | Kotlin, fork of WatermelonDS / melonDS-android |

Only the Android one matters here; every path below is in it (`lib/` = `melonDS-android-lib/src/`,
`cpp/` = `app/src/main/cpp/`, `render/` = `app/src/main/java/me/magnum/melonds/ui/emulator/render/`,
`emulator/` = its parent folder). It installs next to other melonDS builds (its own package id).

Emulation and presentation are two independent loops joined by a frame queue:

- **Emulation: a sleep timer at 60.0 fps.** `cpp/MelonDSAndroidJNI.cpp:3325` computes the frame time from
  `targetFps` (`:83`, 60) and `:3377-3387` sleeps the rest. It follows neither vsync nor audio. The audio
  output adapts to the emulation instead (`:894-901` gives it the speed hint 60 / 59.826).
- **Presentation: once per display refresh.** `render/ChoreographerVSyncFrameRenderer.kt:29-45` asks for a
  render on every vsync callback.
  - **OpenGL** (the only renderer with widescreen): `cpp/MelonDSAndroidJNI.cpp:1747` takes the newest frame, or
    **the previous one again** if there is none (`cpp/renderer/FrameQueue.cpp:125-139`), draws it on every
    surface and swaps with interval 0 (`render/GlContext.kt:42`, `emulator/EmulatorSurfaceView.kt:135-136`).
  - **Vulkan** (no widescreen): `cpp/renderer/VulkanSurfacePresenter.cpp`. Presents only new frames and
    prefers IMMEDIATE, then MAILBOX (`:377-382`).
- **Two screens:** the bottom one is a `Presentation` on the second display
  (`emulator/EmulatorActivity.kt:1592`), drawn by the same thread on the main display's vsync.
- **Refresh rate:** no call to `setFrameRate`, `preferredDisplayModeId` or `preferredRefreshRate` anywhere.
  WatermelonDS and melonDS-android do not have one either. The manifest declares
  `appCategory="game"` and `isGame="true"` (`app/src/main/AndroidManifest.xml:39-41`), and since Android 15 a
  game that does not ask for a rate can get 60 Hz by default. Whether the Retroid's Android 16 applies that
  is unknown **(check)**.

## 2. Option (a): 120 Hz panel, each DS frame shown twice

**What it gives.** No extra motion: still 60 different images per second. Two real gains:
- A finished frame waits for the next refresh about 4 ms on average instead of 8 (calculated).
- The 60.0 fps sleep timer and the panel drift apart, so now and then a frame is repeated or dropped. That
  hitch is 8.3 ms at 120 Hz instead of 16.7.

**Cost.** The panel at 120 Hz plus twice the final blits. Battery not measured; the emulation work is the same.

**Where.**
- Ask for the rate: `Surface.setFrameRate(120f, ...)` in `emulator/EmulatorSurfaceView.kt:68`
  (`surfaceCreated`), which covers both screens because both use that view. If that is not enough, also set
  `preferredDisplayModeId` on the activity's window and on the second screen's
  (`render/ExternalPresentation.kt`), as azahar-rf does for its window.
- Optional, to save GPU: in `cpp/MelonDSAndroidJNI.cpp:1764-1814`, skip the draw and swap when the frame is
  the one already on screen and the surface has not changed. RetroArch-style shaders would otherwise run
  120 times a second (`:1791`); widescreen frames already skip them
  (`cpp/renderer/OpenGlRetroArchFilter.cpp:171-173`).
- The pacing already copes with 120: the "wait for a late frame" deadline is off for refresh periods under
  13.3 ms (`render/ChoreographerFrameRenderer.kt:10`).

## 3. Option (b): frame generation (LSFG)

The Azahar prototype ([LSFG-azahar.md](LSFG-azahar.md)) proves the method on this device: 2x, flow 25 %, plain FIFO,
4.7 ms of GPU per generated image at 1012x1800. Porting it here is harder:

| Route | Where | Problem |
|---|---|---|
| WideMelon's Vulkan renderer | Before `vkQueuePresentKHR` (`cpp/renderer/VulkanSurfacePresenter.cpp:6013`). Also FIFO (`:377`), transfer usage on the swapchain (`:2883`), FP16 and storage-image features at device creation (`lib/VulkanContext.cpp:560-575`) | **Loses the widescreen**, the reason to use this fork |
| OpenGL renderer + Vulkan present | Take the texture at `cpp/MelonDSAndroidJNI.cpp:1787-1812`, share it through an `AHardwareBuffer`, run LSFG and present from a Vulkan swapchain on the main surface | A second presenter plus GL/Vulkan synchronisation, on top of the ~1,900-line Azahar patch |

Other costs:
- **Latency.** Interpolation holds each real frame until the in-between one is shown: about 10-15 ms more in
  the Azahar estimate. The player asked for no added latency.
- **Power.** On Azahar it cost about 0.9 W over plain 60.
- **Image.** DS menus, text and sprites are low-resolution pixel art, a bad case for motion estimation
  (expected, not tested). The queue's texture holds both screens one above the other, so the top one must be cropped.
- **It needs 60 different frames.** Most DS games run at 30, so half the emulated frames are repeats, which
  the generator must detect. With a 60 fps cheat every frame is new. This is where the [ds-3ds-60fps-120fps](https://github.com/WonderAliceUwU/ds-3ds-60fps-120fps) cheats help.

A cheaper chain is possible (run it on the DS image at internal resolution instead of the window), but that
does not remove the latency.

## 4. Option (c): real 120 fps

Not realistic. The DS makes one VBlank per 263 lines of 355 dots, 59.83 per second (`lib/GPU.cpp:45-47`,
scheduled at `:2537-2539` and `:2675`). There are two ways to get 120:

1. **Run the whole console at 2x** (what fast-forward does, `cpp/MelonDSAndroidJNI.cpp:2976-2978`). Game,
   timers and music all run double, and every one has to be slowed down again. Twice the emulation cost.
2. **Halve the line length** (`LINE_CYCLES`, `lib/GPU.cpp:45`), so there are two VBlanks in the same time.
   Music keeps its speed, but the game gets half the CPU time per frame, so it would also need an
   overclocked ARM9. This breaks the console's timing for every game.

**Do the 60 fps cheats change that?** Not really. They take a game from 2 VBlanks per step to 1, which is
already the DS limit ([METHOD.md](https://github.com/WonderAliceUwU/ds-3ds-60fps-120fps/blob/main/docs/METHOD.md), 5b). They do leave a map of the places that depend on the step, so a
120 version would know where to look. But it would be a second full port per game: speeds ÷2 again,
gravity ÷4 again, timers ×2 again, less fixed-point precision, and everything still locked to VBlank
(menus, scripts) at double speed. Some scenes do not hold 60 on the DS's CPU even now.

## 5. Recommendation

| Option | Build it? | Effort |
|---|---|---|
| (a) ask for 120 Hz | **Only if the check shows 60 Hz** | ~50-100 lines of Kotlin/C++, plus setting up the APK build |
| (b) frame generation | **No** | Larger than the Azahar prototype, adds latency |
| (c) real 120 | **No** | A new port per game plus emulator timing changes |

Check first, with the Retroid connected and the player's OK to install the v1.1.0 APK. With a game running:

```bash
adb shell getprop ro.surface_flinger.game_default_frame_rate_override
adb shell dumpsys display | grep -iE "activeMode|renderFrameRate"
```

Android's developer option "Show refresh rate" gives the same answer on screen. Then:
- **120:** nothing to build, option (a) is already happening.
- **60:** try the developer option that disables the default frame rate for games. If that fixes it, no
  build is needed; otherwise make the patch, which is small enough to offer upstream.

The rest of WideMelon's value (widescreen, OpenGL only) does not depend on any of this. The 60 fps cheats
have not been tried in it; as a separate app it needs its own import of the cheats XML.

## Sources

- https://github.com/pruefsumme/widemelon, https://github.com/pruefsumme/widemelon-android,
  https://github.com/pruefsumme/melonDS-android-lib
- WatermelonDS (`5545a75`): https://github.com/SapphireRhodonite/WatermelonDS ·
  melonDS-android (`909647b`): https://github.com/rafaelvcaetano/melonDS-android
- Android's 60 Hz default for games: https://developer.android.com/games/optimize/display-refresh-rate-change
- The developer option: https://9to5google.com/how-to-disable-default-frame-rates-for-games/
- [LSFG-azahar.md](LSFG-azahar.md), [METHOD.md](https://github.com/WonderAliceUwU/ds-3ds-60fps-120fps/blob/main/docs/METHOD.md)
