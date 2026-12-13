# How Many Dudes NX

**Offline homebrew port of How Many Dudes for Nintendo Switch 1 — version 0.7.1.** The NRO loads the GameMaker runner (`libyoyo.so`, YYC-compiled ARM64) from the Android APK 100.1.78. It gives it an emulated Android environment: JNI, the runner's Java side (`RunnerJNILib`), EGL, AudioTrack and files. The game is playable from start to finish: menus, rounds, the collection and saves. Sound, the touch screen and the Joy-Con all work. It runs at 55–60 frames per second, with slowdowns in the most crowded rounds (tested with up to 720 units on screen).

> **Important: this repository contains no game code or data.** You must supply **your own copy of How Many Dudes (Android APK 100.1.78), obtained legally** by buying the game. Do not ask for or share the APK or the game data.

## Installation

You need a Switch running Atmosphère with the homebrew menu.

1. Download `HowManyDudes-NX-0.7.1.zip` from the [**Releases**](https://github.com/lucarchives/HMD-NX/releases) page.
2. Copy its `switch` folder to the root of the SD card.
3. Rename your own How Many Dudes 100.1.78 APK to `game.apk`. Put it in `sdmc:/switch/hmd/`, next to `hmd.nro`. The port checks its SHA-256 and refuses any other file:
   `05c8aaba75f3cae5d563d022ac8cae475839444050165f15f43c04a723a6ddca`
4. Start "How Many Dudes NX" from the homebrew menu, preferably in application mode rather than from the Album, so the game gets the console's full memory. To do this, hold R while opening an installed game.
5. The first launch takes longer because it checks the whole APK. A file `apk.verified` then speeds up later launches.

At every launch, after the game's own loading screen, a yellow progress bar appears over the title artwork for about 7 seconds. It prepares all the game's graphics in advance, so that the first round does not stutter.

**Language:** the game follows the console language.

**Controls:**

| Input | Action |
|---|---|
| Touch screen | Works as on a phone, at any time |
| Left stick or D-pad | Move the on-screen cursor |
| A | Click |
| Right stick | Scroll (collection, lists) |
| B | Back |
| + | Pause |
| − | Phone |
| L / Y / R | Slow / normal / fast speed |
| X | Dude juice |
| ZL / ZR | Health potion / spores |
| Left / right stick click | Lightning / meteor |
| HOME, or + and − together | Quit |

**Saves** are stored in `sdmc:/switch/hmd/files/Game/`, with a backup copy in `files/Backup/Game/`. Copy the `files` folder before you delete the `hmd` folder, or to move your progress to another console.

**Diagnostics:** the log is `sdmc:/switch/hmd/boot.log`. It is written at startup and when the game closes. Nothing is written to it during play. Keep it when you report a problem.

**Options:** create an empty file with one of these names in `sdmc:/switch/hmd/` to change a behaviour.

| File | Effect |
|---|---|
| `no-preload` | Do not prepare the graphics at startup (shorter loading, stutters in the first round) |
| `mesa-astc` | Let the graphics driver decode textures itself, on one core (slower) |
| `sync-saves` | Write saves directly instead of in the background |
| `no-gpu-boost` | Keep the GPU and memory clocks at their defaults |
| `no-overclock` | Keep the CPU at its default clock (the game gets slower) |
| `no-gamepad` | Controller off, touch screen only |
| `safe-mode` | Touch screen only, every optional feature off (troubleshooting) |
| `profile` | Performance profiler, results written to `boot.log` |

**Clocks:** while the game runs, the port sets the CPU to 1785 MHz, the memory to 1600 MHz and the GPU to the highest clock of the current mode (768 MHz docked, 460.8 MHz handheld). It restores the previous clocks when the game closes. A sys-clk profile can override these values.

macOS users: copy the files with `cp -X`, or delete the `._*` files from the card, so that macOS metadata does not end up on the SD card.

## Performance work

The game's logic runs on a single thread, so the CPU sets the frame rate. What the port does about it:

- **Graphics preloading.** The runner creates a texture page the first time something on it is drawn. The port creates every page at startup, behind the progress bar.
- **Texture decoding on three cores.** The pages are ASTC-compressed, and the Switch's Mesa driver decodes them on the CPU, on one core (about 0.8 s per 4096 × 4096 page). The port decodes them itself on three cores (about 0.25 s per page), with the same result.
- **Background saves.** The game writes its saves several times per round. The writes go to memory first, then a thread on another core writes them to the SD card.
- **Threads spread over the three cores**, with the game thread alone on core 0.
- **Clock boost** of the CPU, GPU and memory (see above).

Profiling shows that most of the remaining load is the game's own code, mostly its user interface. The port cannot change that code.

## Building from source

You need devkitPro with devkitA64 and libnx. The Mesa, EGL and libdrm_nouveau libraries the port links against are in `projet/vendor/`.

```bash
export DEVKITPRO=/opt/devkitpro
cd projet && make
```

The output is `projet/hmd.nro`.

## Working on the project

The documentation in `docs/` is in French:

- [docs/DEMARCHE.md](docs/DEMARCHE.md): how the port works and the methods it uses.
- [docs/REPRISE.md](docs/REPRISE.md): technical status and the history of every version, with the console test results.
- [docs/README-fr.md](docs/README-fr.md): the original French README.

| Path | Contents |
|---|---|
| `projet/source/` | Android ELF loader, bionic libc layer, threads, files, JNI and the runner's Java side, GameMaker runner host (`gm_*.c`), audio, input, GL helpers (ASTC decoding, cursor, loading bar), diagnostics |
| `projet/tools/` | Binding map generator (`make_bindings.py`), JNI generator (`make_jni.py`), profile resolver (`prof_resolve.py`) |
| `projet/vendor/switch/` | Mesa libraries (EGL, glapi, Nouveau DRM) and headers used at link time |
| `projet/icon.jpg` | 256 × 256 NRO icon |
| `validation/` | Host tests and SD card preparation scripts |

## Legal

How Many Dudes and its assets belong to their respective owners. This project is not affiliated with them. It distributes no game code or data: every user must provide their own legally obtained copy of the game. The only game artwork in this repository is the NRO icon. The Play protection module (`libpairipcore.so`) is neither loaded nor bypassed, and the game's licence check is not faked.
