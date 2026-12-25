# Settings

Hadron has no settings window. Its settings are environment variables, which you give a game in
one of two ways:

- as the game's **launch options** in Steam, written as plain `NAME=value` words
  ([how](./steam-games#launch-options)), or
- in a **games.conf** file, which keeps them for a game or a program (below).

Hadron starts Wine with a clean environment, so a variable reaches the game only if Hadron passes
it on. The settings on this page are the ones it does.

## Per-game settings: games.conf

Settings you want to keep for a game, without typing them into Steam, go in your own games.conf:

```
~/Library/Application Support/Hadron/games.conf
```

Create the file if it does not exist. Each line names a game by its Steam **app ID**, then lists
settings:

```
# <app id> NAME=value ...
400 HADRON_VSYNC=on
1167630 VKD3D_SWAPCHAIN_MIN_LATENCY_FRAMES=1 MTL_HUD_ENABLED=1
```

The app ID is the number in the game's Steam store address: `store.steampowered.com/app/400` is
Portal. It is also the name of the game's folder in `steamapps/compatdata`.

A **program that is not on Steam** has no app ID, so its line starts with `exe:` and its file
name:

```
exe:setup.exe HADRON_LOG=1
exe:My Game.exe HADRON_VSYNC=off
```

The name may hold spaces; it ends at `.exe`. Case does not matter, as on Windows. A line applies to
that file wherever it is installed, and to programs it starts.

How settings are combined:

1. A game's Steam launch options win.
2. Then your games.conf.
3. Then the games.conf that ships with Hadron, for Hadron's own defaults for a game, as Proton's
   app defaults are. It has no entries at the moment.

A setting is only taken while it is not already set, so the first place that sets it wins.
Everything after a `#` on a line is a comment. A games.conf only sets variables; nothing in it is
run as a command.

## Settings worth knowing

### Display and frame pacing

| Setting | What it does |
|---|---|
| `HADRON_VSYNC=game` / `on` / `off` | Whether frames wait for a display refresh. `game`, the default, follows the game's own vsync choice, as a Windows driver does; `on` and `off` override it, for games without a vsync setting. Direct3D 9, 10 and 11 games. Vsync on never tears and adds some input latency, as on Windows. |
| `MTL_HUD_ENABLED=1` | Shows Apple's Metal performance overlay (the **Metal HUD** switch on the [Compatibility page](./steam-games#the-compatibility-page)). |
| `DXMT_METALFX_SPATIAL_SWAPCHAIN=1` with `DXMT_CONFIG=d3d11.metalSpatialUpscaleFactor=2.0` | MetalFX upscaling for Direct3D 10 and 11 games, by the factor given. The Compatibility page's **MetalFX Upscaling** menu writes both. See [Performance and display](./performance#metalfx-upscaling). |
| `VKD3D_SWAPCHAIN_MIN_LATENCY_FRAMES=1` | Direct3D 12 only. Hadron lets a D3D12 game that waits for each frame run one frame ahead (the default is `2`), which keeps the GPU busy: Teardown went from 16 to about 60 fps. A game that already reaches the display's refresh rate gets back one frame of latency with `1`. |

### Input

| Setting | What it does |
|---|---|
| `HADRON_PRECISE_SCROLLING=1` | Sends a trackpad's scrolling in fractions of a wheel notch, as a precision touchpad does on Windows, so that a program that handles them scrolls smoothly. By default a trackpad's movement is added up into whole notches, which is what games count, and a notch is sent once a notch's worth of movement has built up, as Windows does for a program that asks for whole notches: with fractions, a game that reads each wheel message on its own does nothing for a slow swipe and jumps for a fast one. A mouse wheel sends one notch per click either way. |

### Logs

| Setting | What it does |
|---|---|
| `HADRON_LOG=1` | Writes Wine's log (errors and the libraries loaded) to `~/Library/Logs/Hadron`. Every Steam launch and every program opened from Hadron's window already does this; it matters for `hadron run`, which otherwise keeps the output in the terminal. |
| `HADRON_LOG_MAX_MB=64` | Past this size (64 MB by default) a log keeps its start and its end and drops the middle. |

### Memory watchdog

While a game runs, Hadron's watchdog logs its memory use once a second and protects the Mac
([what it does](./troubleshooting#memory-warnings-and-stopped-games)). These make it stricter:

| Setting | What it does |
|---|---|
| `HADRON_MEM_LIMIT_GB=<n>` | Stop the game when its memory footprint passes *n* GB. |
| `HADRON_SWAP_LIMIT_MB=<n>` | Stop the game when swap has grown by more than *n* MB since it started. |
| `HADRON_DISK_MIN_GB=<n>` | Stop the game when free disk space falls below *n* GB (1 GB by default). |
| `HADRON_WATCHDOG=0` | Turns the watchdog off. Not recommended: a runaway game can then fill memory until the Mac stalls. |

Values are whole numbers. An invalid value stops the game from starting, so that it never runs
unguarded by mistake.

`HADRON_GPU_TRIPWIRE=1` is for testing Hadron's graphics drivers. The game does not start after the
GPU has restarted in the last 10 minutes, and the first GPU restart while it runs stops it, as
Steam's Stop would, and keeps further tests from starting until it is cleared at a terminal with
`~/Library/Application\ Support/Hadron/runtime/scripts/gpu-tripwire clear` (`scripts/gpu-tripwire
clear` in a checkout). A GPU that keeps restarting can freeze the whole Mac. Its log is the game's `.gpu.log` in
`~/Library/Logs/Hadron`.

### Speed

| Setting | What it does |
|---|---|
| `HADRON_MSYNC=0` | Turns off msync, which is on by default. msync lets a game's threads signal and wait for each other without asking Wine's server each time, as Proton does on Linux with ntsync; games whose threads hand work to each other many times a frame (most Unity games) use less CPU. It applies when the game's Wine starts: quit the game and wait a few seconds before starting it with or without the setting. For checking whether msync is behind a problem: if a game runs better with it off, tell us which game. |

### Compatibility

| Setting | What it does |
|---|---|
| `HADRON_LARGE_ADDRESS_AWARE=0` | 32-bit games get the full 4 GB address space by default, as under Proton. This limits the ones not marked large address aware to 2 GB, as on Windows. |
| `HADRON_D3D9=wined3d` | Runs Direct3D 9 through Wine's own implementation (on OpenGL) instead of mtld3d. Meant for comparing the two when a D3D9 game draws wrongly. |

### The x86 translator (FEX)

FEX reads its options from `FEX_` variables, and Hadron passes all of them on. Some that help when
a game misbehaves:

| Setting | What it does |
|---|---|
| `HADRON_HARDWARE_TSO=0` | Turns off the Mac's x86 memory ordering mode for the game's threads, so the translator orders memory accesses in software instead, which is slower. It is on by default; the two modes keep separate caches of translated code. For checking whether the mode is behind a problem. |
| `FEX_DISKCACHE=0` | Turns off FEX's cache of translated code. The cache is on by default and kept in the game's prefix, up to 4 GiB per cache file, so later starts translate less. Turning it off rules the cache out. |
| `FEX_X87REDUCEDPRECISION=0` | Computes x87 floating point, which 32-bit programs use, at its full 80 bits. Hadron sets it to `1`, double precision, which is what a 32-bit program gets on Windows unless it asks for more, and many times faster; sine, cosine and similar functions can then differ from Windows in the last digits, and converting an out-of-range number to an integer gives a different result. For a 32-bit game whose physics or numbers come out wrong. |
| `FEX_SMCCHECKS=full` | Checks code for changes before every run, for programs that rewrite their own code. Slow. The default is `mtrack`. |

### Shader caches

| Setting | What it does |
|---|---|
| `MESA_SHADER_CACHE_MAX_SIZE=<size>` | The most the graphics driver's cache of compiled shaders may take for one game, as `512M` or `8G`; 8G by default. Past it, the oldest shaders are dropped and compile again when next used. |
| `MESA_SHADER_CACHE_DISABLE=1` | Turns the driver's shader cache off, so every start compiles every shader. Rules the cache out. |

## Settings that are not variables

**Retina mode** and the **scaling** (192 DPI, 200%, by default on a Retina display) are settings in each prefix's
Windows registry, not environment variables, so they cannot go in launch options or games.conf. See
[Performance and display](./performance#retina-mode).

## For developers

`scripts/play` in the repository documents every variable the launch scripts read, including the
ones meant for testing Hadron itself. [AGENTS.md](https://github.com/Broyojo/hadron/blob/main/AGENTS.md)
explains how they are used when debugging.
