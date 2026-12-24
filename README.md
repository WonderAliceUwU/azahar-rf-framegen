# Azahar RF 120

**An unofficial fork of [Azahar RF](https://github.com/rfandango/azahar-rf) that adds frame generation on Android, to
show 60 fps games at 120.** Please don't report problems with it to Azahar RF or Azahar.

## What this fork adds

- **Frame generation (LSFG)**, in *Graphics › Frame generation (LSFG)*, for every game or for one. It puts a generated
  image between each two of the game's. Off by default.
- **Pacing made for it:** the emulation keeps in step with the display, and generated images are left out when they
  would add delay.
- **120 Hz for your own mods:** a file named `refresh` with a `2` inside, in `load/mods/<title ID>/`, makes the emulated
  screen refresh at 120 Hz, as the built-in 120 FPS mods do.
- **16:9 in more games:** the wide top screen also recognises games that join the projection and the camera, such as
  Monster Hunter 3 Ultimate.
- **Worlds of the bottom screen in 16:9 (branch `wide-field`, work in progress):** a mod can say when the game shows its
  world or a match on the bottom screen. The emulator then shows it on the wide top screen, with more of it at both sides,
  puts the map or the scoreboard below, and moves the touches with it. Made for Inazuma Eleven 1 and 2 and only tested with
  them; a game without such a mod is not changed.

### Using frame generation

1. You need your own copy of [Lossless Scaling](https://store.steampowered.com/app/993090/Lossless_Scaling/). Copy its
   `Lossless.dll` to `Azahar/lsfg/` or `Download/LSFG/` on the device. It is not part of this project and is never included.
2. Pick the screens in *Graphics › Frame generation (LSFG)* and start the game again.
3. Use a game or mod that runs at **60**. With a 120 FPS mod the game would run at half speed.
4. Leave motion estimation at 25 % to begin with. At 50 % a Retroid Pocket Duo is too slow in its normal mode.

On that device, Super Mario 3D Land and Monster Hunter 3 Ultimate are mostly shown at 118 to 120 images a second, with
drops in heavy scenes. It costs about 0.9 W more than plain 60. Generating on both screens has not been tested, and no
other device has been tried.
[Measurements and how it works](docs/LSFG-azahar.md).

### Getting it

There is no download yet: build the `framegen` branch ([what you need](docs/LSFG-azahar.md#6-what-was-built-december-2026)).
It installs next to Azahar RF as "Azahar RF 120". The `experimental` branch is Azahar RF's own, without these changes.

The frame generation code comes from [Peanuts Native](https://github.com/igawa6/peanuts-native), which ported it from
[Eden](https://git.eden-emu.dev/eden-emu/eden), based on [lsfg-vk](https://github.com/PancakeTAS/lsfg-vk) (GPL-3.0-or-later).

---

# About Azahar RF

From here on this is the original README. Its releases are those of Azahar RF, without the changes above.

**Azahar RF is an experimental fork of Azahar, the Nintendo 3DS emulator. It targets Adreno GPUs only.**

- **Adreno only:** it is made for Android devices with a Qualcomm Adreno GPU. Other GPUs are neither supported nor tested.
- **Experimental:** expect bugs, and things that change from one build to the next.
- **Not an official Azahar release:** please don't report problems with it to the Azahar project.

Builds are on the [Releases](https://github.com/rfandango/azahar-rf/releases) page. They come with a Vulkan driver for Adreno GPUs, based on Mesa's Turnip, and install next to Azahar.

## Built-in Mods

Available per game from the **Mods** screen (long-press a game in the library).

| Game | Mods | Regions |
| --- | --- | --- |
| Dragon Quest VIII: Journey of the Cursed King | 60 FPS, 120 FPS | EUR, USA, JPN |
| Fire Emblem: Awakening | 60 FPS, 120 FPS, 16:9 | EUR, USA, JPN |
| Kid Icarus: Uprising | 60 FPS, 120 FPS | EUR, USA |
| Kirby: Planet Robobot | 120 FPS | EUR, USA, JPN, KOR |
| Mario Kart 7 | 120 FPS, 16:9 | EUR, USA, JPN, KOR, TWN |
| Metroid: Samus Returns | 60 FPS, 120 FPS | EUR, USA, JPN |
| New Super Mario Bros. 2 | 120 FPS | EUR, USA, JPN, KOR |
| Super Mario 3D Land | 60 FPS, 120 FPS, 16:9 | EUR, USA, JPN, KOR, TWN |
| The Legend of Zelda: A Link Between Worlds | 120 FPS | EUR, USA |
| The Legend of Zelda: Majora's Mask 3D | 60 FPS, 120 FPS | EUR, USA, KOR |
| The Legend of Zelda: Ocarina of Time 3D | 60 FPS, 120 FPS, Free camera | EUR, USA, KOR |
| Theatrhythm Final Fantasy: Curtain Call | High detail models | USA |
| Xenoblade Chronicles 3D | High detail models | EUR, JPN |

*Azahar RF is not affiliated with or endorsed by Nintendo or the Azahar project.*
