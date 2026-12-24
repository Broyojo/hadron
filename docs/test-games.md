# Test games

Hadron is general-purpose: fixes go into shared layers (Wine, FEX, graphics, the Steam
bridge), never game-specific hacks. This set covers the main technology combinations so a fix
for one game is checked against the others. All are the **Windows** versions.

| Game | App ID | Arch | Graphics | Engine | Why |
|---|---|---|---|---|---|
| Portal | 400 | i386 | D3D9 | Source | 32-bit WoW64, D3D9, Steam bridge Seen once each, not reproduced since: an "Illegal termination of worker thread" assert on quit (threadtools.cpp:1667; a later quit was clean), and before the 4GB change an "Engine Error: failed to allocate minimum memory (48 MB)". |
| Five Nights at Freddy's | 319510 | i386 | D3D9 | Clickteam | simple D3D9 sanity check External displays stay on in fullscreen (Wine 0016). The office edges warp by design (the game's panorama effect, `perspective.mfx`), but mtld3d draws them differently from wined3d: a ~26-pixel black band at the right edge where wined3d draws image, and a smeared left edge in one capture. Likely the panorama pass's out-of-range samples (address mode or border colour); next step is logging its sampler states. Cosmetic. |
| Among Us | 945360 | x86_64 | D3D11 | Unity | most common indie setup |
| Bravely Default Flying Fairy HD Remaster | 2833580 | x86_64 | D3D11 | Unity 6 (IL2CPP) | Unity fullscreen focus and minimization; DXMT |
| Subnautica | 264710 | x86_64 | D3D11 | Unity | larger Unity game with a native Intel Mac version to compare against |
| Just Cause 3 | 225540 | x86_64 | D3D11 | Apex | heavy AAA, performance |
| SpaceEngine | 314650 | x86_64 | OpenGL | custom | OpenGL path |
| Half-Life | 70 | i386 | OpenGL | GoldSrc | old 32-bit OpenGL |
| Teardown | 1167630 | x86_64 | D3D12 | custom | D3D12 through vkd3d-proton on KosmicKrisp |
| Geometry Dash | 322170 | x86_64 | OpenGL | Cocos2d-x | OpenGL on Zink |
| Subnautica 2 | 1962700 | x86_64 | D3D12 | Unreal Engine 5 | shader model 6.6, Nanite: what most Unreal Engine 5 games need |
| Astroneer | 361420 | x86_64 | D3D11 | Unreal Engine 4 | first Unreal Engine 4 game; its launcher checks the Visual C++ runtime |
| Besiege | 346010 | x86_64 | D3D11 | Unity | tried by the first outside tester |
| 5D Chess With Multiverse Time Travel | 1349230 | x86_64 | OpenGL | custom | a second OpenGL game on Zink |
| Slay the Spire | 646570 | x86_64 | OpenGL | Java 8, LWJGL | a Java game: HotSpot generates and patches its own code |

Later: Vulkan titles.

Out of scope for now: games with kernel or EAC/BattlEye anti-cheat, and games that require
third-party launchers (EA app, Rockstar launcher).

## Running

```sh
toolchains/depotdownloader/DepotDownloader -app <id> -os windows -all-archs -qr -dir games/<name>
HADRON_LOG=1 scripts/play <id> games/<name>/<game>.exe [args]
```

Through Mac Steam (the normal way, with the Steam bridge): `scripts/build-steam-play.sh`, then
`scripts/steam-install` once, and install and play Windows games from the Steam library as usual.
Games with a Mac version need Properties -> Compatibility -> "Force the use of a specific Steam Play compatibility tool" ticked to get their Windows build (Hadron is then selected). Each launch
logs to `steamapps/compatdata/<appid>/hadron-run.log` and `build/logs/<appid>-*.log`.

Manual launches (`scripts/play`) have no Steam client serving them, so run them with
`HADRON_DISABLE_LSTEAMCLIENT=1`; that also keeps games from loading the Windows `steamclient.dll`.

## Status

