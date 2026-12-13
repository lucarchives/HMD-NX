# How Many Dudes NX

Unofficial offline port of the Android version of How Many Dudes for a modded Nintendo Switch.

**Download:** see [Releases](https://github.com/lucarchives/HMD-NX/releases) (also in the repository: [HowManyDudes-NX-0.7.1.zip](HowManyDudes-NX-0.7.1.zip))

```
How Many Dudes NX 0.7.1 - unofficial offline port for Nintendo Switch
=====================================================================

This homebrew runs the Android version of How Many Dudes on a modded
Nintendo Switch. It does NOT contain the game: you must provide your
own legally obtained copy of the Android APK (version 100.1.78).

Requirements
------------
- A Switch running custom firmware (Atmosphere) with the Homebrew Menu.
- Recommended: open the Homebrew Menu through a game (hold R while
  starting a game, "title override") rather than from the Album, so the
  game gets the console's full memory.
- Your own How Many Dudes APK, version 100.1.78 (about 330 MB). The
  port checks its SHA-256:
  05c8aaba75f3cae5d563d022ac8cae475839444050165f15f43c04a723a6ddca
  Any other version or file is refused.

Installation
------------
1. Copy the "switch" folder of this zip to the root of the SD card
   (it contains switch/hmd/hmd.nro).
2. Copy your APK to the SD card as:  /switch/hmd/game.apk
3. Start "How Many Dudes" from the Homebrew Menu.

The first launch checks the whole APK (this takes a while), then writes
/switch/hmd/apk.verified so later launches start faster. After the
game's loading screen, a yellow progress bar preloads the graphics
(about 7 seconds); the first round then plays without stutter.

Controls
--------
- Touch screen: works as on a phone.
- Left stick / D-pad: move the on-screen cursor.   A: click.
- Right stick: scroll (collection, lists).
- B: back      +: pause      -: phone
- L / Y / R: slow / normal / fast speed
- X: dude juice   ZL: health potion   ZR: spores
- Left stick click: lightning   Right stick click: meteor
- Touching the screen switches back to touch mode at any time.
- Hold + and - together to quit (or use HOME and close the software).

Saves
-----
Saves are in /switch/hmd/files/Game (backup copy in
/switch/hmd/files/Backup/Game). Copy that folder to keep or move your
progress to another console.

Options (empty files in /switch/hmd)
------------------------------------
Create an empty file with one of these names to change a behaviour:
  no-preload    do not preload the graphics at startup
  mesa-astc     let the graphics driver decode textures (slower, one core)
  sync-saves    write saves directly instead of in the background
  no-gpu-boost  keep the GPU and memory clocks at their defaults
  no-overclock  keep the CPU at its default clock (slower game)
  no-gamepad    controller off (touch only)
  safe-mode     touch only, every optional feature off (troubleshooting)
  profile       performance profiler (diagnostic, written to boot.log)

The port raises the CPU to 1785 MHz, the memory to 1600 MHz and the GPU
to the highest clock of the current mode while the game runs, and puts
them back when it closes. sys-clk profiles may override these clocks.

Troubleshooting
---------------
Every launch writes /switch/hmd/boot.log. Keep it when reporting a
problem.

Notes
-----
- Unofficial fan port, not affiliated with the game's developers or
  with Nintendo. Do not share the APK or the game's data.
- Online features are not available (offline port). The game's licence
  check is not faked or bypassed: it is simply absent, as on a device
  without it.
```

## Building from source

Requirements: devkitPro with devkitA64 and libnx (the Mesa, EGL and
libdrm_nouveau libraries the port links against are in `projet/vendor`).

```bash
export DEVKITPRO=/opt/devkitpro
cd projet && make
```

The output is `projet/hmd.nro`.

| Path | Content |
|---|---|
| `projet/source/` | The port: ELF loader, bionic libc layer, threads, files, fake JNI/Java, GameMaker runner host (`gm_*.c`), audio, GL helpers |
| `projet/tools/` | Helper scripts (binding plan generator, profile resolver) |
| `projet/vendor/switch/` | Mesa / EGL / libdrm_nouveau headers and static libraries for the Switch |
| `validation/` | Host-side tests and SD card preparation scripts |
| `docs/` | Development notes (in French): approach, change log per version |

No game files are in this repository. The game's Play protection module
(`libpairipcore.so`) is neither loaded nor bypassed, and the game's licence
check is not faked.