| Game | Result | Notes |
|---|---|---|
| Portal | **Playable and smooth** at 3024x1964 (full Retina), long sessions, no crashes; Bink intro videos play, then the menu | mtld3d (the default; `HADRON_D3D9=wined3d` for Wine's own), Steam bridge off until Steam Play integration. Earlier stutter/crash (wined3d buffer copies), lag spikes (W^X flips) and the black/crashing intro (hidden Metal view, steamclient address-space leak) fixed; see docs/findings.md. Seen once each, not reproduced since: an "Illegal termination of worker thread" assert on quit (threadtools.cpp:1667; a later quit was clean), and before the 4GB change an "Engine Error: failed to allocate minimum memory (48 MB)". Open: the frame rate falls from 120 to about 80 while a failed portal shot's effect is alive ([findings #25](findings.md)). |
| Five Nights at Freddy's | **Runs**, menu renders and plays; fullscreen centered | mtld3d. Losing the focus in fullscreen minimises it to the Dock, and it comes back fullscreen from there, as on Windows (findings #95). Fullscreen sets a real 1280x800 display mode (Wine captures the display; Cmd-Tab leaves it). The earlier offset/cropped fullscreen image (a mode set before the app was active wasn't reported, so the window was sized for the old desktop) is fixed by Wine 0013; see docs/findings.md #15. External displays stay on in fullscreen (Wine 0016). The office edges warp by design (the game's panorama effect, `perspective.mfx`), but mtld3d draws them differently from wined3d: a ~26-pixel black band at the right edge where wined3d draws image, and a smeared left edge in one capture. Likely the panorama pass's out-of-range samples (address mode or border colour); next step is logging its sampler states. Cosmetic. |
| Ultimate Custom Night | **Runs well**: 60 fps (the game's fixed rate) on the menu, nights mostly 60 | 32-bit D3D9 (Clickteam), mtld3d. Fixed: quarter-size frame (Wine 0014), crash on GO (4GB address space, Wine 0015), 12 -> 60 fps (mtld3d 0001 system-memory draws, `DebugSetMute` exported, upstream since 0.15). Some 20-33 ms stretches in nights still to look at. See docs/findings.md #16-#19. |
| Among Us | **Runs**, menu and local lobby render and play smoothly | 64-bit Unity (IL2CPP), D3D11 through DXMT on the first try; ~1.5 GB. Its vsync setting works (DXMT 0001). Installed and launched from Mac Steam through Hadron's Steam Play integration, online sign-in works (docs/findings.md #21). |
| Bravely Default Flying Fairy HD Remaster | **Runs** | Unity 6, D3D11 through DXMT. M5, 32 GB, macOS 27.0.1, 2026-10-11: fullscreen focus switching reaches the Dock and restores with the window-ordering fix ([findings #30](findings.md)). The animation sometimes skips. Open: changing fullscreen resolution can leave the window inaccessible after completed minimization; that case is not established as fixed. Steam launch/focus regression checks passed in two owner-led runs on 2026-10-12 (M5, macOS 27.0.1; [findings #35](findings.md#game-launch-activation-and-inactive-fullscreen-ordering-35)). |
| Subnautica | **Runs well** | Played by hand from Mac Steam on 2026-10-03: smoother than the game's own Intel macOS version under Rosetta. Not profiled yet. Steam launch/focus regression checks passed in two owner-led runs on 2026-10-12 (M5, macOS 27.0.1; [findings #35](findings.md#game-launch-activation-and-inactive-fullscreen-ordering-35)). |
| Portal 2 | **Plays fully** from Mac Steam through Hadron | D3D9 (Source), mtld3d. With an external display, games open on the main (menu-bar) display, and moving a running game between displays is unreliable. Steam launch/focus regression checks passed in two owner-led runs on 2026-10-12 (M5, macOS 27.0.1; [findings #35](findings.md#game-launch-activation-and-inactive-fullscreen-ordering-35)). |
| Teardown | **Runs** | D3D12 through vkd3d-proton on KosmicKrisp, at feature level 12_0 with no overrides (docs/findings.md #22). The first launch after a driver change is slow while pipelines compile. About 60 fps in a level on an M2 Pro (render scale 100%, quality Low) since the game runs one frame ahead (findings #33); 16 fps before, with the GPU at its lowest clock.  On a Sidecar iPad it aborted when it switched to the iPad's 1025×768 mode until Wine 0045 (findings #54). |
| Geometry Dash | **Runs** | OpenGL on Zink since 2026-10-04 (Apple's OpenGL before that); played on Zink that day and found good. Signing in to a Geometry Dash account crashed on 2026-09-30; on 2026-10-02 signing in and relaunching both work, cause not identified. With Geode 5.11.2 on GD 2.209 about one launch in four or five hangs or crashes at startup, on 0.3.1 too; without Geode it starts (findings #53). |
| Subnautica 2 | **Does not load yet** | Unreal Engine 5 requires its SM6 tier: shader model 6.6 and 64-bit atomics on typed resources. Fixed on the way (docs/findings.md #23): the Visual C++ runtime check (Wine 0019), SSE4.2 reported to x86 code (Wine 0020), D3D12 through vkd3d-proton for every game, and the Vulkan features vkd3d-proton needs to report shader model 6.6 (Mesa 0020-0023).  On 2026-10-04 (Mesa patches through 0083 as numbered then) a launch sat in loading while Metal's compiler died on the game's largest compute kernels, 8-13 MB of generated MSL each: 14 pipelines failed in 25 minutes. The failing shaders are saved by the driver. On 2026-12-05 on the mini (macOS 27.2.1) those shaders compile, and the game reaches its loading screen and its lobby map, but some pipelines take minutes and Unreal stops itself when its game thread waits over 120 s ("Application Hang Detected"). A dual-source blend shader also failed NIR validation and crashed it (fixed, Mesa 0081). docs/findings.md #97. It has never reached gameplay. |
| Astroneer | **Runs well** | On the first outside tester's Mac (M5 Max), 2026-10-05, after the Visual C++ runtime fix (docs/findings.md #26). Before it, Unreal's launcher started the prerequisite installer, which hung in its .NET Framework step. |
| Besiege | **Runs** | Same tester, a few minutes, DXMT, clean log. Wine's file-browser windows appear: the game calls ShellExecute three times and each starts one. Threads time out on Wine's loader lock when it quits. |
| Kerbal Space Program | **Reaches the Space Center** with Wine 0055 (0080 in the test build) | 1.12.5, 64-bit Unity 2019 with Mono, D3D11 through DXMT, on the mini, 2026-12-14. Without 0055 a new game stopped at "Loading..." on most launches, the log full of `IndexOutOfRangeException` in `MapSO.GreyFloat`: an exception during loading left the main thread's x87 control word at 0, and Mono's `Math.Sqrt` (FSQRT) ran at single precision (docs/findings.md #121). |
| 5D Chess With Multiverse Time Travel | **Runs** | Same tester, six minutes on Zink, clean log. |
| Slay the Spire | **Does not start** | "A Java Exception has occurred" from its launcher; the exception itself has not been captured. A stock Java 8 misbehaves under FEX once its compilers run (docs/findings.md #27), which may be the same thing. |
| Half-Life | **Runs** | OpenGL on Zink, played for a few minutes on 2026-10-06. The intro video was black until OpenGL windows were made opaque (findings #32); it plays since 2026-10-11. It is a little laggy at times, not investigated; every start logs two `CreateSwapchainKHR failed with VK_ERROR_FORMAT_NOT_SUPPORTED` from Zink, for SDL's two probe windows on a 5/6/5 format (findings #148), harmless; and 7,709 `GL_INVALID_ENUM in glTexEnv(param=GL_ALPHA)`. Windowed at the screen's size (1920x1080 on a 1920x1080 screen) it was black until Wine 0093 (findings #148). |
| Unvanquished (not on Steam) | **Reaches the menu**, windowed and fullscreen | Version 0.56.2, OpenGL on Zink, started as `hadron run daemon.exe` would start it (`scripts/program-run`). M2 Pro, 2026-10-24: with `-set r_fullscreen 0` and with `1`, the game's own `screenshotPNG` 40 s in shows the main menu, and it quits on `quit`. Started from the runtime's `wine` directly (issue #112) it got Apple's OpenGL 4.1 and drew a black frame when windowed; since Wine 0043 that `wine` picks Zink too and shows the menu (findings #51). Open: WASD do not move the player while the arrow keys do (issue #111). |
| Battle.net and Warcraft II: Remastered (not on Steam) | **Not tested here** (reported, issue #232) | 32-bit CEF launcher and game. The launcher's renderers stopped on V8's protection check until Wine 0064 (findings #87); its web content still needs `--disable-gpu --in-process-gpu` (a GPU process cannot present into the browser's window). The game failed in `ClientSdk.dll` with an execute fault until Wine 0081 (findings #134); the reporter's experiment of the same kind made it play. Needs a Battle.net account. |
