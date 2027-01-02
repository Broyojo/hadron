# Findings

Root causes found while bringing up Hadron, and what fixed them. Most affect every game.

| # | Symptom | Root cause | Fix |
|---|---|---|---|
| 1 | Wine loader SIGKILLed at exec | arm64 macOS requires a 4GB `__PAGEZERO` | Wine patch 0001; upstream since 11.23 (an 8 GB one, #81) |
| 2 | No memory below 4GB (`KUSER_SHARED_DATA`, 32-bit apps) | Native arm64 processes can't map low memory | `cross-architecture-support` entitlement; the loader claims the soft pagezero (Wine 0008; upstream since 11.23, #81) |
| 3 | RWX mappings fail | Apple silicon W^X | Flip exec+write pages RW/RX on fault (Wine 0002, 0006; upstream since 11.23, #81) |
| 4 | Random crashes after context switches | Darwin zeroes x18 (the TEB register) | `os_set_custom_x18_abi_enabled` per thread (Wine 0004); upstream since 11.23 switches it at each entry to and exit from PE code (#81) |
| 5 | Child processes fail with EFAULT | Thread stacks in the top page of the address space; XNU `copyinstr` checks the full maximum length | Keep allocations 16MB below the top (Wine 0005) |
| 6 | Steam updater thread dies; JIT overflows undetected | 4K guard pages share 16K host pages and end up writable | 64K guard regions in FEX (FEX 0002, 0003) |
| 7 | D3D11 has no Metal view | Upstream winemac lacks the interface DXMT expects | Export `macdrv_functions` (Wine 0007) |
| 8 | New prefixes can't run 32-bit programs | wineboot's 32-bit step runs before FEX is registered | Install FEX as `xtajit.dll`/`xtajit64.dll`, Wine's default emulator names |
| 9 | Portal stutters, then crashes out of memory | Wine's WoW64 OpenGL shadow-copies every mapped buffer into 32-bit memory (profiled: ~50% of wined3d's render thread in `memmove`) | D3D9 via mtld3d (Metal) |
| 10 | Portal freezes on mtld3d | mtld3d's crash reporter calls `dladdr()` on every SIGSEGV; under FEX faults are routine | `MTLD3D_NO_CRASH_HANDLER=1` |
| 11 | Portal unplayably slow with hardware TSO | TSO applies to all code on the thread, including native graphics drivers | Opt-in at first; the slowness was software-ordered cache blocks (#128), and with a cache per mode TSO is on by default (#145) |
| 12 | Steam bridge hangs ("Timed out waiting for game mapping") | Mac Steam only serves games it launched | Needs Steam Play integration |
| 13 | Portal black screen on mtld3d without `-novid`, later a crash | (a) A GDI paint of the game window before the intro hides the client view that mtld3d/DXMT present into, for good; (b) with the Steam bridge off, every retry of `SteamAPI_Init` loads and unloads Windows `steamclient.dll`, leaking a 32 MB reservation, and Source retries every frame during the intro | Keep external Metal views visible (Wine 0012); `scripts/play` disables Windows `steamclient.dll` when the bridge is off |
| 14 | Portal lag spike every few seconds | W^X flips on FEX's JIT code (two faults and two `mprotect`s per write/run alternation on a 16K page), triggered in bulk whenever FEX loads or links lots of code | MAP_JIT code buffers that FEX toggles itself (Wine 0011, FEX 0005) |
| 15 | FNaF fullscreen image shifted down/right and cropped | A display mode set while the app is still inactive (a game launched from a terminal) is deferred to activation, but win32u re-reads the old mode and monitor rect right after the call succeeds, so the fullscreen window is sized for the old desktop while the back buffer has the new size | Report the pending mode at once (Wine 0013) |

## Portal black screen and crash with the Bink intro (resolved, #13)

Two independent bugs, both hit only on the intro-video path.

**Black window.** mtld3d renders every frame and presents it (the F12 frame dump of the menu
is identical to a `-novid` run, occlusion-query counts included), yet the window shows black
from the first intro frame to the menu. Just before the intro, the game paints its window through
GDI once (full client rect, `(0,0)-(1280,720)`). winemac's window-surface flush then hides the
window's client view (`macdrv_surface_flush`: "the window may have been previously drawn with
client_surface ... hide the client_view"). GL and Vulkan show it again on every present through
`client_surface_present`; mtld3d and DXMT attach their Metal view through the `macdrv_functions`
table (Wine 0007) and present to the `CAMetalLayer` directly, so the view stays hidden. Evidence:
a temporary trace in that branch fired once, right after device creation, in the intro run and
never in a `-novid` run. Fix (Wine 0012): views created through `macdrv_functions` are counted
on their content view, and a flush leaves the client view alone while one exists. On Windows the
next `Present` covers the GDI paint anyway. This also covers DXMT (D3D11) windows.

**Crash.** With `HADRON_DISABLE_LSTEAMCLIENT=1` the game loads the Windows `steamclient.dll`,
which cannot reach a Steam client and is unloaded again. Each load leaves one 32 MB
`MEM_RESERVE`/`PAGE_NOACCESS` view reserved from code in Steam's `tier0_s.dll` (a temporary dump
of the address space at the first failure showed 110 such views and 120 MB free below 4 GB; the
guest return addresses were in `tier0_s.dll`). Source retries `SteamAPI_Init` every frame while
an intro video plays (every ~70 ms, the time a reload takes; after the menu it is every 5 s), so
the 4 GB of a large-address-aware 32-bit process is gone ~10 s into the intro. Then
`allocate_virtual_memory` fails ~1400 times for 32 MB, and the game crashes into Steam's crash
reporter. The earlier "execute fault at 4420D0F6" is plausibly the same thing: that address lies
in one of these leaked reservations (not verified). Fix: when the bridge is off, `scripts/play`
sets `steamclient,steamclient64=d`, so `SteamAPI_Init` fails at once ("Failed to load module")
and the game runs without Steam. That also ends the steamclient reload every 5 s that #14
describes.

Testing note: mtld3d skips presents while the window is fully occluded, so `scripts/shot` of a
covered game window shows a stale or black frame. Raise the window first (System Events: set the
process frontmost and `AXRaise` its window).

## Portal lag spikes (resolved, #14)

Profile: every few seconds a burst of 100-400 samples/s in `_sigtramp` → `segv_handler` →
`virtual_handle_fault` → `mprotect` on FEX JIT pages; quiet in between.

Trigger (`+timestamp,+loaddll`/`+virtual` traces): with no Steam to talk to (lsteamclient disabled),
the game's main thread loads the 21 MB Windows `steamclient.dll`, fails, and unloads it every 5 s,
for about 10 minutes. The unmap invalidates FEX's code for that range, so each reload runs its
init code again: FEX copies thousands of blocks back in from its disk cache (`LoadCachedCode`)
and relinks them (`ExitFunctionLink`). Each write followed by execution on the same 16K page
costs two faults and two `mprotect`s with TLB shootdowns: ~40k flips per reload. It also refills
the code buffer (~5 MB per reload), so after it has grown to 128 MB (in the first minute) FEX
clears its code cache every ~2 minutes. The spikes stop when the retries do. Code buffer growth
itself (16 → 128 MB in the first minute) is not the periodic trigger.

Fix: FEX's code buffers are MAP_JIT memory (per-thread W^X). FEX asks Wine for it with a
Wine-specific allocation attribute, `MEM_EXTENDED_PARAMETER_WINE_UNIX_JIT`, and switches the
thread to write mode (`pthread_jit_write_protect_np` via its unixlib) around every code write:
compile copy, disk-cache load, linking, delinking, backpatching. Wine places the MAP_JIT mapping
with an address hint into the view's range (no `MAP_FIXED` with `MAP_JIT`), never `mprotect`s it
(that fails on MAP_JIT memory), replaces pages that stop being exec+write with ordinary mappings,
and reports a fault in MAP_JIT memory loudly (`wine: write fault at ... in MAP_JIT memory`) rather
than flipping, since a toggle made in the signal handler is undone on sigreturn. Other exec+write
memory (x86 guest RWX pages, the dispatcher) keeps page flipping.

| | Fault-handler samples per second (15 × 1 s `sample`) | Main-thread stall per `steamclient.dll` reload |
|---|---|---|
| Before | bursts of 38-427 `_sigtramp` samples in 7 of 15 seconds, 0-4 in the rest | ~250 ms |
| After | 0 in all 15 seconds (0-3 `_sigtramp` from ordinary signals) | ~52 ms (steamclient's own init) |

Trade-offs: a write window costs two unix calls (~0.1-0.2 us each), paid per compile, cache load,
link or invalidation batch rather than per fault. A code write that misses a window is a crash,
so every write to a code buffer must be inside one. Left: the remaining ~50 ms stall per retry
disappears with working Steam; FEX never reclaims space from invalidated blocks, so code that is
repeatedly unmapped and reloaded still fills the buffer and forces full cache clears.

## FNaF fullscreen offset (resolved, #15)

Symptom: fullscreen FNaF showed its menu shifted down/right with black bands at the top and
left, cropped at the right and bottom. The Metal view/client-surface frame was not the cause:
traces (`trace+macdrv,trace+system,trace+display`) show the view covering the window throughout.

What happens: FNaF asks for a 1280x800 fullscreen back buffer. mtld3d calls
`ChangeDisplaySettings(1280x800, CDS_FULLSCREEN)`, which succeeds, then sizes the window to the
monitor rect. But the Wine app is not active yet (it was launched from a terminal, and activation
is asynchronous), and in that case winemac's `-[WineApplicationController setMode:forDisplay:]`
only records the mode in `latentDisplayModes` and sets it on the next activation. win32u re-reads
the displays right after the call and gets the old mode back (`add_modes current 1512x982`,
monitor `(0,0)-(1512,982)`), so mtld3d sized the window to 1512x982 ("honoring the requested
1280x800 back buffer without a mode-set; the window covers the monitor (1512x982)"). The Clickteam
runtime then centered its 1280x720 frame child for a 1512x982 client, at `(116,131)`, and drew
at that offset into the 1280x800 back buffer, which present scaled to the window: the offset
seen on screen (136x161 pt = 116x131 scaled by 1512/1280 and 982/800) and the crop. When the app
was activated a moment later the display really switched to 1280x800, but nothing resized the
window again.

Fix (Wine 0013): while a mode is pending, winemac reports it as the display's current mode and
sizes the monitor rect to it, as on Windows, where the mode is in effect when
`ChangeDisplaySettings` returns. `screen_covered_by_rect` also treats a window covering a screen
in its pending mode as fullscreen, so Cocoa does not push the 1280x800 window below the menu bar
before the mode is set. Activation then only carries out the change, and the window, back buffer
and display agree: FNaF's 1280x720 frame is centered with 40-pixel bands above and below, like
on Windows. Any game that changes the display mode at startup benefits, whatever its renderer.

Note: a real mode change captures the display (Wine's normal behavior): other apps are hidden
until the game quits or Cmd-Tab releases the display. Testing: `scripts/shot` skips windows
above the normal window level, and captured-display game windows are raised above it.

## Ultimate Custom Night drawn in the top-left quarter (resolved, #16)

The menu filled only the top-left quarter of its window on mtld3d. The back buffer was full size
(Reset to 1512x982) and the drawable follows the layer, but the Metal view stayed at 756x491 pt,
the window's size when the device was created; the game grows its window afterwards. Wine 0007
created the client surface behind the view with `macdrv_CreateClientSurface` and never registered
it with win32u, so `update_client_surfaces` never resized it on window moves (and it leaked).

Fix (Wine 0014): winemac takes the surface through `get_unused_client_surface` and
`use_window_client_surface`, as win32u's Vulkan surfaces do (both now exported to drivers), keeps
it in the window data and releases it on `DestroyWindow`. win32u then keeps the view in step with
the client area and disposes of it with the window; a later device on the same window presents
the kept surface again. DXMT gets the same fix. Known limit: a window that already has a GL or
Vulkan view keeps using that one. What remains of the cleanup below is the per-present
notification, which would retire 0012 and remove that limit.

## Ultimate Custom Night crash on GO (resolved, #17)

Pressing GO crashed in mtld3d (`LeaseCompletion::consume`, a null read) with 79 MB of address
space left. The exe is 32-bit and not large address aware, so it had 2 GB; mtld3d's staging and
retention alone reached several hundred MB. Wine 0015 adds `WINE_LARGE_ADDRESS_AWARE=1`, like
Proton's default `PROTON_FORCE_LARGE_ADDRESS_AWARE`, and `scripts/play` sets it
(`HADRON_LARGE_ADDRESS_AWARE=0` to opt out). mtld3d should still fail cleanly rather than crash.

## Ultimate Custom Night lag (resolved, #18)

The menu ran at 12 fps. Two causes, both general:

**System-memory vertex buffers (mtld3d 0001).** Clickteam's runtime keeps its sprites in one
384 KiB `D3DPOOL_SYSTEMMEM` vertex buffer and, for each of ~1000 sprites a frame, locks the whole
buffer (offset 0, size 0, `NOOVERWRITE`), writes one quad and draws it. mtld3d uploaded all
384 KiB at every Unlock (65 ms of an 83 ms frame, and the copies filled the retention cap). A
Windows runtime processes system-memory buffers in software: each draw copies the vertices it
names. mtld3d now records such draws as `Draw*PrimitiveUP` with only those vertices (and rebased
indices) copied into the frame scratch; the buffer is uploaded only if a draw reads it on the GPU.

Two earlier attempts at this failed and are worth remembering. Uploading each draw's range into
the device buffer made every upload overlap the range the previous indexed draw is assumed to
read (from its base vertex to the end of the buffer), so each one renamed the buffer with a
whole-buffer GPU copy: ~18 GB/s of copies, which starved unified memory and froze the whole Mac
(it had to be force-restarted). Passing the draw's vertex window to the encoder fixed that, but
each upload still cost a page-aligned staging allocation (16 KiB for ~100 bytes), and in a night
those filled the 32-bit address space (`page boxes 2416 MiB`) until mtld3d panicked. Watch
`vbib_gpu_copy_bytes_total` and the address-space warnings after any change to upload paths.

**D3DX's `DebugSetMute` lookup (mtld3d 0002; upstream since 0.15, #69).** The statically linked D3DX library looks up
`DebugSetMute` in `d3d9d.dll`/`d3d9.dll` before its calls and caches only a found pointer.
mtld3d didn't export it, so every D3DX call did `GetModuleHandle` twice, `LoadLibrary` and
`GetProcAddress`: ~40% of the game thread, found by mapping samples through FEX's block map
(`FEX_BLOCKJITNAMING=1 FEX_DISKCACHE=0`, then `tools/fexprof.py`). A lookup cache in Wine's
loader helped less than the export and was dropped (`build/logs/wine-loader-cache.diff`).

Result: the menu holds 60 fps, the game's own fixed rate (Clickteam titles run at the frame rate
their developer set, whatever the display), with no staging uploads or retention; nights mostly
hold 60 with some 20-33 ms stretches. Every Clickteam title and anything with static D3DX gains.

`scripts/play` now starts `scripts/watchdog`, which logs memory once a second to
`build/logs/*.mem.log` and stops the game on critical memory pressure, swap, a memory cap or low
disk, so a runaway can't take the Mac down again.

## Fullscreen blacked out other displays (resolved, #19)

A game that changes the display mode (FNaF, UCN) blacked out an external monitor: winemac
captured every display with `CGCaptureAllDisplays`. Windows changes one monitor's mode and leaves
the others alone. Wine 0016 captures only the display being changed and releases it when its
mode is restored. Using a window on the other screen still needs Cmd-Tab, much as clicking another
monitor minimizes an exclusive-fullscreen game on Windows.

## Screen tearing: vsync the way Windows does it (resolved, #20)

Every game could tear: mtld3d and DXMT both set Metal display sync off (`displaySyncEnabled =
false`) and treated a vsync request as a frame-rate throttle only. Both now follow Windows:

- A fullscreen device follows the game: D3D9's presentation interval, DXGI's sync interval.
  Vsync on waits for a display refresh and never tears; vsync off presents at once.
- A windowed device is composited by DWM on Windows, at a refresh, whatever it asks for, so it
  syncs here too. Source ignores its own vsync setting in a window for that reason. DXGI's one
  exception is honored: a windowed game that presents with sync interval 0 and
  `DXGI_PRESENT_ALLOW_TEARING` (Unity does, with vsync off) tears, as on Windows.
- `HADRON_VSYNC=game|on|off` (default `game`) overrides the game for titles without a vsync
  setting; `scripts/play` maps it to mtld3d's `present.vsync` and DXMT's `dxgi.vsync`.

Checked by eye: FNaF (asks for immediate, fullscreen) stops tearing with `HADRON_VSYNC=on`;
Portal's "Wait for vertical sync" re-paces the layer live in fullscreen; Among Us tears with its
vsync off and not with it on. Vsync adds some input latency, as on Windows; fewer queued
drawables while display sync is on would reduce it (next step).

## Steam Play in Mac Steam (prototype working, #21)

Hadron runs as a compatibility tool inside the macOS Steam client, like Proton on Linux:

- **Steam side: NotProton** (GPLv3, src/notproton, one patch in patches/notproton). A library loaded into
  `steam_osx` through Steam.app's LSEnvironment (`scripts/steam-install`) hooks `CCompatManager` and
  friends by string anchors plus byte patterns: Steam Play is force-enabled for every title, Windows-only
  games default to our tool, and Steam downloads their Windows depots. The tool is registered in
  `compatibilitytools.d/notproton` (its directory name must contain "proton" or Steam skips AutoCloud's
  Windows path mapping; it displays as "Hadron"). Steam build 1788652215: 17/17 signatures resolve, 8/8
  steamclient and 2/2 steamui hooks install.
- **Launch side: Hadron's own** `scripts/steam-run`, which the tool's `run` stub execs from
  ~/Library/Application Support/Hadron/runtime. Per game it creates `compatdata/<appid>/pfx` (with mtld3d,
  and with Mono/Gecko installs suppressed so wineboot doesn't wait on a hidden dialog), stages Valve's
  Windows client DLLs (fetched from Valve's CDN by `scripts/build-steam-play.sh`, never redistributed),
  runs installer helpers directly and the game through `scripts/play`, and turns Steam's Stop into
  `wineserver -k`.

Result: Among Us, Windows-only, shows Install/Play in the Mac library, installs its Windows depot, runs
its install script through the tool, launches, and signs in online (the manual-launch
`SteamworksAuthFail` is gone): launched by Steam, the lsteamclient bridge gets its game mapping.

Steam Cloud: Steam maps Cloud paths into `users/steamuser`, and still names XP-era folders ("Local
Settings/Application Data"). Steam launches run Wine as `USER=steamuser` (Wine names the profile after
$USER, as Proton's patch does), `steam-run` aliases the XP paths onto `AppData/Local`, `AppData/Roaming` and
`Documents` (merging anything Steam wrote there first), folds prefixes made under the Mac user's name into
`steamuser`, and makes the profile's Documents, Desktop and so on real folders inside the prefix, so each
game's profile stays there as under Proton. Wine links a shell folder to the Mac user's only when it
doesn't exist yet (shell32 `_SHGetUserProfilePath`), so real folders stay put: the layout runs once per
prefix (marker `.hadron-profile-v1`). A first version redid it on every launch, and Wine re-linked the
folders each time.

A black screen and slow launches while testing this turned out to be VS Code: its search followed the
prefixes' `dosdevices/z:` link to `/` and crawled the whole disk with 36 ripgrep processes (load average
113), which took every Wine start from 2 s to about 20 s. `.vscode/settings.json` now keeps search and
the file watcher out of prefix/, build/, dist/, src/, games/ and toolchains/, and off symlinks.

Bugs found on the way: a path with a space in `STEAM_DYLD_INSERT_LIBRARIES` split `play`'s `env` call;
the watchdog missed processes started through the symlinked runtime (lsof reports real paths).

## Vulkan on Metal: KosmicKrisp through Wine, D3D12 through vkd3d-proton (#22)

KosmicKrisp (Mesa main, `scripts/build-vulkan.sh mesa`) reports Vulkan 1.4 on the M2 Pro, and Wine's
winevulkan reaches it through Homebrew's Khronos loader with `VK_DRIVER_FILES` pointing at its ICD JSON:
an x86_64 program under FEX (`tools/vkprobe.c`) sees the GPU with 142 device extensions. With the
default MoltenVK the same program gets `VK_ERROR_INCOMPATIBLE_DRIVER` from `vkCreateInstance`.

vkd3d-proton 3.0.1 (`scripts/build-vulkan.sh vkd3d-proton`, x86_64 PE for now; llvm-mingw's libc++
needs `<new>` and `<exception>` force-included) first crashed in `vkGetPhysicalDeviceProperties2`.
That was Wine's generated thunk: `VkPhysicalDeviceLayeredApiVulkanPropertiesKHR` (maintenance7) holds
a `VkPhysicalDeviceProperties2`, and make_vulkan skipped its input conversion because the member is
returnedonly, so its pNext was uninitialized and the output conversion followed it. Wine patch 0017
converts extensible returnedonly members on input; upstream master has the same bug. MoltenVK
doesn't expose maintenance7, so nothing hit it before.

With that, `D3D12CreateDevice` (`tools/d3d12probe.c`) fails on vkd3d-proton's hard requirements that
KosmicKrisp doesn't meet yet:
- transform feedback (`VK_EXT_transform_feedback`, D3D stream output; Metal has none, so the driver has
  to emulate it, as Asahi's Honeykrisp does);
- single-texel alignment for texel buffer views (KosmicKrisp requires 16 bytes; D3D12 typed buffer
  views may start at any element, which a driver can support by folding the remainder into the shader's
  index, again as Honeykrisp does).

Everything else vkd3d-proton requires is there (Vulkan 1.3, 1M update-after-bind descriptors,
robustness2 with nullDescriptor, push descriptors, mutable descriptors, maintenance5/6, zero instance
divisors, samplerMirrorClampToEdge, shaderDrawParameters). Also missing, but not hard requirements:
geometry shaders (Mesa MR !44786 pending), sparse resources (caps D3D12 at feature level 11_1 without
an override), `VK_EXT_dynamic_rendering_unused_attachments`. vkd3d-proton also needs DXVK's dxgi.dll
for swapchains, which conflicts with DXMT's; DXGI will have to be picked per API.

Teardown through this stack (`HADRON_D3D12=vkd3d`, which installs vkd3d-proton and DXVK's dxgi.dll into
the prefix): with the missing-feature checks in vkd3d-proton and DXVK relaxed and feature level 12_0
forced, all as local diagnostics only, it creates its device and swapchain and renders sky, lighting,
water and HUD, but not the voxel world. On the way, KosmicKrisp asserted writing a sampled-image null
descriptor past the end of a mutable set: vkd3d-proton's null-descriptor template wrote the requested
null type into every mutable set, including sets whose type list can't hold it, and KosmicKrisp sizes
mutable descriptors by their list (16 bytes in the raw buffer set, 64 for a sampled image).
vkd3d-proton patch 0001 writes each set a null type it can hold. DXVK's dxgi skips the GPU unless it has
DXVK's D3D11 features (fillModeNonSolid, geometryShader), though vkd3d-proton only presents through it.

vkd3d-proton's own test suite (`tests/d3d12.exe`, built with `-Denable_tests=true`) runs on KosmicKrisp
through Wine and maps the remaining driver work. First findings: `SampleLevel` at LOD exactly 0.5/1.5
picks the lower mip (D3D rounds up; Vulkan allows either), one depth-compare sampling case is wrong, and
creating a pipeline statistics query pool asserted (KosmicKrisp supported only occlusion and timestamp
queries; D3D12 requires pipeline statistics; added in patch 0013, below).

Teardown's voxels are drawn GPU-driven: ExecuteIndirect with per-object root CBV, vertex and index
buffers. vkd3d-proton implements that with VK_EXT_device_generated_commands, which KosmicKrisp lacked,
so it dropped the per-draw state and the voxels vanished. Mesa patch 0001 adds the extension (behind
`MESA_KK_EXPERIMENTAL=dgc`, which `play` sets): at execute time a compute kernel (libkk `kk_dgc.cl`)
writes one copy of the root descriptor table per sequence with its push constants, sequence index and
vertex buffer bases patched in, and the draw or dispatch arguments (zeroed past the count buffer or
under failed predication); per-sequence index buffers are copied into the device heap by poly's unroll,
since Metal takes an index buffer only from the CPU; the CPU then encodes one indirect draw per sequence
with its own root bound. Preprocessing is a no-op because KosmicKrisp re-records command buffers on
resubmit, so the work has to happen at execute. vkd3d-proton patch 0002 stops requiring DGC support for
geometry/tessellation stages the device doesn't have. `tools/dgc-test/run.sh [2]` tests the three
signature shapes Teardown uses, natively against the driver. The bug that took longest: non-indexed
sequences were issued as indexed draws with whatever index buffer was bound (the draw path decides on
the index size), which drew Teardown's boxes with stale indices, as spikes and half faces.

With DGC, Teardown renders correctly on D3D12 (still with the diagnostics: relaxed transform-feedback and
texel-alignment checks, forced feature level 12_0). Remaining driver work for an honest device:
transform feedback, single-texel buffer alignment, sparse resources (feature level 12_0), pipeline
statistics queries, timestamp query pools above Metal's 4096-entry counter heaps, and geometry shaders.

D3D12 games launch from Steam like any other. DXGI isn't swapped per game any more: DXMT's dxgi.dll
(DXMT patch 0002) hands swapchain creation for devices that aren't its own, such as vkd3d-proton's
command queues, to DXVK's DXGI, which `play` installs in the prefix as dxgi_dxvk.dll. DXVK patch 0001
lets a DXGI-only DXVK build list the GPU without DXVK's D3D11 feature requirements, which don't apply to
a build that can't create D3D devices. `HADRON_D3D12=vkd3d` now only selects vkd3d-proton's d3d12.dll,
and `config/games.conf` sets it for Teardown. steam-run applies per-game settings from that file and
from the user's ~/Library/Application Support/Hadron/games.conf; launch options win over both.

Geometry shaders: Mesa patches 0004-0009 carried the then pending upstream KosmicKrisp geometry shader
merge request (!44786, by its author, one conflict resolved against DGC; merged since, and out of the
queue with #74), which implements them with
poly as compute passes before the draw. vkd3d-proton's geometry shader, layered rendering, topology
mismatch and PS layer tests pass (527 checks; test_primitive_id_read_tess_geom has one failure).
Patch 0004 lists the geometry stage for DGC: with geometryShader on, vkd3d-proton turns DGC off
unless every graphics stage is supported, which briefly made Teardown's voxels vanish again.

Vulkan CTS 1.4.6.2 (built in build/vk-gl-cts, run natively against KosmicKrisp): dEQP-VK.geometry.*
passes 181/181 supported. dEQP-VK.dgc.ext.* (execution sets aren't exposed, so most cases are NotSupported) had two KosmicKrisp
bugs with tessellation or a geometry shader:

- The geometry heap was reset at every render pass split, but DGC unrolls every sequence's indices into
  it before drawing; a later sequence's vertex shader outputs overwrote earlier-unrolled indices. The
  heap now lives for the whole draw command (Mesa patch 0006). Plain multi-draws that unroll had the same
  latent bug.
- Indirect tessellation dispatched its VS and TCS grids, written in threads, as threadgroup counts of 64,
  so surplus threads wrote other instances' vertex slots (an intermittent race) and past the allocation.
  They now use exact-thread dispatch (patch 0007); this affects all indirect tessellation draws.

dEQP-VK.dgc.ext, geometry and tessellation together: 1100 pass, 0 fail. Excluded: the DGC *_lib variants,
which build pipeline libraries on a device without VK_EXT_graphics_pipeline_library (a CTS bug; KK then
dereferences the missing input assembly state), and
dEQP-VK.tessellation.geometry_interaction.limits.output_required_max_geometry, which hangs the GPU on the
driver as it was before these changes too. Open.

Transform feedback (Mesa patch 0008, `MESA_KK_EXPERIMENTAL=xfb`, on by default in `scripts/play`) is
built on poly's geometry shader emulation, which already wrote transform feedback from the GS
rasterization pass; KosmicKrisp threw away the two helper shaders it needs. The pre-GS pass (one
thread per draw) clamps each stream's primitive count to the bound buffers and advances the offsets and
query counters; a GS whose output count varies also needs its count shader and a prefix sum over the
counts. A VS or TES that captures output gets a passthrough GS (poly's generator), inserted before
linking and dropped once the pipeline is built. Two linking details mattered: `nir_opt_varyings`
keeps an output for transform feedback only when the store intrinsic carries XFB info, which
KosmicKrisp's `nir_lower_io` never adds, so captured varyings that nothing else read were deleted; and
adjacency topologies can be set dynamically within a pipeline's topology class, so the passthrough is
built for the non-adjacency class and adjacency draws are unrolled first. Four streams, rasterization
stream select and the transform feedback stream query are exposed; vkCmdDrawIndirectByteCountEXT is
not yet. Vulkan CTS: transform_feedback.simple, fuzz and primitive_restart pass with no failures (the
rest need more than 4 streams or buffers, or transformFeedbackDraw), and vkd3d-proton's stream
output tests pass on an unmodified vkd3d-proton. With single-texel alignment and transform feedback,
D3D12CreateDevice no longer needs relaxed checks.

Sparse resources (Mesa patches 0009-0011, `MESA_KK_EXPERIMENTAL=sparse`, on in `scripts/play`) use
Metal 4's placement sparse resources: buffers and textures created without memory whose 64 KB pages
`MTL4CommandQueue updateBufferMappings`/`updateTextureMappings` map onto placement heaps, which is
vkQueueBindSparse almost one to one, and 64 KB is D3D12's tile size. Device memory heaps of 64 KB or
more are made sparse-compatible. Metal's 2D tile shapes match Vulkan's standard block shapes for every
format probed (BC included), so residencyStandard2DBlockShape is honest; 3D tiles are flat slices
(non-standard), so no sparseResidencyImage3D. Image binds map tile regions directly; opaque binds walk
a per-layer layout of each mip's tiles followed by Metal's per-slice mip tail. Shader residency maps to
MSL's sparse_sample/read/gather (a value plus a resident flag; NIR's extra residency-code component is
split off in nir_to_msl). Findings on the way, each checked with standalone Metal probes:
- textures with shader-write usage only get sparse tier 1, whose small mip levels and tails misreport
  residency or fault the GPU; KosmicKrisp adds shader-write for transfer destinations and atomic
  formats, so sparse images without Vulkan storage usage drop it (copies use blits), and sparse
  residency with storage usage is reported unsupported;
- a texel-buffer view of a sparse buffer works once its descriptor carries the sparse page size;
- mapping updates need a resource-state barrier before later work; a small command buffer after each
  sparse bind provides it (without it, reads saw pages after they were unmapped).
Two gaps took a residency map kept by the driver (patch 0018). MSL's texture_buffer has no sparse_read,
and Metal does not discard a shader write to an unmapped buffer page: the value reads back at that
address until the command buffer ends (`tools/metal-probes/strict-write.m`), where Vulkan's
residencyNonResidentStrict wants the write discarded. KosmicKrisp keeps one byte per 64 KB page of
every sparse-residency buffer in a device buffer, filled on the queue's timeline in the command buffer
that follows each sparse bind. A sparse fetch from a texel buffer reads its residency from the map
(the view's descriptor carries an index into a table of views, in bits its 16-byte-aligned offset
leaves free). A store to a storage buffer whose descriptor marks it sparse is skipped when its page is
unmapped, per component, so a vector straddling two pages writes only its bound part. A store through
a raw device address has no descriptor, so the address the driver hands out for a sparse-residency
buffer carries an index in bits 48-59; shaders strip it from every pointer access and look the buffer's
map up when a store's pointer has one (DGC strips it from the vertex and index buffer addresses in its
stream). A check on every store costs 65-100% in a tight store loop however it is written (branch or
select, `store-guard.m`), so shaders that store to buffers get two copies of their code and pick one
with a single read of "does a sparse-residency buffer exist on this device": programs with none run
the original code (`tools/storebench`: stores, pointer stores and pointer loads +0%, atomics +1%, a
load+store loop about +5% from the read itself). `tools/sparse-test` covers the cases the CTS does not
(a straddling store, a store through a device address).

vkd3d-proton's own sparse tests are stricter than the CTS here and still fail, the same before and
after these patches: test_update_tile_mappings, test_texture_feedback_instructions_sm51/dxil and
test_sparse_default_mapping end without a result, test_update_tile_mappings_remap_vmem/smem fail about
980 of 7,711 checks, and test_execute_indirect_state fails 3 of 267. test_buffer_feedback_instructions
(CheckAccessFullyMapped on buffers) passes now that texel buffers report residency. Open.

D3D12 feature level 12_0 needs tiled resources tier 2, which needs min/max sampler filtering. Metal
takes a sampler reductionMode on every GPU but only honours it from Apple family 10 (M5): on M2 Pro
(family 8) and M4 (family 9, tested on another Mac) every mode returns the weighted average, through
both the Metal 3 and Metal 4 paths, and MSL has no shader-side reduction. Patch 0012 emulates it below
family 10: the sampler descriptor carries the reduction and filter modes, and each filtered sample
branches on them; the emulated path reads the 2x2 (2x2x2 for 3D) footprint at texel centres, where
linear filtering returns texels exactly and the sampler's address modes still apply, at one or two
mip levels, and takes the per-channel min or max of the texels with non-zero weight. Cube maps work in
face coordinates, with footprints crossing an edge clamped onto the neighbouring face's edge texels.
Vulkan CTS: sparse_resources passes (3,367, 0 failures; the rest need 3D or multisampled sparse images
or device groups), the sampler reduction and texture filtering groups pass (7,499, 0 failures). vkd3d-proton now
reports feature level 12_0 (tiled resources tier 2, resource binding tier 3), and Teardown runs with
no overrides.

An automated review of these patches (Codex, on the pull requests) made 17 distinct claims; each was
checked against the code, the specification and a test before changing anything. Eight were wrong
(the code already did it, an earlier NIR pass had lowered the case away, or the specification allows
the behaviour: totals in the first multiview query, primitive restart not affecting primitive counts).
Nine were real: DGC draws of strips with primitive restart into a geometry shader joined the strips
(`tools/dgc-test` case 3; patch 0014); the min/max emulation ignored the sampler's LOD clamp for
explicit LODs, skipped nearest filtering with linear mip filtering and sparse sampling, stayed off when
the extension was enabled without the Vulkan 1.2 feature bit, and computed a LOD for every sample
before looking at the sampler's mode (`tools/minmax-test`; patch 0016); sparse image queries offered
multisampling (0017); a statistics pipeline that failed to build was silently skipped (0015); and the
two sparse gaps above (0018). Its review of that fix made three more claims, all real: an
out-of-range texel index read past the residency map, a store straddling two pages was checked only at
its start, and stores through device addresses were not guarded.

Pipeline statistics queries (patch 0013) are counted by KosmicKrisp itself: Metal exposes only the
timestamp counter set on Apple GPUs (checked on M2 Pro and M4; statistic counter heaps are refused).
Direct draws and dispatches are counted on the CPU; indirect, predicated and DGC draws are summed by
one parallel kernel per render pass, run when the pass ends so no pass is split; tessellation and
geometry counts come from the compute emulation, which already knows how many patches, points and
primitives it made (a GS with dynamic output runs its count pass while a query is active). Fragment
invocations use a copy of the fragment shader with one atomic per SIMD-group, compiled when a pipeline
is made and turned into a Metal pipeline the first time a query counts fragments; it keeps early depth
testing unless the shader discards or writes depth, stencil, sample mask or memory. Driver-internal
clears, blits and copies are not counted. Clipping primitives equal clipping invocations (Metal does
not report what its clipper outputs; the spec allows this). Vulkan CTS: query_pool.statistics_query
passes (17,686 tests, the rest need a compute-only queue or device-address commands). Measured on M2
Pro at 1080p: no difference without a query against the previous driver; with every statistic
counting, 32 layers of overdraw cost 3% more, 5,000 direct or indirect draws 3-13% more GPU time, but
a shader that discards loses early depth rejection while fragments are counted (32 layers: 12 ms to
48 ms), because Metal shades every fragment of a shader with memory side effects.

Teardown slows down as destruction piles up. Logged over six minutes of play: memory stayed flat
(about 1.1 GB for the process, 3.4 GB of GPU memory), while CPU went from about 35% to 140% of a core
and the GPU from 80% to 95% busy. A sample of the main thread was about 83% busy, almost all in
FEX-translated x86 code (Teardown and the x86 vkd3d-proton), with about 1.5% in KosmicKrisp and 3%
in Apple's driver. That is more work per frame (debris physics on the CPU, more objects to draw),
not a leak; the CPU side is FEX overhead, for the performance work (an ARM64EC vkd3d-proton, FEX
tuning), and the GPU side wants a look at KosmicKrisp's render pass splits and per-sequence DGC draws.

The watchdog now limits swap growth since the game started rather than swap in use: macOS gives swap
back slowly, and swap left over from earlier runs stopped Teardown at launch.

## Unreal Engine 5: Subnautica 2's start-up checks and shader model 6.6 (#23)

Subnautica 2 (Unreal Engine 5, x86-64) stopped at four checks in a row. Each had a general cause.

**Visual C++ runtime.** The launcher asked for the Visual C++ 2015-2022 redistributable although Wine
provides it. It reads the file version of `vcruntime140_1.dll`, and that DLL had no version resource:
Wine's makedep registers resources per enabled architecture, and modules built only as ARM64EC are
output for aarch64 (disabled) and linked as arm64ec, so their resource list was empty. Wine 0019 takes
the resources of the architecture the module is linked for.

**SSE4.2.** FEX reads the host's ARM ID registers from the registry, where Wine publishes them from
the SMBIOS processor information. On macOS Wine's reader was a stub, so FEX assumed a baseline
ARMv8.0 CPU and hid SSE4.2, PCLMULQDQ, AES and SHA from x86 code (and skipped the faster code it has
for LSE atomics, RCPC and FlagM). macOS traps reads of the ID registers from user space, so Wine 0020
builds them from the `hw.optional.arm` features the kernel reports. Fields with no reported feature
stay zero.

**D3D12 adapter.** Wine's own d3d12 asks the DXGI adapter for a Wine-private interface, and DXGI is
DXMT's: `D3D12CreateDevice` failed with `E_NOINTERFACE` for every game not listed in `games.conf`.
vkd3d-proton is now the D3D12 path for all games (`HADRON_D3D12=wine` selects Wine's).

**Shader model.** Unreal requires its SM6 tier: shader model 6.6, resource binding tier 3, wave
operations and 64-bit atomics on typed resources. vkd3d-proton reported 6.0 on KosmicKrisp and no
64-bit atomics, because the driver lacked four Vulkan features. Metal offers none of them directly;
`tools/metal-probes` has the measurements behind each implementation.

- *Compute shader derivatives* (Mesa 0020). Metal takes no derivatives in compute kernels, and
  implicit sampling there uses LOD 0. But threads 4n..4n+3 of a threadgroup form a quad for every
  local size tried, which is Vulkan's linear derivative group. Derivatives become differences of
  `quad_broadcast` values, implicit sampling passes them as gradients, and LOD queries are computed
  from them with the sampler's clamp and mip filter. Quad groups shuffle the local invocation ids.
- *Denormal modes for 32-bit floats* (Mesa 0021). Apple GPUs flush 32-bit denormals to zero as
  operands and as results, in every math mode; 16-bit denormals are kept. Flush-to-zero is therefore
  native, except for operations that only move bits (min, max, negate, abs), which get an explicit
  flush. Preserve is emulated for shaders that ask for it: each operation keeps the native result
  when no operand or result is denormal, and otherwise computes it in integers with correct
  rounding. vkd3d-proton only requests preserve when a DXIL shader does (`-denorm preserve`), so
  ordinary shaders are unaffected. `tools/denorm-test` compares 24 operations on 65,536 inputs bit
  for bit with the CPU.
- *64-bit atomics* on buffers, shared memory and images (Mesa 0022, 0023). Metal has 64-bit atomic
  `min` and `max` only, without a result, on buffers and on RG32Uint textures. Those stay native,
  which is what Nanite's visibility buffer uses. Every other operation is a read-modify-write under
  a lock from a device table of 4,096 32-bit atomics. What had to be found out
  (`tools/metal-probes/atomic64-lock.m`):
  - A plain spin lock deadlocks. The threads of a SIMD group run in lockstep, so the one that takes
    the lock is held until the others stop spinning, and they are waiting for it. The lock is a state
    machine instead: a lane that gets the lock runs its locked section in the next pass of the same
    loop, so it never waits for its group, and the loop's exit depends on the value the unlock
    returns, which the compiler can't predict, so the locked section stays inside the loop. Compute
    and fragment shaders first let lanes take turns (only the lane whose turn it is spins). That
    stalled in the memory model tests, with threads giving up on locks nobody held, whenever the
    kernel was dispatched three or more times in a command buffer with Metal 4 barriers between;
    any small change to the kernel hid it (`tools/metal-probes/turn-lock-stall.m`, Mesa 0071). The
    cause is not established.
  - Plain loads, stores and texture reads are not coherent across threads, even under the lock.
    They are with `atomic_thread_fence` at device scope before the read, between the read and the
    write, and after the write. Without the middle fence an exchange on a texture returned stale
    values once 16 threads shared each of 4,096 texels.
  - 32-bit texture atomics on RG32Uint touch only the first channel, so there is no 64-bit
    compare-and-swap to build on, and the per-texture `fence()` breaks the locked sequence.
  - Native `min`/`max` can't be mixed with locked operations on the same value. Once a shader that
    needs the lock is created, a device flag sends `min` and `max` through the lock too, after the
    queue has drained.
  - macOS aborts a command buffer that holds up the display for about 40 ms ("Impacting
    Interactivity"). Threads killed inside the lock leave it held, and later kernels would spin
    forever. The device is lost at that point anyway, but the driver clears the lock table when a
    command buffer fails and bounds the spin (about 8 seconds), so the GPU is not left busy. Metal 4
    reports the same abort as `MTL4CommandQueueErrorTimeout`, after about 50 ms on the GPU when
    several processes compete for it.

  R64 image views are RG32Uint views; the lock is keyed on texel coordinates so every view of an
  image agrees. `tools/atomic64-test` checks exact totals on a buffer and on an r64ui image, with up
  to 65,536 threads on 1, 64 or 4,096 values.

Vulkan CTS, 0 failures: compute shader derivatives 152, float controls 4,051, 64-bit atomics on
buffers, images and in the memory model tests 2,648, the R64 image formats 827, sampler and subgroup
regressions 8,287, and a 7,559-test sample of image, format, render pass and compute tests.
`tools/d3d12probe` now reports feature level 12_0, shader model 6.6 and 64-bit atomics on typed
resources, descriptor heap resources and group shared memory.

The first launch on this driver passed Unreal's check ("shader model 6.6 ... atomic64 supported",
"RHI D3D12 with Feature Level SM6 is supported and will be used") and then stopped on two things: a
reserved texture, and Metal's shader compiler dying.

**Reserved textures with UAV access.** `CreateReservedResource` failed for a 16384x768x2 `R32_UINT`
texture: sparse residency with storage usage, which Mesa 0010 had reported unsupported. Mesa 0024
and 0026 allow it. Writable sparse textures only get Metal's sparse tier 1, and on macOS 27.0.1 its
residency queries can't be used:

- A view's first mip level is ignored: `sparse_read` through a view of levels 1-2 reports the
  residency of levels 0-1 (`tools/metal-probes/sparse-residency-views.m`).
- For some texture sizes `sparse_read` ends the command buffer with a GPU address fault: 11x37,
  64x64, 129x129, 257x257 and 513x513 fault, 128x128, 200x200 and 512x512 don't
  (`sparse-residency-fault.m`). Plain reads and writes are fine, and so is everything on read-only
  (tier 2) textures.

The two Apple documents disagree on whether this is allowed at all: the Metal Shading Language
specification says sparse textures do not support `write` or `read_write` access, while the
`MTLTextureSparseTier1` header describes what writes to unbacked regions do. Writable sparse
images rely on the header's reading; another reason sparse stays off for the alpha.

So a writable sparse image gets a read-only twin of the same shape that exists only to answer
residency queries (`sparse-twin.m`). Every bind maps the twin's tile to the same heap page as the
real one, which Metal allows. A sparse read in a shader becomes a plain read of the real texture for
the value and a sparse read of the twin for the residency code; descriptors carry both. The two
textures start their mip tails at different levels (the writable one at the same level or one
later), so the tail Vulkan sees starts at the earlier level and covers the writable texture's extra
tiled level too. One more thing Metal gets wrong: mapping a tier 2 texture, then a tier 1 texture,
then the tier 2 one again with nothing committed in between crashes inside
`updateTextureMappings` (`sparse-mapping-order.m`), so each bind call maps the writable textures
first and the rest after.

**Metal's compiler running out of memory.** `MTLCompilerService` aborted with a failed allocation,
and every library being compiled at that moment failed with `XPC_ERROR_CONNECTION_INTERRUPTED`;
Unreal treats a failed pipeline as fatal. Two causes, both in the shape of the generated MSL, which
declares every temporary at the top of the function (Mesa 0025):

- The declarations were zero-initialised, which made LLVM's mem2reg and SROA see two stores per
  temporary. Dropping the initialiser took one shader from 25 s and 2.5 GB to 5 s and 0.6 GB.
- Clang's uninitialised-variable analysis keeps a bit per tracked variable per basic block. A
  shader with 97,000 temporaries and 19,000 selects needed 2.6 GB just to parse. Three
  `#pragma clang diagnostic ignored` lines turn the analysis off: 160 MB.

The driver now saves any MSL that Metal refuses to compile (Mesa 0027, `MESA_KK_FAILED_MSL_DIR`;
`scripts/play` points it at `build/logs/failed-msl`), which is how the second cause was found.

**Where it stands (2026-10-01, paused).** With those fixes a launch initialises the engine in about
two minutes, creates the reserved texture, compiles every pipeline without a failure and reaches
the first frames behind the loading screen. It then waits on pipelines that take about a minute
each: the largest compute shaders reach Metal as 12-17 MB of MSL (88,000 temporaries, 240,000
lines) and cost its compiler 40-75 s and about 2 GB apiece. Most of that size is added by the
driver. Instruction counts for one such shader, pass by pass:

| After | Instructions | Texture ops |
|---|---|---|
| SPIR-V to NIR | 6,600 | 55 |
| compute derivatives, texture lowering | 7,700 | 107 |
| sparse buffer store guard (Mesa 0018) | 16,100 | 214 |
| explicit I/O | 21,500 | 214 |
| sampler min/max emulation (Mesa 0012) | 48,800 | 1,558 |
| descriptor lowering | 93,400 | 1,350 |
| null descriptor checks | 101,600 | 1,350 |
| NIR optimisation, as emitted | 63,200 | 1,350 |

What to do about it, in order:

1. Sampler min/max emulation: it unrolls 8 samples (16 for 3D) at every sample site, behind a
   check of the sampler's mode. Make it one sample in a loop over the corners and the two levels.
   Not started.
2. Sparse buffer store guard: it clones the whole shader body and picks the guarded or the plain
   copy at run time. Guard in place above a size limit instead. Written, untested:
   `docs/wip/ssbo-guard-in-place.diff`.
3. What is left of the compile cost after that is in LLVM's mem2reg, whose rename pass copies a
   vector of all multi-store variables per basic block: about 4,400 registers from `if`/`else`
   around every checked load and every texture operation (null descriptor checks, robust buffer
   access). Fewer branches means fewer of both; null descriptors could select a dummy texture of
   the right type instead of branching.
4. Clang's code generator walks every live local variable on each call
   (`EHScopeStack::requiresLandingPad`), which is quadratic with all temporaries declared at the
   top. Declaring a temporary where it is assigned, when its uses allow, keeps that list short.
5. Compile one oversized library at a time, build the driver without NIR validation, and cache
   compiled pipelines on disk so the cost is paid once.

Vulkan CTS for the sparse changes: all 1,036 `sparse_resources.shader_intrinsics.*sparse_read*`
tests (600 pass, the rest not supported, 0 fail) and a 1-in-10 sample of the whole sparse group.
The no-initialiser change touches every shader; the broad regression sample for it has not been run
to the end.

`docs/d3d12-coverage.md` lists what vkd3d-proton can and cannot offer on KosmicKrisp, so the
remaining driver work is a checklist.

Open: `dEQP-VK.api.info.image_format_properties.*` fails for every format, because the suite
requires sparse binding on 1D, 3D and multisampled images and KosmicKrisp has single-sampled 2D only.

## Steam starts a game as x86_64 first: the launch needed Rosetta (#24)

Found by the first test on a Mac that had never had Hadron or Rosetta (2026-10-05, M5 Max,
macOS 27.0.1). Setup worked and a game's install script ran through Hadron, but every game
launch failed in Steam with "OS Error", and `hadron-run.log` had no entry for it: Steam failed
before the tool ran. Installing Rosetta made it work.

`steamclient.dylib` starts a game's process with `posix_spawn` and a binary preference
(`posix_spawnattr_setbinpref_np`) of x86_64, then arm64. A compatibility tool is run as
`/bin/sh -c '<tool>/run waitforexitandrun <exe>'`, and `/bin/sh` has both architectures, so the
x86_64 one is chosen. Without Rosetta it cannot start. With Rosetta it runs translated, and so
does everything it starts that has an x86_64 slice: `scripts/steam-run` and `scripts/play` ran
under Rosetta on every Mac so far, reporting `uname -m` as x86_64. Wine, FEX and the game were
native all along, because those binaries are arm64 only. The install script is started another
way (`fork` and `execvp`), with no preference, which is why it worked.

NotProton patch 0003 has the library's `posix_spawn` hook set the preference to arm64 when the
spawn is Hadron's tool, and leave every other spawn, a Mac game among them, as the client asked.
`make spawn-env` starts real children through the hook with the client's preference and reads
`sysctl.proc_translated` in them.

## Portal: the frame rate drops while a failed portal shot's effect is alive (open, #25)

Reported by the first outside tester (M5 Max) and reproduced here on 2026-10-05: in Portal, a
shot at a surface that cannot take a portal drops the frame rate from the 120 cap to about 80
for as long as the effect lasts, every time. Setting `r_threaded_particles 0` did not change it
on the tester's Mac.

What was measured:

- mtld3d's instrumented build (`MTLD3D_PERF=1`, its report is in
  `<game>/mtld3d-logs/<exe>-<pid>.log`): a frame goes from 8.3 ms to 12-13 ms, and all of the
  difference is outside Direct3D. Time inside D3D9 calls is 0.07 ms calm and 0.08 ms during the
  drop, and the GPU wait goes to 0.01 ms. The D3D9 layer and the GPU are not the cause.
- `sample` of the game process in 5 s windows: during the drop three unnamed threads of the game
  become about 20% busy each, in translated code (about 6% of it in FEX itself), and the main
  thread is blocked in `NtWaitForAlertByThreadId` for 43% of its samples (6 samples calm, 373
  during the drop, of about 860). That is `RtlWaitOnAddress` with a timeout, which is how this
  Wine waits on a contended critical section (`wait_semaphore` in dlls/ntdll/sync.c).
- wineserver stays at 3-4% CPU and about 5,500 context switches a second in both phases, so
  server round trips are not the bottleneck.

So the main thread loses about 4 ms a frame to lock waits against the engine's worker threads.
Which lock is not known: `sample` cannot unwind past Wine's syscall dispatcher into the PE side.
The next step is a temporary trace in `RtlEnterCriticalSection` that records, for each contended
wait, the section, the caller's return address and the time waited, summed and printed every few
seconds, with the addresses resolved through the `+loaddll` lines of the game's log. The process
heap's lock is the first suspect, since Windows avoids contention there with its
low-fragmentation heap.

A Steam launch option cannot carry an environment variable in front of `%command%` on the Mac:
Steam does not run the command through a shell and fails with "OS Error 260". To run a game on
another runtime, point `~/Library/Application Support/Hadron/runtime` at it for the test.

## Unreal's launcher runs the prerequisite installer when Wine's VC runtime version is old (#26)

Astroneer on the outside tester's Mac (2026-10-05): `Astro.exe`, Unreal's launcher, started
`UE4PrereqSetup_x64.exe`, whose .NET Framework 4 step then sat without progress (26 of its MSI
custom actions failed to load with error 193, the others ran; not investigated further).

The launcher reads `Major`, `Minor` and `Bld` from
`HKLM\Software\Microsoft\VisualStudio\14.0\VC\Runtimes\x64` and compares them with the
toolset the game was built with (in Subnautica 2's launcher: `cmp $0xe`, `cmp $0x2a`, then the
build number), and runs the game's redistributable installer when the registered version is
older. Wine's wine.inf registers 14.42.34433, from November 2024 when the key was added
upstream, so every game built with a later toolset starts its installer in a new prefix. The
runtime libraries themselves are there: a 64-bit test program loads all of msvcp140, its `_1`
and `_2`, vcruntime140 and `_1`, the 2010 to 2013 runtimes, XInput 1.3 and the DirectX audio
libraries.

Wine patch 0024 registers 14.51.36247, which is what the redistributable Steam installs today
writes. The entries are written without overwriting, as upstream has them, so a prefix made
earlier keeps 14.42; such a prefix has to be made again for a game that needs it. Upstream made
the same change in Wine 11.22 (08cb610c0d), and the patch left the queue (#73).

That was not enough for Astroneer: its launcher still asked. It wants 14.24.28127.4 or newer
and then loads `msvcp140_2.dll` and `vcruntime140_1.dll`, and the tester's logs show it never
reached the two loads, so the version it read was too low. Steam's install script, which runs
before the game, had run an older redistributable, and under Wine that installs and writes its
own version over the registered one (reproduced: Steam's 2019 `VC_redist.x64.exe /quiet` in a
new prefix exits 0 and leaves 14.28.29334 where 14.51 was). On Windows it would not: the
installer is a WiX bundle, the installed redistributable is registered as one under
`Uninstall` in the 32-bit registry view, and an older bundle that finds a newer one stops with
`ERROR_PRODUCT_VERSION` (1638), which Steam's scripts accept.

Registering Wine's runtime as such a bundle makes the older installers stop the same way (tried:
with the keys a real 14.51 redistributable leaves, and a bundle path that exists, Steam's 2019
installer logs "Detected related bundle … operation: Downgrade" and exits 1638). It was not kept:
the redistributable also installs libraries Wine does not have, MFC among them, and a game that
needs those gets them from exactly that installer. Claiming the whole bundle is installed would
take them away.

So the installers run as before, and `hadron-steam.exe`, which starts every game, keeps the
registered version from being lower than the runtime that is there: it reads the file version
of `msvcp140.dll` in the system directory (Wine's stays in place through an older installer,
its version being higher) and raises `Major`, `Minor`, `Bld` and `Version` under
`VC\Runtimes\x64` and `x86`, in both registry views, when they are below it. In a new prefix:
14.51 after the first launch; 14.28.29334 after Steam's 2019 x64 and x86 installers, with their
twelve MFC files installed and Wine's `msvcp140.dll` untouched; 14.50.35719 after the next
launch. A prefix lowered earlier is repaired the same way. With this in the 0.1.0 build of
2026-10-05 the tester's Astroneer starts without the prompt and runs well, in the prefix that had
been lowered.

## Java: HotSpot's compiled code gives wrong results under FEX (open, #27)

Slay the Spire (Java 8, x86-64, started as `jre\bin\javaw.exe -jar desktop-1.0.jar`) shows "A
Java Exception has occurred" on the outside tester's Mac. The JVM loads `jvm.dll`, `java.dll`
and `zip.dll` and nothing after. Which exception it is has not been captured, so what follows
is a Java problem found while looking, not yet shown to be the game's: running the game's own
`jre\bin\java.exe -Xint -jar desktop-1.0.jar`, or reading its exception from a console, would
connect the two.

A stock Windows JRE (Temurin 8u504, x64) in a test prefix:

- `java.exe -version` works.
- `jjs.exe script.js` (Nashorn) fails differently in each mode: by default with
  `IllegalArgumentException: not primitive: class java.lang.Object`, with the C1 compiler alone
  (`-J-XX:TieredStopAtLevel=1`) with a `NoClassDefFoundError` for a class that is there, with C2
  alone (`-J-XX:-TieredCompilation`) with `ArrayIndexOutOfBoundsException: 1632382876`.
- With the interpreter alone (`-J-Xint`) system properties, file and network calls, eight
  threads and a 20-million-iteration loop all give the right results. A deep recursion then ends
  in `StackOverflowError` and a fatal `EXCEPTION_GUARD_PAGE`, which is a second problem.

So results go wrong once HotSpot runs code it compiled. HotSpot patches that code in place while
it runs (inline caches, class constants, entry points), which makes stale translations in FEX
the first suspect: its detection of self-modifying code (`SMCChecks`, `mtrack` by default) may
not see those writes here. Not verified. The next experiment is the same `jjs` test with
`FEX_SMCCHECKS=full`, and with `FEX_DISKCACHE=0`; `scripts/wine-run` passes only `FEX_DISKCACHE`
on, so run `dist/bin/wine` with its environment by hand.

FEX-2611.1 (#67) keeps a guest load whose value is unused, which C1's null checks rely on: the
likeliest cause so far. Repeat the `jjs` test, and the game's own `java.exe`, on it first.

## Wine: native host mappings stall thread creation on macOS (fixed, #28)

Astroneer froze for 2.7–2.9 seconds on mission completion on an Apple M5 Max with
48 GiB of RAM, macOS 27.0.1 (26A434). Repeating the mission after restarting the
game reproduced it with the FEX disk cache enabled. A present probe measured the
frame gap, and Wine allocation and lock probes located the same interval: the HTTP
manager created a worker thread whose thread data and emulation stack allocations
searched for addresses above 4 GiB while holding Wine's global `virtual_mutex`.
Other threads waited for that lock. Save-file and DXMT shader-cache metadata did
not change during the stall.

Wine's view tree records Wine allocations, but not all native mappings. The search
therefore saw a free gap containing a native, inaccessible guard mapping from
`0x1000000000` to `0x7000000000` (64–448 GiB). Each non-overwriting fixed-map
attempt correctly failed, but the search advanced by only 64 KiB. The two
allocations made 7,372,814 and 7,372,815 failed attempts. The stall was in Wine's
address search, not FEX compilation or a graphics driver.

Wine patch 0024 queries the overlapping native region after a mapping collision
and skips to its aligned boundary in the search direction. It descends through
Mach submaps at the candidate address and requests short region information, which
does not ask for resident-page statistics. The caller still enforces allocation
bounds, and every subsequent mapping attempt remains non-overwriting. If a query
fails or the conflicting mapping disappears, the search takes its original single
step. There are no game checks or fixed host addresses in the allocator change.

`python3 -B tests/mac/test-wine-address-search.py` builds checks from the actual
Wine helper and runs native ARM64 and FEX-translated x64 Windows reproducers in
separate prefixes. A test-only injected library reserves native address gaps
without committing RAM, and the Windows test exhausts Wine's high reservation
before creating threads. Fourteen native checks cover both search directions,
64 KiB and 2 MiB alignment, partial overlap, preservation of existing mappings,
and an unmap between collision and query. Windows checks verify bounded success
and failure in both directions with 2 MiB alignment. Thread creation went from
about 0.82 seconds to 0.34–0.53 ms on ARM64, and from 1.68–1.71 seconds to
0.66–0.94 ms on x64 with the FEX cache enabled. Timings are reported, not used as
pass/fail thresholds.

All eight patch queues apply and match their source commits. Runtime smoke checks
passed for ARM64, x64 and i386 programs, Visual C++ runtime DLLs and registry
entries, and a D3D11 triangle. In the instrumented game retest the player reported
no lag; a 54-second capture around the mission had no present gap of 100 ms or
more. The longest observed address search took 0.297 ms, with 173 attempts. This
confirms the reproduced stall is fixed; other macOS releases, Intel-native builds
and a broader game set have not been tested. Diagnostic Wine and DXMT probes are
not part of the patch.

## Steam's overlay was loaded too late: no overlay, and the camera lagged (fixed, #29)

Subnautica's camera became laggy while the mouse moved, on an M2 Pro. Samples of the game showed
the process's Cocoa main thread asleep in `usleep`, called from `gameoverlayrenderer.dylib`'s hook
on `-[NSApplication nextEventMatchingMask:untilDate:inMode:dequeue:]`, for 24 to 45% of the time
while the camera moved and 0 to 4% while it was still. The game's main thread spent 8 to 15% of
its time in `NtUserGetCursorPos`, which winemac answers with a synchronous call to that thread.
Shift+Tab did nothing, and Steam never started its `gameoverlayui` helper for the game.

Steam for Mac gives a game `STEAM_DYLD_INSERT_LIBRARIES`, naming `steamloader.dylib` and
`gameoverlayrenderer.dylib`, and a Mac game has them in its process from the start. `scripts/play`
starts Wine with a clean environment and passed the variable on only under that name, so nothing
loaded them at start; lsteamclient's Unix side opened them by hand when the game loaded it
(`load_overlay_libraries`, NotProton's fallback for a loader whose inserted libraries dyld drops).
The overlay's log (`STEAM_OVERLAY_LOGGING=1`, in `/tmp/gameoverlayrenderer.<pid>.log`) then held
the attach header and nothing else: no "One-time initialization", no Metal hooks. Loaded that
late it only got in the way of the event loop.

`scripts/play` now also sets `DYLD_INSERT_LIBRARIES` to the same libraries, so every process of
the game has them from the start. The overlay then hooks `presentDrawable:` and its variants on
`_MTLCommandBuffer` and `commit` on the driver's command buffer, Steam starts `gameoverlayui`,
and the hot-key opens the overlay. In eighteen samples of Subnautica taken after the change the
Cocoa main thread never slept in the overlay, and the player reported no lag.

The overlay hooks only Metal 3's present calls. DXMT and mtld3d present with those. KosmicKrisp
presents through a Metal 4 queue (`waitForDrawable:`, `signalDrawable:`, `[drawable present]`),
so behind Zink, vkd3d-proton or a Vulkan game the overlay hooked and then never saw a frame:
`tests/win/gltri.c`, a legacy OpenGL triangle, shows it. NotProton's overlay helper
(`overlay-shim/overlay_shim.m`, built by `scripts/build-steam-play.sh`) is loaded in front of
the overlay for that. It presents such a drawable from a Metal 3 command buffer that waits on an
event the Metal 4 queue signals, so the overlay's hooks run, and it builds the overlay's pipelines
for surface formats the overlay has none for. With it the same test reports a screen size in the
overlay's log and `gameoverlayui` connects.

Checked by the player with the helper loaded: Subnautica (Direct3D 11, DXMT), Portal 2
(Direct3D 9, mtld3d), Teardown (Direct3D 12, vkd3d-proton) and Geometry Dash (OpenGL, Zink) show
the overlay on Shift+Tab, and each game's overlay log has the screen size and the hot-key.

The launch script is what gives Steam's libraries their environment, and four variables matter
to the overlay. The test copies of the runtime passed all four; the launch script merged with the
first build of 0.2.0 passed none, which a comparison of the copy the player had tested with that
build showed. `SteamOverlayGameId` is where the overlay takes the game's id from: without it Steam
started `gameoverlayui` with game id 0 (`/tmp/gameoverlay_ui.txt`, "Got gameid on commandline"),
though the overlay still opened, and `d3d11tri` through `scripts/play` gives id 0 without the
variable and the right id with it. `SteamClientLaunch` and `SteamEnv` are read by Valve's
`steamclient.dylib`; what they change was not looked into, they are passed because Steam sets
them and the tested runs had them. `NOTPROTON_OVERLAY_SHIM` names the helper for lsteamclient,
which then finds it already inserted and does not open the overlay's libraries a second time.

The overlay opened, but a game that does not react to it kept the mouse and the keyboard. Portal 2
pauses and lets go of the cursor when Steam tells it the overlay is open; Subnautica and Geometry
Dash carried on, with the cursor locked in the middle of the window, and the overlay could only
be used after pausing the game. lsteamclient sets the event
`__wine_steamclient_GameOverlayActivated` while the overlay is open, and nothing in Hadron's Wine
read it. Wine patch 0025 makes winemac.drv act on it. A thread in a game started by Steam waits
for the event, so nothing is polled while the overlay is closed. While it is set, key presses,
mouse buttons, movement and scrolling are not sent to the game; key releases are, and held mouse
buttons are released, so nothing stays down. The game's clipping rectangle is lifted and
remembered, `ClipCursor` and `SetCursorPos` succeed without moving the cursor, and `GetCursorPos`
leaves the position Wine last had, so a game that re-centres the cursor every frame sees no
movement. The rectangle is applied again when the overlay closes. Proton's X11 driver drops the
same input on the same event and leaves the cursor to the overlay, which grabs the pointer there.
The player confirmed a free cursor on Shift+Tab without pausing.

Not done, not measured:

- The helper's cost. It changes how KosmicKrisp's frames reach the screen and hooks
  `setRenderPipelineState:` on every path. The triangle tests run at the same rate with and
  without it; no game has been measured.
- A game that uses Vulkan directly, which takes the same path as the OpenGL test, and whether
  Steam leaves the variable out when a game's overlay is switched off in Steam.
- `tests/win/d3d9tri.c` cannot show the overlay on mtld3d: its presenter thread stays idle in
  that test, so only a game shows it.

`sample` is not free here. It stops every thread of the target a thousand times a second, and
on Subnautica, with about a hundred threads, the player saw lag exactly while it ran: for five
seconds at a time with a 4-second sample every 13 seconds, and all the time with samples back to
back. Lag reported while sampling does not count.

## Wine: window reordering cancels fullscreen minimization (#30)

Bravely Default Flying Fairy HD Remaster sometimes stayed stuck after Cmd+Tab
out of fullscreen and back: the window returned with unusable contents and did
not accept focus. This reproduced on Hadron 0.1.1 and 0.2.0 on an Apple M5
MacBook Pro with 32 GB of RAM, macOS 27.0.1. The game uses Unity 6 and D3D11
through DXMT.

Wine requested native minimization and set `WS_MINIMIZE`, but neither
`windowWillMiniaturize` nor `windowDidMiniaturize` followed. The native window
later became visible, unminimized and key while Wine still considered it
minimized, with a zero-sized client, and rejected its focus event. Between the
request and native initiation, `adjustWindowLevels:` changed the window's level
and explicitly ordered it front or back. Those ordering calls can cancel the
pending minimization.

A native AppKit test isolated this conflict without Wine or a game: immediate
`orderFront:` and `orderBack:` prevented initiation even with style and level
held constant; matched cases without ordering completed. Calling `orderFront:`
from `windowWillMiniaturize` allowed completion. In the game, suppressing only
the automatic ordering while inactive and awaiting initiation completed all 36
requests. Restoring the unchanged driver reproduced the failure on its fifth
request.

winemac.drv now tracks a native minimize request until initiation and omits the
automatic front/back ordering during inactive level adjustment while that request
is outstanding. It still applies the level change. Tracking starts when the
native request is issued, including requests deferred until a hidden window is
shown, and clears on native initiation, completion or restoration, or an explicit
Win32 restore. Explicit activation, show and restore paths retain their behavior.

Tested without diagnostic instrumentation in an isolated Hadron 0.2.0 runtime:
Bravely Default completed 18 minimizations and 17 restorations; Portal 2 (Source,
D3D9 through mtld3d) completed nine and eight. Both sessions ended minimized.
The player confirmed working Dock transitions in Bravely Default and normal
gameplay through ordinary and rapid switching in Portal 2. Loaded driver
identities were verified, and neither session rejected a focus event. Eleven
Win32 checks also passed for hidden/minimized creation, show, restore,
hide/reshow after minimization, and cancellation before showing.

The original experiments are preserved as one twelve-case native reproducer and
eleven Win32 lifecycle checks under `tests/`; see
[the build/run instructions](../tests/mac/minimization.md). Both passed on the
same Mac and macOS; the Win32 checks used the runtime rebuilt from main. This
adds automated evidence, not a new gameplay or visual acceptance run.

A local trace-only experiment restored immediately after ordinary and deferred
native requests. The traces established that the request had returned, no
`windowWillMiniaturize` had entered, and at restore entry the marker remained set
with `pendingMinimize` false. Restore arrived with `minimized_valid` true and cleared
the marker before any native callback. That validity flag compares `WS_MINIMIZE`
with Wine's cached requested state, independently of native miniaturization.
Thus the tested restores did not skip the guard or leave a stale marker.

Immediate restore also exposed a separate native/Win32 state mismatch, observed
both with #47 and in the older trace-only 0.2.0 source/runtime control. The restore
correctly cleared the marker, but native minimization subsequently completed
while Win32 reported restored. This case remains unresolved and warrants separate
investigation; #47 addresses automatic ordering that cancels minimization, not
cancellation of an already-issued native request. Successful Win32-only checks
do not establish that this mismatch is resolved. Subsequent completed
minimize/restore controls worked, but do not establish recovery from the earlier
immediate restore or correctness across all timing sequences.
Diagnostic instrumentation remains local; production behavior is unchanged.

## Games ran from inside the app, so an update could change a running game (fixed, #31)

Hadron.app carries the runtime, and Steam's tool started games straight from it:
`~/Library/Application Support/Hadron/runtime` was a link to
`Hadron.app/Contents/SharedSupport/runtime`. Whatever replaces the app replaces the runtime under
any game that is running: `brew upgrade`, a new app dragged over the old one, and an updater
inside the app. The game keeps the libraries it has loaded and gets the new build's for
everything it loads afterwards.

It showed while adding an updater (Sparkle). A check for a running game before the update is not
enough, and there is no place for a second one: started from a terminal, with the app's window
closed, Sparkle goes from unpacking to installing without asking again. With a test program
started just after `hadron update`, the app was replaced while the program ran. A guard in the
updater also does nothing for the other two ways an app is replaced.

Now a game does not run from the app. Each build of the runtime has a name
(`BUILD-ID`, written by `scripts/package-runtime.sh`; two builds of one version differ), and is
copied once to `~/Library/Application Support/Hadron/runtimes/<build id>/`. On one APFS volume
the copy is a clone: 0.32 s and no space of its own for the 2,037 files and 1.1 GB of 0.2.0's
runtime. The link Steam's tool starts names the copy new games use. `scripts/steam-run` takes
its real path, so a running game is told nothing through the link, and before anything else
decides which copy the launch runs from (`scripts/runtime-versions.sh`):

- a launch that is alive for the game's prefix, or a Wine session running in it, keeps its
  copy, and what starts there joins it. A launch marks its copy with a file named after the copy
  and its process ID, holding the prefix; Steam's tool lives as long as its game. A session
  whose launch is gone is found by its wineserver, which works in
  `/tmp/.wine-<uid>/server-<device>-<inode>` of the prefix, and `lsof` names the runtime its
  program is in;
- otherwise the build in the installed app, whose runtime folder `scripts/steam-install` wrote
  to `source`. If no copy of it exists yet, this is the first launch since the app was updated:
  the copy is made, the link is renamed over the old one, and the copy's own `steam-run` takes
  over. Comparing the two names costs about 4 ms a launch;
- an app that cannot be read changes nothing.

A copy is deleted by a later launch, when it is not the one the link names, no launch that
marked it is alive and no process has files of it mapped. When the processes cannot be looked
at, a copy counts as in use: kept too long it costs space, deleted too soon it costs a game.
Only a folder in `runtimes/` that carries a `BUILD-ID` is ever deleted, never through a link,
and the link itself is only ever replaced by a link. One launch at a time chooses, copies and
deletes, under the system's own file lock (`lockf` on an open file), which cannot outlive its
holder. The memory watchdog and `scripts/stop` count the processes of every copy.

So a running game never changes, and the next game started runs on the new build, with both
running side by side if need be. Setting Steam up again is asked for only when a build changes
Steam's own part: `steam/HOOK-ID` is made from the sources of the library in Steam, the hooking
library it links and the hook signatures, and `scripts/steam-status` compares it with what
`scripts/steam-install` recorded. The library's bytes cannot serve: a clean rebuild of the same
source gave another file, and every signature changes them again.

A setup made by 0.2.0 or older, where the link names the app, moves over at the first launch
after the app is updated: a launch that begins in a folder that is not a copy takes that folder
as the installed app. Such a setup has no recorded `HOOK-ID`, only the checksum of the library it
put into Steam. `packaging/hook-history` lists those of 0.1.0, 0.1.1 and 0.2.0, read from the
published disk images; all three were built from the NotProton revision, patches and Dobby commit
that the current `HOOK-ID` stands for, so none of them is asked to set Steam up again.

`tests/mac/test-runtime-versions.sh` checks the rules on throwaway folders (52 checks, among
them: a link, a file, a folder without a `BUILD-ID`, a copy a process runs from and a copy a
live launch marked are kept; with `lsof` or `ps` failing nothing is deleted; the app a link names
is untouched; a second launch for a prefix stays with the first; the lock is free the moment its
holder is killed). With the real runtime and a Direct3D 11 test program, 25 checks: a game ran
from the first build's copy, the app was replaced at the same path, a second game started from
the new build's copy while the first went on from its own, a second program in the first game's
prefix ran from the first copy, a clean-up while the first game ran kept its copy, and one after
it had ended deleted it.

Through Steam, on a setup made by the 0.2.0 release: the app was replaced by a build of this
change, and the next game (Subnautica) started normally, from a copy it made, with the link moved
and the app's 2,040 files untouched. The window asked for nothing. Then, with Portal running, the
app was replaced again; Portal's session stayed on its copy, and Geometry Dash, started beside
it, ran from the copy of the newer build. Repair, once macOS allowed the rebuilt app to change
Steam, recorded the `HOOK-ID` and left the link on the current copy. Those runs were on the
first form of the rules (a ten-minute rule and a lock folder). On the final one, with the app
replaced once more, Geometry Dash started from the new build's copy, marked it for its prefix,
and the two older copies left in the Library were deleted.

A runtime without a `BUILD-ID`, a checkout or a copy somebody is changing, is run in place as
before, but since 2026-10-20 not into another Wine's session. Until then `steam-run` skipped the
whole choice for such a folder, so a launch from it did not join the launch or session already
running in its prefix either. It showed while testing #99 from a test copy: the link was moved
to the copy just as Subnautica was started, one launch started the prefix's wineserver from
0.3.1, and the next, three seconds later from the copy, started the game with the copy's Wine
against that server. The two builds had the same Wine and differed in one library, so nothing
failed. Such a folder now goes through the same choice without its last step: it joins a live
launch or a Wine session in its prefix, saying so on standard error, and otherwise runs itself,
never the installed build. Its launches are marked too (`local.<pid>`, with the folder on the
mark's second line; a mark that 0.3.1 wrote has only the prefix and still reads), so that a
launch beginning in a copy joins one from a checkout. `tests/mac/test-runtime-versions.sh` covers
the choice. End to end, with a wineserver from the 0.3.1 copy running in a scratch prefix,
`steam-run` from the checkout ran a program there with the checkout's Wine before the change (and
Wine printed `wineserver crashed`), and with 0.3.1's after. Not covered: the app and the Library on different volumes (the copy is then a real
one, 1.1 GB each time); two different builds started in one prefix at the same instant; and the
old copy's space, which is held until a launch after its last game has ended.

## OpenGL windows let their alpha show through (fixed, #32)

Half-Life's intro video was black, with its sound playing. The engine decodes
`valve/media/valve.webm` itself (a libvpx built into `hw.dll`), uploads each frame with
`glTexSubImage2D` to a rectangle texture and draws it as one quad to the window. A trace
(`WINEDEBUG=+opengl`) showed all 149 frames uploaded and drawn, with blending off, so what the
video's alpha channel holds lands in the window's back buffer. The frames' bytes were not read;
that the picture was fully black and plays once the alpha is ignored says it holds 0.

On Windows that does not matter: a window is opaque whatever its pixel format's alpha holds.
Here it did. Zink creates its swapchain with pre-multiplied alpha when the EGL config has alpha
bits and the surface was not created with `EGL_PRESENT_OPAQUE_EXT`, the Metal layer is then
composited with the frame's alpha, and a frame with alpha 0 came out black. Mesa offered the
extension only on Wayland, and Wine's Mac driver did not ask for it.

Mesa patch 0075 offers `EGL_EXT_present_opaque` for window surfaces on a Metal layer, and Wine
patch 0028 creates every OpenGL window surface with it, as Wine's Wayland driver does. The
Mesa patch 0084 offers `EGL_EXT_present_opaque` for window surfaces on a Metal layer, and Wine
patch 0027 creates every OpenGL window surface with it, as Wine's Wayland driver does. The
swapchain is then opaque, and KosmicKrisp drops the alpha when it copies the frame to the
drawable. What the application reads back is unchanged: the alpha stays in its framebuffer.

`tests/win/glalpha.c` draws a frame whose left half has alpha 0 and prints what it reads back
(`0 255 0 0` on the left before and after). With the two patches the video plays, seen by the
player on 2026-10-11. This applies to every OpenGL game: what a game left in its back buffer's
alpha decided how the frame was composited, which no Windows game expects. Not measured: how
macOS composites a frame whose colour exceeds its alpha, which is what such a frame is to it.
Not covered: a window that is meant to be see-through (a layered window with per-pixel alpha),
which the Mac driver's old OpenGL path supported and this one never did.

## D3D12: a game that waits for each frame keeps the GPU at its lowest clock (fixed, #33)

Teardown ran at 16 fps on an M2 Pro (1512x982, render scale 100%, quality Low), which the first
look had put down to CPU translation (#22). It was not that. Measured in one level, standing
still:

| | render scale 100% | 50% |
| --- | --- | --- |
| frames per second (Metal HUD) | 15.9 | 27.4 |
| GPU time per frame | 43.3 ms | 19.6 ms |
| frame interval | 62.9 ms | 36.5 ms |

- The frame interval is the GPU time plus 17 to 20 ms, not the larger of two overlapping
  times: the CPU and the GPU take turns. A Metal System Trace (`xctrace record --template
  "Metal System Trace" --attach <pid>`, then `xctrace export`) shows one block of GPU work per
  frame and the GPU idle for the rest.
- `sudo powermetrics --samplers gpu_power` showed the GPU at 444 MHz, the lowest of its eight
  states (the highest is 1398 MHz), for 100% of the time, and idle for 27 to 43% of it. The
  trace says the same ("Minimum GPU Performance state"). The Mac was on mains power, not in Low
  Power Mode, and its thermal state was nominal. The device tree gives the GPU's controller a
  target utilisation of 85% (`gpu-perf-tgt-utilization`): it raises the clock when the GPU is
  busier than that, and a GPU that waits for the CPU for a part of every frame never is.
- The main thread used 7% of a core on the game's first screen and waited for the rest, in
  `NtWaitForSingleObject`. `sample` had shown 56% of its samples in translated code in the
  level, which says where the stack was and not that the thread ran; the CPU times of `ps -M`
  are the measure.
- The cause of the turns is the game's own pacing. Its swapchain has a latency handle
  (`DXGI_SWAP_CHAIN_FLAG_FRAME_LATENCY_WAITABLE_OBJECT`) at the default latency of 1, and it
  waits on the handle before each frame. vkd3d-proton releases the handle when
  `vkWaitForPresentKHR` returns, which KosmicKrisp's window system code does from the drawable's
  presented handler: when the frame is on the display. On the game's first screen, where a frame
  takes 2 ms to make (450 fps with the game's vertical sync off), that gave 21 to 40 fps on a
  120 Hz display with vertical sync on.

So two things multiply. A frame is reported as shown only several refresh cycles after it was
queued, and the game waits for that; and because the GPU idles during the wait and while the
game prepares the next frame, it stays at a third of its speed. At full clock the same GPU work
would take 14 ms (43.3 x 444 / 1398), inside a 60 fps frame. That the same pacing costs little
on Windows, where a GPU with work does not stay at a third of its clock, is reasoning: it was
not measured.

vkd3d-proton patch 0003 adds `VKD3D_SWAPCHAIN_MIN_LATENCY_FRAMES`: the fewest frames a swapchain
with a latency handle lets the application have in flight, whatever latency it asks for. The
latency the application reads back stays the one it set. `scripts/play` sets it to 2. With that,
in the same place at render scale 100%: about 60 fps, the GPU at 1398 MHz for 97 to 100% of the
time and idle for 0 to 3% (measured with an experimental build that set the latency the same
way; the committed patch was measured on the first screen only). On the first screen: 69 fps
against 36 (the table below). A swapchain without a latency handle is not affected;
vkd3d-proton already lets those run three frames ahead, and notes the same "GPU goes falsely
idle" effect on other hardware.

This is a deviation from what the game asks for, in timing only: it gets one frame more between
input and picture than it requested. At 60 fps that is 33 ms where one frame at 16 fps was
63 ms. A game that reaches the display's rate at latency 1 pays a refresh cycle for nothing;
`VKD3D_SWAPCHAIN_MIN_LATENCY_FRAMES=1` in its launch options gives it exactly what it asks for.

Game Mode was tried as the other thing that might raise the clock. It is off for Hadron's games
(the HUD says so: the bundles games run from are not declared as games), and `xcrun gamepolicyctl
game-mode set on` forces it on. On the game's first screen at render scale 100%, 80 seconds a
run, the GPU's state read from a Metal System Trace:

| latency | Game Mode | frames per second (median) | GPU performance state |
| --- | --- | --- | --- |
| the game's (1) | automatic: off | 35.9 | minimum, 99% of the time |
| the game's (1) | forced on | 39.4 | minimum, 99% |
| 2 | forced on | 69.9 | minimum, 99% |
| 2 | automatic: off | 69.0 | minimum, 100% |

No difference beyond the noise of that screen, which loads the game in the background. This does
not settle it: the screen is light enough that the GPU stays at its minimum even at latency 2, and
forcing the mode on does not show that macOS took the process for the game. Not done: the same
comparison in a level, with the bundle declared as a game. Not known either: what CrossOver does
here.

Ruled out on the way: staggered submissions (`VKD3D_CONFIG=no_staggered_submit` changed nothing),
and the D3D12 layer's own CPU cost (2% of the main thread's samples). Left for later, each a cost
per frame that is now worth measuring again:

- KosmicKrisp runs the preprocessing of device-generated commands as a compute pass inside the
  render pass, which ends the pass, stores its attachments and loads them again: 10 to 14 times
  a frame in Teardown. vkd3d-proton already asks for the preprocessing ahead of the pass
  (`vkCmdPreprocessGeneratedCommandsEXT`), which KosmicKrisp ignores.
- vkd3d-proton has a mode for tile-based GPUs (render passes kept open across command lists),
  which it turns on by driver; KosmicKrisp is not on its list, Asahi's driver for the same GPUs
  is.
- The window system code copies every frame to the drawable and leaves the layer non-opaque, a
  workaround for a Metal 4 crash; the HUD reports the game as composited, not direct.
- A frame is reported as shown three to six refresh cycles after it was queued (the first
  screen's 21 to 40 fps for a 2 ms frame). The default of 2 covers for that: as long as it holds,
  no game that waits for each frame reaches the display's rate at latency 1, however light its
  frames. When the report comes on time, measure in a level again whether latency 1 keeps the
  GPU busy enough, and set the default back to 1 if it does.

## Steam beta's Compatibility UI moved outside the filename filter (#34)

Steam beta 1791856936 puts its Compatibility UI in `steamui/sp.js`, while stable
1788652215 uses `chunk~*.js`. The pinned NotProton filter admitted only the latter,
so the existing beta transformer never received the new bundle.

NotProton patch 0004 backports the filename filter and path tests from upstream
[`27a119f`](https://github.com/NotProtonNot/NotProton/commit/27a119f01495bdd77139c997e6eb769ad8b1f150).
It admits JavaScript under `steamui/`, excluding localization and library bundles.
The transformer is unchanged: compatibility edits still require every gate to match,
and transformed contents are served through an anonymous file without changing Steam's
files. Broader upstream resolver and logging changes are not included.

Tested on an Apple M5 MacBook Pro, 32 GB, macOS 27.0.1 (26A434):
the 14 path cases and three stable/beta fixtures pass, including refusal of truncated,
duplicated, and already-patched input. A reader using the built library receives
transformed stable-fixture and actual beta-bundle contents; excluded paths and disk
contents remain unchanged. The patch queue reapplies to the pinned revision and matches
the tested source. CI runs the path and fixture checks.

Live checks on both Steam versions passed native Mac defaults, a Windows/Hadron override,
Mac revert, restart persistence, Windows-only launches, and channel changes without
Repair. Rise of the Third Power supplied the platform-switch control; Bravely Default
supplied the Windows-only control. A locally built app also passed fresh setup on both
channels, with game logs confirming its managed runtime. The tested library matches the
installed copy. Other Macs, startup cost, a fresh full engine packaging build, and
notarized distribution were not tested.

Switching tests used existing prefixes; first-run prefix initialization was not validated.

## Game launch activation and inactive fullscreen ordering (#35)

Steam launches could assign Win32 focus without activating the native macOS game
window. Subnautica stayed behind other apps; Bravely Default and Portal 2 drew in
front but required manual focus. Wine detaches the game process during launch,
so the game cannot rely on inheriting Steam's activation context.

NotProton patch 0005 provides a cooperative activation handoff. `steam-run` calls
a native requester on its existing game route, before `scripts/play` starts Wine.
Path queries and outside-install helpers do not request activation. The requester
identifies its Steam ancestor and asks the foreground Steam frontend to yield to
the game's bundle ID. It waits for acknowledgement before continuing; inactive
frontends decline, expired requests are rejected, and an absent reply times out
after two seconds. Shell argument handling and arm64 spawn selection are unchanged.

Inactive fullscreen windows also had an ordering defect: `minimumLevelForActive:`
returned normal level under Wine's inactive-floating policy, but
`adjustWindowLevels:` then raised floating windows above the Dock. Wine patch 0028
applies that floor only when the computed minimum exceeds normal. An inactive game
stays at level 0; active fullscreen and permitted windowed topmost windows retain
their elevation.

The [native controls](../tests/mac/launch-focus.md) check activation from either
Steam frontend, delayed windows, blocked callbacks, absent receivers, deliberate
switching, and inactive fullscreen ordering. Relay cases wait for their private
processes to terminate and fail on missing launch/completion evidence. Routing
checks cover quoted direct and shell-wrapped launches, launchers, app-ID selection,
queries and helpers. Timeout and cleanup checks preserve unrelated processes.
The activation and routing controls pass on an M5 with 32 GB, macOS 27.0.1
(26A434). Native requester execution measured 48–157 ms, including process and
AppKit startup; this is not a game-launch benchmark.

On 2026-10-12, the owner reported two successful Steam test runs each for Bravely
Default, Portal 2 and Subnautica on the same M5. The tested candidate included all
main changes through `142140a`. The agreed checks covered launch focus and input,
switching away during startup and returning, ordinary and rapid switching,
minimize/restore, and brief rendering, sound and gameplay across the games'
available fullscreen, borderless and windowed modes. First-run initialization,
other macOS versions and multiple displays remain unverified.
Immediate restore before native minimization starts and fullscreen resolution
changes remain separate issues (#30).

**Known visual regression:** fullscreen minimization on Cmd+Tab animates behind
the newly focused app. Lowering the inactive window from level 21 to 0 changes
which app is drawn above the animation. The observed traces do not establish an
additional minimization delay.

Install the Steam integration through Hadron's usual setup and restart Steam to
load it. Replacing the runtime library alone does not update the copy in Steam.

## D3D12: a structured buffer view over 2 GB ended the process (fixed, #36)

Jurassic World Evolution 2 died while starting (issue #56), with Metal's failed assertion
`MTLTextureDescriptor has width (532676608) greater than the maximum allowed size of 268435456`
right after vkd3d-proton's `Application is attempting to use more elements in a typed buffer
(532676608) than supported by device (268435456)`. The game makes a structured shader resource
view over a 2 GB buffer. vkd3d-proton writes two descriptors for it: a storage buffer, which
shaders use, and a typed texel buffer of 32-bit words beside it. KosmicKrisp reports Metal's
limit for a texture buffer, 2^28 texels, as `maxTexelBufferElements`, and that is the real limit.
vkd3d-proton noticed that the typed view was larger, and created it anyway, which breaks a valid
usage rule of `vkCreateBufferView`; KosmicKrisp passed it on, and Metal's assertion ends the
process.

vkd3d-proton patch 0004 clamps the typed view to the device's limit when it is the companion
of a raw or structured view's storage buffer descriptor: shaders read that one, and it still
covers the whole buffer. A typed view proper that is too large is left as before (vkd3d-proton
reports that games make them and that AMD's and NVIDIA's drivers read past their stated limit);
on KosmicKrisp it would still fail, and that needs larger texel buffers in the driver.
`tests/win/d3d12bigview.c` makes the same view over a 2 GB upload buffer and reads two words past
element 2^28 in a compute shader: before, the process ended with the same assertion; after, both
words read back as written, and vkd3d-proton logs the clamp. Not tried: the game itself, which is not installed here.

## Display modes: emulated, never switched (fixed, #39)

Teardown in fullscreen on an external monitor (a BenQ RD280UG, 3840x2560 pixels at "looks like"
1920x1280, above a MacBook Pro's built-in display) showed only the top-left part of the game. Its
saved settings asked for resolution 5 of that monitor's list, 3008x2005. Three things were wrong:

- Wine's Mac driver changed the mode of the main display only. For any other display it logged
  `Changing non-primary adapter settings is currently unsupported` and still returned success:
  the game sized its window to 3008x2005 on a monitor that stayed 1920x1280.
- With that fixed (Wine 0029), macOS switched the BenQ to 3008x2005, a Retina mode with a
  6016x4010 backing at 100 Hz, and moved the larger display from above the built-in one to its
  right (-204,-1280 to 1512,-1280). The window stayed behind. Wine 0030 moves windows placed at a
  display's top-left corner with it, and back when the mode is restored.
- Even then the game showed only a sliver, and every switch to another app restored the mode and
  every return set it again. Real mode changes on macOS capture the display, rearrange displays,
  give Retina displays scaled modes and offer modes larger than the desktop (the BenQ's list ran
  to 3840x2560 while its desktop is 1920x1280).

So Hadron no longer changes display modes at all (Wine 0032): win32u's emulated mode changes,
which upstream offers as the `EmulateModeset` option, are on by default on macOS. A game sees
modes up to each monitor's desktop size, a mode change succeeds at once and leaves the display
alone, and the game's window covers the monitor with its picture scaled and its aspect ratio kept.
That is what native Mac games do: they render at a size of their choice and let the system scale
it. `EmulateModeset=n` in `HKCU\Software\Wine\X11 Driver` turns it off; 0029 and 0030 then make
real mode changes work on every display.

Measured with test programs (`fsmode.exe`: a mode change and a popup window covering the
monitor): with emulation, a 1280x800 "mode" on each display leaves both displays as they were,
Win32 sees a 1280x800 monitor, and the window covers the whole display on screen (1512x982 on the
built-in display, 1920x1280 on the BenQ). Direct3D 9 to 11 and Vulkan present into a layer that
Core Animation scales; OpenGL goes through Wine's framebuffer surface (logged as experimental):
`gltri` ran at 102 fps against 106 without, and `glalpha` read back the same pixels. Cost: old
games that set brightness with gamma ramps get no effect, as under Proton. Rendering at a Retina
display's full pixel size is #71; fullscreen in its own Space is #72.

The built-in display of an Apple silicon Mac has no EDID Wine can read, and the one Wine
generates for it was named "Wine Monitor"; games now list it as "Built-in" (Wine 0031).

## .NET: mscoree was switched off for every game (fixed, #37)

Fable Anniversary exited at once (issue #57): `Library mscoree.dll (which is needed by ... Fable
Anniversary.exe) not found`, status c0000135. Its executable imports `mscoree.dll`, the .NET
runtime's loader. Wine has that library, but `scripts/play` started every game with
`WINEDLLOVERRIDES="mscoree,mshtml=;..."`, and `scripts/steam-run` made and updated prefixes the
same way, so that wineboot would not stop at the Wine Mono and Gecko install dialogs. A program
that links against mscoree then cannot load at all, and nothing that needs .NET can run.

The runtime now carries Wine Mono 11.3.0, the version this Wine asks for, as Proton does, in
`dist/share/wine/mono/wine-mono-11.3.0` (`scripts/fetch-wine-mono.sh`: the project's arm64 release,
which also holds the x86 and x86-64 runtimes, checked against a pinned checksum). Wine finds a
shared install there by itself, and when a prefix is made, mscoree installs the small support
package from it without a dialog. Only `mshtml` is still switched off. Measured with a new prefix:
wineboot took 23 s instead of 18 s, once, and the prefix grew by 7 MB; the runtime grows by
240 MB on disk, about 43 MB compressed.

`tests/win/mscoree-import.c` imports mscoree as Fable does: with mscoree off it fails with Fable's
error; now the 32-bit and the 64-bit builds load and print the runtime version. C# programs
compiled with Wine Mono's own `mcs.exe` (itself a .NET program) run as 32-bit and 64-bit, from a
checkout and from a packaged runtime. In a prefix made before this change, .NET programs run too;
mscoree logs that a registry key is missing until Wine next updates the prefix and installs the
support package. A new prefix records .NET 4.8.1 as installed, so Steam's install scripts skip
the .NET redistributable. Not tried: Fable itself, which is not installed here, and any game in
it; whether Fable's mixed native and .NET code runs on Wine Mono is the next question.

## macOS partial decommit retained stale guest data (#42)

On a 16K host, decommitting/recommitting a 4K boundary page retained old bytes.
Wine patch 0033 clears partial host pages through temporary writable aliases,
without relaxing committed neighbours' protections; MAP_JIT uses per-thread write
mode. Both aliases are prepared before clearing, so preparation failure leaves
contents intact. Alias writes invalidate the original instruction-cache range too.
Whole-view decommit still remaps the rounded host range, including
a view smaller than one host page, to release its backing. Other hosts keep their prior behaviour.

Patch 0034 makes it cheap: a host page that is already writable, the usual case, is cleared in
place with no alias, and mprotect runs afterwards only when the host page's protection changes.
Aliases remain for read-only, executable and no-access host pages. Whole and partial decommits
take one path: a boundary host page is replaced whole only when nothing else in it is in use (no
committed guest page of the view, no other view), which releases its backing rather than
faulting it in. Wine splits placeholders only at host-page boundaries, so two views do not share
a host page today; the check does not rely on that.

Decommit plus recommit, x86_64 / ARM64 on an M2 Pro (`tests/win/decommit-bench.c`): a 4K page
inside a host page 1.2 / 0.8 us before, 5.2 / 4.7 us with aliases always, 1.3 / 0.9 us with
0034; 36K with partial pages at both ends 1.8 / 1.4, 12.5 / 12 and 2.1 / 1.7 us; a 4K page alone
in its host page 3.2 / 2.9 us with 0034, the cost of a whole host page.
`tests/win/decommit-neighbours.c` covers the alias path (read-only, executable and no-access
neighbours), which main fails, and a decommit at the end of a view shorter than its host page.

The zero/preservation regression covers 19 cases on x86_64 and i386, including a
whole 4K views with RW, read-only and RX protections. The Windows ARM64 concurrent read-only/RX-neighbour tests reject
protected writes and preserve adjacent data/code; a delayed old RW-protection build
reproduced the race. A native MAP_JIT mechanism probe passes; full Wine JIT-view integration is not covered.
Subnautica, Teardown and Portal 2 played normally on 0033 (2026-10-16).

## Media Foundation could not play anything: no GStreamer (fixed, #38)

A game that plays a video or sound file through Media Foundation, the usual path on Windows for
Unity's VideoPlayer and Unreal's media framework, got nothing (issue #69; likely part of #59).
`tests/win/mfplay.c` reads a file through a source reader and counts what it decodes. On 0.3.0 an
MP4 (H.264 and AAC) failed at once: `class {317df618-...} not registered`,
`MFCreateSourceReaderFromURL failed: 0xc00d36c4`. Two parts were missing:

- Wine's MP4, AVI, ASF, WAV and MP3 sources hand a file to its GStreamer handler unless a registry
  value says otherwise, even when FFmpeg (winedmo) could read it, and Hadron had no GStreamer.
- With that value set, the file opened through FFmpeg, and then no decoder existed: in this Wine
  the H.264 and AAC decoders (and the others) are winegstreamer's, and winedmo only demuxes.
  Upstream Wine's winedmo is still demux-only.

So Hadron now ships GStreamer, as Proton does: `scripts/build-gstreamer.sh` builds 1.28.8's core,
the base plugins winegstreamer uses (decodebin, conversion, resampling), demuxers for MP4,
Matroska, AVI, WAV and ASF, the stream parsers, and gst-libav, which decodes with Hadron's own
FFmpeg (now built with libavfilter, without filters, because gst-libav links it). All LGPL; GLib
comes from Homebrew and is bundled. Wine is configured with it and builds winegstreamer.
`scripts/play` gives the game only the runtime's plugins and a registry for each runtime build in
`~/Library/Caches/Hadron`. It adds 17 MB of GStreamer and a few MB of GLib to the runtime.

Measured with `mfplay.exe`: an MP4 decodes all 60 frames and 88 audio buffers, 64-bit and 32-bit;
a WMV with WMA audio decodes too. From a packaged runtime, in a fresh prefix, the same, and the
registry lists only the runtime's 20 plugins. A prefix made before this is updated by Wine on the
next start (13 s once) and then plays. WebM does not open (`0xc00d36bb`), with VP9 and Opus or
Vorbis; Windows' own Media Foundation needs an add-on for WebM too. winegstreamer logs
`gst_video_info_from_caps: assertion 'gst_caps_is_fixed (caps)' failed` once per stream, which
did not affect decoding. Not tried: DirectShow playback (quartz, which now also has GStreamer to
use), and a game.

## Watchdog footprint and runtime-specific guards (#40)

An investigation Raft load stopped at 8,206 MB; a later completed load peaked at
10,878 MB footprint and 2,021 MB swap growth with elevated, not critical, pressure.
RSS misses compressed/graphics allocations. The native helper reads proc_pid_rusage
physical footprint, falling back per unavailable process to RSS. The Steam runner
keeps the watchdog alive across launcher exits; free space is checked on both runtime
and home volumes. These measurements are not stock-release game acceptance.

Installed runtime copies stop at critical pressure or below 1 GB free disk, with a
single high-memory warning and no fixed memory/swap caps. Checkouts retain hard
half-RAM, 2 GB swap-growth and 5 GB disk guards. Explicit HADRON_* limits are hard
in both modes. Policy replays cover mode/path selection, recorded loads, pressure,
disk boundaries, explicit limits and invalid values; native helper tests cover live
footprint and per-process fallback. No allocation or startup-speed improvement is claimed.

## Future cleanup: Metal renderers and Wine's client surfaces

Wine patches 0007 and 0012 attach mtld3d/DXMT to a window through the CrossOver-style
`macdrv_functions` table: 0007 creates a client surface so a view exists, and the renderers then
draw into their own Metal layer without telling Wine when they present. 0012 compensates by keeping
that view visible while an external Metal view exists. Upstream Wine's GL and Vulkan paths instead
notify Wine on every present through its client-surface interface, so visibility is always right.
The principled fix is to have mtld3d and DXMT present through Wine's client surfaces (a small
per-present notification), removing 0012's special case and its edge cases (GDI drawing after a
device is destroyed while the view survives; games mixing GDI and 3D in one window). Needs
coordination with the mtld3d and DXMT developers.

## DXMT command helpers read an uninitialized device (fixed, #41)

The Paradox Launcher's GPU process died creating a compute pipeline whose receiver was
0xbaadf00dbaadf00d, Wine's fill for uninitialized heap memory. `ClearUAV`'s constructor compiles
its pipelines through `ArgumentEncodingContext::device_`, which was declared, and so initialized,
after it. Upstream DXMT fixed the order in fb4515681d (2026-09-30), after our pin; DXMT patch
0003 was that commit until the pin moved past it (#68). Found by Lennard Zehner (#80).

## Writable shared sections on 16 KB pages (fixed, #43)

A GameMaker game shipped as a self-extracting `.exe` (issue #74) failed with "Error creating
process": its runner, `GameMaker C++ Core Runner`, has a writable shared section `.mydata` at
0xa71000, and Wine maps such a section `MAP_SHARED` from wineserver's shared-section file. That
needs whole host pages. On Apple silicon a host page is 16 KB, and 0xa71000 shares its host page
with the end of `.data`, so `map_file_into_view` refused ("unaligned shared mapping") and the
image did not load. Any image or DLL with a writable shared section whose address, or whose
offset in the shared-section file, is not a multiple of 16 KB failed the same way.

Wine patch 0035 maps such a section as a private copy, with a FIXME in the log, and keeps the
real shared mapping wherever the section lines up with host pages. One process sees exactly
what Windows gives it. Two instances of the image do not share the section's data: a second
one starts from the section's initial contents. A correct general answer is not possible at
16 KB pages, since the host page also holds the neighbouring section's private data and the
image's code addresses the section where it is. Sharing the whole host page would leak that
private data between instances, which is worse.

`tests/win/shared-section.c` covers both: built at 4 KB section alignment it loads, reads and
writes its section, and a second instance sees the initial value; built at 16 KB alignment the
second instance sees the first one's write. Linked with `.idata` merged into the section, the import table lies
inside it (`-Xlink=-merge:.idata=.shr`); the private copy skips the private remapping of the import
directory that only a shared mapping needs, whose host-page rounding would otherwise start before
the section and read from the wrong place in the shared-section file. All pass as 32-bit and
64-bit programs, from a folder with a space in its path; main fails to load the 4 KB build. ROAM's runner now loads and asks for a Direct3D 9Ex
device, which mtld3d does not implement yet ("Failed to create Direct3D 9ex device"). With
`HADRON_D3D9=wined3d` (Wine's D3D9 on Zink) the game plays, at a somewhat low frame rate that
got much worse after switching to another app and back (2026-10-16).

Once in five fresh prefixes during this testing, wineboot's 32-bit `Wow64Install` step hung
while a test program ran at the same time; four further fresh prefixes, three of them with
the same sequence, did not. No image loaded by that step has a shared section, so it is
unlikely to involve this patch, but it is recorded here in case it turns up again.

## Game Mode never sees a Hadron game (#44, open)

macOS turns Game Mode on for an app that is declared a game (`LSApplicationCategoryType` a games
category, `LSSupportsGameMode`), runs full screen and is in front (issue #54). Hadron's per-game
bundles (`scripts/play`) declared neither; they now declare both. That alone does not make a game
eligible: `gamepolicyd` follows processes through RunningBoard, and RunningBoard only knows a
process as an app when LaunchServices started it. Hadron starts a game by exec'ing the loader
through the bundle's link, from Steam's tool and the launch scripts, so RunningBoard sees
`anon<wine>`, the same as for any program started from a shell. The same bundle started with
`open` (LaunchServices) is `app<application.com.broyojo.hadron...>` instead. That identity is the
first process's only: a game runs as a child process `hadron-steam.exe` starts, and that child,
which owns the game's window, is `anon<wine>` either way (2026-10-17, with
`tests/mac/game-mode-probe.sh`, which runs `tests/win/fsmode.c` full screen through
`hadron-steam.exe` both ways, from the same clean environment, and reports the identity of the
process whose executable is the program).

Identity and the games category are not enough either. Started directly, so that the window's
own process was the app, the program got its window in front, full screen over the built-in
display, and Game Mode stayed off; also without `LSUIElement`, which only made the bundle a
regular app ("Hadron Loader" in front). What is left is full screen itself: Hadron's is a
borderless window over the display, not a full-screen Space (#72), and macOS likely counts only
the latter. Not tried: putting the window in a Space, which needs Accessibility permission to
toggle (or #72). If that turns Game Mode on, two more changes follow: starting games through
LaunchServices, and making the process that owns the window the one LaunchServices started,
which `hadron-steam.exe` starting the game as a child does not allow as it is. LaunchServices
also changes the plumbing: the environment goes through `open --env`, output through
`--stdout`/`--stderr`, and Steam's process tracking and Stop no longer reach the game's
processes as children, so `scripts/steam-run` has to wait for and stop them itself.

## Native resolution on Retina displays (#45)

A game used to see a Retina display at its size in points, 1512×982 for a MacBook's built-in
3024×1964 panel, and macOS scaled its picture up 2× (issue #71). Windows shows a high-density
display at its pixels and lets a game pick a lower mode, so Hadron does too: Wine's Mac driver has
a Retina mode, read from the `RetinaMode` value of `HKCU\Software\Wine\Mac Driver`, and Wine patch
0036 makes it the default. A game that draws at the desktop's size now draws four times the pixels;
its own resolution setting goes back to 1512×982 or lower, and MetalFX upscaling (Direct3D 10 and
11) is another way back. `RetinaMode=n` in a prefix's registry still gives points.

Wine requires every process of a prefix to agree on the mode, which is why it is not a per-game
setting. A first version (`HADRON_RETINA=1` in a game's launch options) needed the launchers to
decide the mode for a whole Wine session and record it in the prefix, and still came out in points
for Teardown: Steam runs a helper (`iscriptevaluator.exe`) in the prefix just before the game,
without the game's launch options, and the game joined its session. A fixed default has none of
that.

With it, `tests/win/display-report.c` reports the built-in display as 3024×1964 everywhere a game
looks (monitor rectangle, current mode, mode list up to 3024×1964, `SM_CXSCREEN`), against 1512×982
with `RetinaMode=n`. `HORZRES` reported 6048: winemac doubled the size win32u returns, a 2018 change
from when that size was in points, which it no longer is in Retina mode (upstream too). Wine patch
0038 drops the doubling (upstream since Wine 11.22, d9590c210a; dropped from the queue, #73). The triangle tests for D3D9 (mtld3d), D3D11 (DXMT) and OpenGL (Zink) run
in both modes at 120 fps (2026-10-17). A windowed game is half as
large on screen as before, since its pixels are now the display's.

A game's own cursor was half as large too (issue #98): winemac made the Mac cursor from its image
at half its pixel size in points, as for windows. Wine patch 0037 makes a cursor cover a point for
each of its pixels, as the Mac's own cursors and every cursor without Retina mode do; macOS scales
it up on the display. `tests/win/cursor-size.c` sets a 32×32 cursor with its hot spot at (5,9) and
`tests/mac/nscursor-log.m` logs the NSCursor made from it: 16×16 points with the hot spot at
(2.5,4.5) before, 32×32 at (5,9) with the patch (2026-10-20). Wine still reports 96 DPI in Retina
mode; reporting 192 (200% scaling, what Windows would use on such a panel) would change how every
DPI-aware program sizes its interface, and is not done.

## Windows programs that are not on Steam (#46)

Hadron ran only what Steam started (issue #75). `scripts/program-run <program.exe>` now runs any
Windows program, and Hadron.app does it for an `.exe` opened with it (Open With, a drop on its
icon, File, Open a Windows Program…) and for `hadron run`. It goes through `scripts/steam-run`
with `HADRON_PROGRAM=1` rather than a launcher of its own, so a program gets what a game gets: the
runtime copy (an installed app's build, as for a Steam launch), a prefix made and updated by the
same code, the profile layout, logs and the watchdog. In that mode `steam-run` skips what asks
Steam for something (NotProton's activation request, Steam's shortcut icons) and `scripts/play`
neither needs Mac Steam nor loads the Steam bridge. All such programs share one prefix,
`~/Library/Application Support/Hadron/programs/pfx`, so an installer and the program it installs
meet there; each program gets its own Dock bundle (`program-<hash of its path>`).

A program is not a game, and program mode differs from a Steam launch where that matters: the
program starts by itself, not through `hadron-steam.exe`, so nothing registers a running Steam
in the prefix, and gets none of Steam's variables (`SteamAppId` and the rest); its arguments are its own, not settings (`FOO=bar` reaches it); `steam-run` waits
for it alone, not for the whole shared prefix, returns its exit status, and on Ctrl-C or Stop
ends that program's own process, not the prefix's whole session; when it returns while what it
started still runs (a launcher, an installer), a watchdog stays with the prefix's Wine session; it logs to a file
only when the app starts it, so `hadron run` keeps a console program's output in the terminal;
a program installed in the prefix starts from its `C:` path; and a lock on the prefix keeps two
programs opened together on the first launch from both making it (also for Steam launches).

The app declares `com.microsoft.windows-executable` (the system's type for `.exe`) at rank
Alternate: it shows up under Open With without taking `.exe` files over. `.msi` has no system
type and is left out. Tested 2026-10-17 with `tests/win/hello.c`: from a checkout
(`scripts/program-run`), from an app build with `hadron run`, and by opening the `.exe` with that
app through LaunchServices; each made or reused the programs prefix and ran the program from a
runtime copy. A test program that prints its path, arguments and Steam's registered process, and
exits with 7: arguments `FOO=bar` and `two words` intact, no Steam process, status 7, and
`C:\Program Files\Test\args.exe` when copied into the prefix; a second program returned after
1 s while another kept running; two programs opened together on a fresh prefix both ran, and the
prefix was made once; two programs from one folder ran side by side, each with its bundle; a
launcher that starts a 20-second program and exits returned in 2 s, and the watchdog that took
over logged the program to its end and then ended too. Not done: remembering programs once installed (an installed program is found in
the prefix's `drive_c` for now), and adding them to Steam as non-Steam games.

## What a shader compile costs on KosmicKrisp (#47, for issue #84)

Ready or Not on Direct3D 12 created pipelines for ten minutes without reaching its menu (issue
#84), with a worker inside Metal's compiler while the game waited. Two parts of that path could
be checked without the game, on an M2 Pro (12 cores) with macOS 27, on 2026-10-20.

**Metal compiles in parallel, and nothing in KosmicKrisp serializes it.** KosmicKrisp makes one
`MTL4Compiler` per Metal device, shared by its Vulkan devices, and compiles each pipeline (a
library from MSL, then the pipeline state) on the thread that creates it, with no lock around
the compile. `tests/mac/metal-compile-concurrency.m` compiles that way: kernels of about 800
lines of dependent math, each run's sources different so that Metal's shader cache has none of
them. One kernel took 1.3 to 1.5 s alone. 48 of them took 72 s from one thread, 26 s from four,
16 s from eight and 14 s from twelve. `MTLDevice.shouldMaximizeConcurrentCompilation`, which is
off by default and set by none of KosmicKrisp, DXMT and mtld3d, changes nothing here: the
device reports 12 concurrent compile tasks either way, and 24 kernels from twelve threads took
8.3 and 6.6 s with it off, 8.4 and 6.5 s with it on, in alternating runs. So the time a game
waits is the number of pipelines it compiles times Metal's time for each, divided by the
threads it compiles from.

**Mesa's own checks are a small part.** Mesa is built `--buildtype=debugoptimized`
(`scripts/build-vulkan.sh`), without `NDEBUG`, so it validates every shader after every
compiler pass (`nir_validate_shader`), and its asserts are on. A `sample` of one Vulkan CTS
process running a quarter of the GLSL tests, 20 s, with Mesa's shader cache off: 300 samples in
KosmicKrisp's own code, of which 100 (a third) in validation; most of the process's time was
threads waiting on Metal's compiler service. With `NIR_DEBUG=novalidate` none were in
validation. Whole CTS runs could not show a difference: the GLSL quarter took 111, 91, 76, 66
and 61 s in five runs that alternated validation on and off, faster with each run whatever the
setting. A release build of Mesa would take about a third off KosmicKrisp's own compile time,
which is small next to Metal's compiler. It would also stop Mesa printing OpenGL errors by
default (Car Park Capital prints one per draw, issue #58), but it changes the drivers the
conformance results were taken with, so it waited until they could be run again.

**Mesa is now built as a release** (2026-12-08). KosmicKrisp and Zink were built twice from the
same source, `debugoptimized` and `release` with `NDEBUG`, and run side by side on the mini:

| Suite | Debug | Release |
|---|---|---|
| Vulkan CTS, one case in 20 (162,719) | 877 s | 649 s |
| OpenGL ES 2 on Zink | 14,312 pass, 59 s | 14,312 pass, 54 s |
| OpenGL ES 3 on Zink | 42,494 pass | 42,494 pass |
| OpenGL ES 3.1 on Zink | 35,076 pass, 2 fail, 360 s | the same, 303 s |
| vkd3d-proton, 585 tests (#259's DLLs) | 54 failing | the same 54 |

The ES results are the same test for test. In the Vulkan sample, every case that did not pass in
either run was run three times more with each build: the same 12 never pass with either, and
the rest pass or fail by chance with both. In vkd3d-proton, two failures change kind: the sparse
feedback tests that hit an assertion in KosmicKrisp's MSL backend abort the process with the
debug build, and with the release build the shader fails to compile and the pipeline is not
created. The tile remap tests miss a different number of values in each run with either build
(the open remap ordering problem).

**Still to find out for #84**, with the game: how many pipelines it creates at start, from how
many threads, and whether a second start is fast.

## Top-down allocations took the memory below 4 GB (fixed, #48, issue #105)

BELOW crashed at startup in 0.3.1 (issue #105, reported with a trace and a candidate fix). Its
LuaJIT asks for 128 MB below 2 GB (`NtAllocateVirtualMemory` with `ZeroBits` 1), gets nothing, and
the game reads through the null state it returns. The memory below 4 GB was gone because Wine put
large `MEM_TOP_DOWN` reservations there.

Windows gives a top-down allocation the highest free address. Wine first looks in its reserved
areas, highest first: the top-down area at 0x7ffff0000000 (208 MB on this Mac, up to the host's
limit) and then the low area the loader claims, 64 KB to 4 GB (Wine patch 0008). A request that
does not fit the top-down area therefore lands just below 4 GB, while the free space between 4 GB
and the top-down area is never tried. FEX makes such requests in every x64 process: rpmalloc, its
JIT code buffers and its call-return stacks are all top-down. The code is the same in upstream Wine
on Linux, where the low area is about 1.6 GB.

`tests/win/top-down-low-memory.c` reserves eight 512 MB blocks top-down. On main's Wine the first
four landed at 0x8f000000, 0x5ffe0000, 0x3ffe0000 and 0x1ffe0000; the next four above 4 GB. Wine
patch 0040 tries the range above 4 GB first, the reserved areas and then the free space, for a
top-down request that may go there, and only then the whole range: all eight land between
0x7ffd9f000000 and 0x7ffe9f000000. A top-down request bounded below 4 GB (`VirtualAlloc2` with
`HighestEndingAddress`) is still placed there, and 32-bit programs, whose bound is 2 or 4 GB, are
unchanged. The reporter's own fix, a 4 GB floor for unbounded top-down requests, moved the same
reservations and got BELOW to its menu. Wine 11.22's rework of the reserved areas gives top-down
requests a range of their own that grows downward, and the patch left the queue (#73).

Checked with the change, on an M2 Pro: the decommit tests of #42 as 32- and 64-bit programs,
`shared-section` (#43), `hello` in all three architectures, `bench`, `d3d11tri` and `d3d9tri`.
Creating a thread, which makes FEX reserve its stacks top-down, took 0.05 to 0.09 ms on both
builds, and 0.15 to 0.21 ms on both with the top-down area filled (one first thread 0.74 ms on the
new one) (`tests/win/thread-allocation.c`).

## RtlIsEcCode faulted on addresses above the user space (fixed, #49, issue #95)

Hogwarts Legacy (issue #95, from a reporter who runs Hadron's Wine from their own launcher) stopped
before its window with 2,490 nested access violations and then a stack overflow. Its main thread
jumps to 0xffff0001, which may be deliberate, and while Wine dispatches that exception the unwinder
asks `RtlIsEcCode` whether a value it took for a return address, 0x24f24f0d7007e400, is ARM64EC
code. `RtlIsEcCode` indexes the process's EC bitmap with any value, so it read far past the bitmap;
that fault was dispatched the same way, and so on.

The bitmap has one bit per 4 KB page up to Wine's address space limit, rounded up to a host page.
`tests/win/is-ec-code.c` calls `RtlIsEcCode` from an x64 program: on main's Wine it answers for
0x7ffffffff000 and faults at 1 << 47, at 0x7ffff0000000, the first byte after the bitmap. Wine
patch 0038 sizes the bitmap for the whole 47-bit user space whatever the host's limit (4 GB of
address space, as before on this Mac) and has `RtlIsEcCode` return FALSE above it; the test then
passes for 1 << 47, the value from the report and all bits set. Whether Hogwarts Legacy gets
further with this is not known yet: the reporter has to try it. The first problem in #95, the
game's executable failing to load at its fixed base when macOS's allocator happens to sit there, is
separate and still open.

## A game's first launch deleted the Cloud saves Steam had just synced (fixed, #50, issue #113)

Mewgenics and Rusted Moss started with empty saves on a Mac that had never run them, while the
same Steam Cloud saves loaded under CrossOver and on a PC (issue #113). Three other games kept
their saves. Steam syncs a game's Cloud files down before it starts the game, into
`compatdata/<id>/pfx/drive_c/users/steamuser` under the names its Cloud rules use (findings #21):
in this Mac's `cloud_log.txt` the "AC Launch, down" sync comes a second before `steam-run`
starts. On a first launch `steam-run` found no prefix there and made one, deleting the folder
first, saves and all. A game with an install script has its prefix made earlier, by the
script's run, which is why Car Park Capital kept its saves; games that keep theirs through
Steam's own storage API are not affected.

`steam-run` now copies the `drive_c/users` it finds in a folder that is not a prefix yet to
`compatdata/<id>/.hadron-steam-files`, makes the prefix, and copies the files back while it lays
out the profile: after Wine's links to the Mac's folders become real folders and before the
XP-era aliases are made, since `cp` does not follow a link at its destination. The aliases'
merge then moves "Local Settings/Application Data" and the rest into the modern folders. Only
`users` is kept, without links (Steam writes neither `windows` nor links; a prefix that was never
finished has both). Files kept by a launch whose prefix then failed stay in the holding folder,
and a later sync goes over them. If the files cannot be put back, the launch stops with an error
and leaves them there, rather than starting the game without them; the next launch tries again.
`tests/mac/test-cloud-first-launch.sh` runs three cases. A first launch with five saves where
Steam would put them (under the XP-era names, in `Saved Games` and in `AppData/LocalLow`): with
main's `steam-run` all five are gone, with this one all five are there under both names. A sync
after a failed first launch: the newer file wins and the kept one stays. Files that cannot go
back: the launch stops, the files are kept, and the profile is not marked done. Not checked yet:
a real first launch from Steam, and whether Steam downloads the files again for a player whose
first launch already lost them.

## Wine started on its own used Apple's OpenGL 4.1 (fixed, #51, issue #112)

Unvanquished showed nothing in a window (issue #112) when its reporter started it with the
runtime's `dist/bin/wine`. Hadron chooses its renderers in `scripts/play`, through the environment:
`WINE_MAC_OPENGL=egl`, Mesa's libEGL on the library path, `MESA_LOADER_DRIVER_OVERRIDE=zink`
and `VK_DRIVER_FILES` for KosmicKrisp. Wine started without them failed to load libEGL and the
Vulkan loader and fell back to Apple's OpenGL 4.1, which Hadron does not otherwise use. On an
M2 Pro the windowed game drew a black frame there; through `scripts/program-run` it reached its
menu, windowed and fullscreen.

Wine patch 0040 makes the loader set the same defaults when `WINE_MAC_OPENGL` is unset and the
runtime's Zink is next to it, then start again, since dyld reads `DYLD_FALLBACK_LIBRARY_PATH` only
when a process starts. Settings already in the environment are kept, so launches through `play`,
which sets them all, do not start again. Those that do: `wine` run by hand, `scripts/wine-run`,
and the `wineboot` runs in `scripts/steam-run`. With it, Unvanquished started from bare `wine` in
a clean environment and a new prefix gets `zink Vulkan 1.4 (Apple M2 Pro (MESA_KOSMICKRISP))` and
shows its menu in a window.

## Letter keys went to the input method with a second keyboard layout (fixed, #52, issue #111)

In Unvanquished (SDL3) WASD did nothing while the arrow keys and Ctrl worked and the console took
every letter (issue #111). Its reporter's log has `Aliased keyboard layout not yet implemented`:
the active macOS input source had an HKL with the high bit set. The Mac driver gives a second
keyboard layout of a language (French and French - PC, U.S. and ABC) the layout id `0xf000 | n`,
and an input source that is not a keyboard layout `0xe000 | n`.

imm32 took every layout id with `0xe000` set for an IME, the second-layout ids too. With an IME
active, Wine sends each key except the modifiers through it: the window gets `WM_KEYDOWN` with
`VK_PROCESSKEY`, macOS's text input turns a letter into text, and a key it does not use (an
arrow) comes back as a normal `WM_KEYDOWN`. SDL3 drops `VK_PROCESSKEY` keys, and Daemon keeps
SDL's text input on, so the letters arrived only as text. Upstream Wine fixed the test in
a07e981c ("imm32: Do not classify aliased HKLs as IME", 2026-10-01): an IME layout id is
`0xe0xx`. Wine patch 0044 was that commit, until the move to Wine 11.22 (#73).

With one U.S. layout, as on this Mac, nothing changes: Wine answers SDL's keymap questions
correctly (scancode 0x11 is VK 'W' and types `w`, and so on for A, S and D). Not reproduced yet:
it needs a second layout of one language in the Mac's input sources, selected. An input source
that is an input method (`0xe0xx`) is still treated as an IME, as on Windows.

## Geometry Dash with Geode hung or crashed at startup on GD 2.209 (open, #53)

After Geometry Dash updated to 2.209 (about 2026-10-21), Geode 5.11.2 runs in its forward
compatibility mode, and warns that crashes are more likely. On 2026-10-24 about one launch in
four or five stopped before the window: on 0.3.1 one in 8, on the batch for #108 to #119 four in
12, so the batch did not cause it. Without Geode (Wine's own `xinput1_4` instead of Geode's
loader, `WINEDLLOVERRIDES=...;xinput1_4=b`) the game started 15 times in 15.

It stops where Geode installs its hooks, while other threads already run the game's code. Most
launches hang. The main thread waits in FEX without a timeout while holding FEX's
`ThreadCreationMutex` (in `xtajit64.dll`, named from the DLL's symbols); after 60 s Wine reported
another thread waiting for it in FEX's self-modifying code handler (`ResetToConsistentStateImpl`).
A few launches crash: a thread jumps to a garbage address from FEX's own stack, and Wine cannot
dispatch the exception. FEX's ARM64EC frontend takes `ThreadCreationMutex` and its code
invalidation lock in both orders: `NotifyMemoryFree` and the other memory notifications take
`ThreadCreationMutex` and then invalidate, while `CompileBlock` holds the invalidation lock and
its `NtProtectVirtualMemory` reaches `NotifyMemoryProtect`. Whether that is the hang was not
shown; a build that recorded every lock holder stopped hanging, one that only reported waits
over 5 s hung no more and reported none. Upstream FEX's two `CheckCall` fixes (`4dbb046d6`,
`3a2b1c0b4`) are real but cannot cause this here: the bound's upper half is padding in our
build.

The pipe that `scripts/logcap` gives a game's output was suspected first and is not the cause:
test runtimes whose `dist` linked to the checkout's had joined the checkout's Wine and run its
scripts (steam-run follows the Wine already in the prefix). Geode is disabled on the test Mac
(its `XInput1_4.dll` renamed) until it supports 2.209; if launches still hang then, FEX's lock
order is the place to start.

On 0.4.0, with Geode 6.0.0, about one start in ten fails, as an exit from a thread in FEX's
dispatcher. #80 reproduces both failures without the game and fixes three races in FEX: the hang is
a fault in a compilation, on a lookup cache whose range another thread's exit had unmarked, waiting
for `ThreadCreationMutex` while a memory notification holds it. With those the game still failed 3
starts in 30, as a native branch to a non-code address from FEX's JIT; #80 has what that is and
one cause of it, a branch to address 0. With that fixed too, 2 in 30 failed, one as a native branch
to the start of an x86 function in Geode.dll; its cause is open (#80).

## A mode whose size shares no factor with the screen's aborted the game (fixed, #54)

Teardown, opened on a Sidecar iPad (2628×1970), stopped as it resized its swapchain to 1025×768:
`Assertion failed: (num / d < 65536), function make_ratio, file sysparams.c, line 330`, then
"unable to dispatch exception" as the abort reached a FEX thread. win32u's `monitor_get_dpi`
scales the DPI by the screen's physical size over the current mode's, as a fraction in a
`struct ratio`, whose terms are 16 bits (it is part of the wineserver protocol). With Hadron's
emulated mode changes the two sizes are arbitrary: 96 × 2628 / 1025 and, on a MacBook's
3024×1964 panel, 96 × 1964 / 665 for its listed 1024×665 mode have no common factor, the terms do
not fit, and `make_ratio` asserted. Retina mode, in which the physical size is in pixels, doubles
the numerator and makes it likelier. Upstream Wine has the same code.

Wine patch 0041 makes `make_ratio` return the closest fraction whose terms fit, from the
continued fraction (the last convergent or the largest semiconvergent that fits, whichever is
closer), and keeps the exact fraction whenever it fits. Over 2,424 combinations of DPI, screen
and mode width it matched a brute-force search for the best such fraction every time; the worst
relative error was 7.3 × 10⁻⁶, about 0.02 pixels on a 3024-pixel coordinate. The numerator's bound
is what limits it: for a factor near 283 the denominator can be at most about 231.
`tests/win/odd-mode-dpi.c` sets every mode each display lists, asks for its raw DPI and opens a
window of the mode's size. On main it aborts at 1024×665 on the built-in display; with the patch
all 243 modes on both displays, the iPad's 1025×768 among them, give a window of the right size.

## A game's prefix kept the mtld3d it was made with (fixed, #55)

mtld3d is not a Wine builtin: `scripts/mtld3d-prefix enable` copies its `d3d9.dll` (32-bit and
ARM64X) and its `mtld3d.dll` markers into the prefix, and `steam-run` did that once, when it made
the prefix. Nothing copied them again, so a game's prefix kept the mtld3d of the build that made
it: on 2026-10-24 Portal 2's held a build from 2026-09-30, and every mtld3d fix since, those in
0.3.0 and 0.3.1 included, had never reached it or any game launched before them. It came up while
testing an mtld3d update, whose games ran the old copies.

`scripts/play` now brings the copies up to the runtime's on every launch that uses mtld3d, the
way it already keeps `lsteamclient.dll` and `winemetal.dll`: a file is copied only when it
differs, under a new name renamed over the old one, so launches that share a prefix never load
a half-written DLL. `HADRON_D3D9=wined3d` leaves them alone. `tests/mac/test-mtld3d-refresh.sh`
makes a prefix's copies stale, starts a program through `play`, and compares: main's `play`
leaves all four stale, this one replaces all four.

## A fixed-base executable failed to load a third of the time (fixed, #56, issue #95)

Hogwarts Legacy's `HogwartsLegacy.exe` (issue #95) has no relocations: it maps at 0x140000000-
0x15bcc2000 or not at all, and it often failed with `c0000018`, STATUS_CONFLICTING_ADDRESSES. The
reporter found why. Before `main()` runs, macOS libmalloc maps a 16 KiB metadata region at a
random 2 MiB-aligned address between about 0x11c600000 and 0x15be00000, and Hadron's loader
reserves only the memory below 4 GB (`low_reserve`, from the page zero). ntdll names the image's
range to the new process in `WINEPRELOADRESERVE`; on Linux the preloader reserves it before libc
runs, but on arm64 macOS nothing runs that early. `tests/win/fixed-base.c` builds an executable
with the same base and size and no relocations: on main it failed 11 of 30 direct starts.

Wine patch 0042, the reporter's approach moved into the loader: before anything else, `main()`
looks up the range with `mach_vm_region` and, while something is in it, starts the loader again
(at most 32 times), which draws new placements. The range is not reserved, as the reporter
pointed out: a reserved area there would be taken by the top-down allocations made before the
image is mapped (the first thread's data, the ARM64EC code map). With it the test executable
loaded 30 of 30 direct starts and 40 of 40 as a child, the way the game's bootstrap starts it.
Upstream Wine's rework of the reserved areas (#120) may offer a fuller fix at the next rebase. The
report's minor case, an x64 `infinst.exe` with base 0x100000000 from DirectX's June 2010
redistributable, is not covered: its range starts at 4 GB, in the part of the page zero the loader
left (fixed in #75).

## Depth bounds before Apple family 10 (fixed, #57, issue #128)

Metal has a depth bounds test only on Apple GPU family 10 (`setDepthTestMinBound:maxBound:`), so
KosmicKrisp reported `depthBounds` there only. DOOM (2016) asks for it and will not create its
device without it (#128), and vkd3d-proton tells a D3D12 game the test is missing and fails a
pipeline that asks for it anyway with `E_INVALIDARG`. Mesa patch 0076 implements the test
on the earlier families and reports the feature on all of them.

The test needs the depth already stored in the attachment, which an Apple GPU keeps in tile
memory during a render pass. Before a draw with the test on, the driver ends the render pass, so
that the depth is stored, and starts it again; the fragment shader then reads the depth of each
sample through the attachment's input view and drops the samples outside the bounds (a discard
when none is left, the sample mask otherwise, ANDed with any mask the shader writes). A draw that
writes depth reads a copy made just before it instead of the attachment it writes. Draws in a row
that write no depth share one break: the pass is ended again only after a draw has written depth,
or at the start of the rendering, whose load-op clear is not in memory yet.

The test lives in a variant of the fragment shader, not in the shader itself. With it in every
shader whose pipeline may use it, a benchmark of 200 opaque full-screen layers drawn back to
front took 75 ms a frame where it took 1.15 ms: a discard turns off hidden surface removal, so
every layer is shaded. Zink makes the test's enable dynamic in every pipeline, so every OpenGL
game would have paid that. The variant is built like the one that counts fragment shader
invocations for statistics queries (patch 0013, which 0076 generalises to the combinations of
the two): its MSL is made with the shader, its Metal pipeline at the first draw that needs it.
With it the benchmark takes 1.20 ms with the enable dynamic.

A shader with early fragment tests gets a variant without them: the depth and stencil would be
written before the shader runs, and its discard could not take that back. Running the tests late
gives the same result unless the shader writes memory, which it would then do for fragments that
fail the depth or stencil test. So a shader that has early tests and writes memory gets no
variant, and the bounds test is not applied to it. The variant for a statistics query is lowered
for the bounds test before the invocation counter is added: the counter turns early tests on for
a shader that has no discard and writes no depth, stencil or sample mask, which the bounds test
then could not cut (found by the Codex review of #140; the test then drew every sample and wrote
depth outside the bounds). With both changes the depth, stencil, multisample, dynamic state,
fragment operation, statistics query and depth bounds lists give 50,229 pass, 0 fail and the two
warnings they gave before.

Left out, and not reported anywhere as done: the shader with early tests that writes memory
above; and a draw that writes depth and overlaps itself tests its later triangles against the
depth from before the draw, not against what its earlier triangles wrote (only reading the depth
in tile memory, which Metal does not offer, would give that). Its cost, to profile in a game: a break
stores and reloads every attachment of the pass, a draw that writes depth copies the depth
attachment, and the first draw with the test on in a pipeline waits for a Metal compile.

Checked with the Vulkan CTS: every depth bounds test that runs passes (3,821 in the lists that
name depth bounds, which ran 1,844 before; the rest need formats Metal lacks, mesh shaders,
pipeline libraries or shader objects), and so do 50,226 depth, stencil, multisample, extended
dynamic state, fragment operation and statistics query tests, and a one-in-ten sample of the
whole must-pass list (67,041 pass, nothing new beside `vk-full-r4`). OpenGL 4.6 on Zink, which
now sees the feature, gives what `gl46-r13` gave: 15,304 pass, the one known failure (fragment
input components) and one warning. The CTS has no depth bounds
test on a multisampled image; `tests/mac/vk-depth-bounds-msaa.sh` is one, with depth that
differs per sample, a draw that writes depth, a shader that writes its own sample mask, a draw
made before the depth is stored, a draw that writes depth inside a statistics query and one from
a shader with early fragment tests, a probe of the depth each case leaves, and the same pipelines
loaded from a pipeline cache. It found
that the MSL backend ignored the sample index of a multisampled image load (every sample read
sample 0; the driver offers no multisampled storage images, so nothing reached it before), and
the test reads through a texture fetch instead.

## A buffer descriptor whose range ran past its buffer aborted DOOM (fixed, #58, issue #128)

With depth bounds reported (#57), DOOM (2016) gets past device creation and then stops on an
assertion in Mesa, `range + offset <= buffer->size` (`vk_buffer.h`). It writes uniform buffer
descriptors with a range of 64 KB on buffers of 49,152 and 65,520 bytes (issue #128, found by
tracing its descriptor writes). That is invalid (VUID-VkDescriptorBufferInfo-range-00342), so
Vulkan leaves the result undefined; the game runs on Windows drivers, and on Linux, where Mesa is
built with its assertions off and the drivers use the range as given. Hadron's Mesa is built with
them on (`--buildtype=debugoptimized`, #47), so the game aborts.

Turning the assertions off would only trade the abort for reads of other memory: with the range
as given, KosmicKrisp's bounds checks let the shader read past the buffer into whatever is
allocated after it. Mesa patch 0077 clamps the range of a buffer descriptor (and of a transform
feedback buffer) to the part of the buffer from its offset, so that a read past the buffer's end
is out of bounds and is handled as any other one: zero with robust buffer access, nothing outside
the buffer without it. A valid range is unchanged.

`tests/mac/vk-ubo-range-past-end.sh` writes descriptors as DOOM does, plain and dynamic, with a
buffer filled with a marker right after the small one, and reads inside and past the end with
robustBufferAccess2 on. The installed driver aborts on the assertion; with the clamp every read
inside sees the buffer's data and every read past the end sees zero; with the range kept and no
assertion, the reads past the end see the next buffer's marker. A third of the Vulkan CTS lists for
robustness, uniform buffers, transform feedback and descriptor binding passes with the clamp:
52,804 pass, none fail.

## DOOM's memory grew to 30 GB from depth bounds copies (fixed, #62, issue #128)

On 0.3.2, loading a level of DOOM (2016) on an M1 Max grew its footprint to about 30 GB, until the
watchdog stopped it (issue #128, found and traced by its reporter). The cause is #57's emulation:
a draw that writes depth with the bounds test on reads a copy of the depth attachment, and each
copy is a new buffer the size of the whole image plane (every level and layer), kept until the
command buffer is reset. DOOM draws that way with bounds [0, 1], thousands of times a frame.

Without `VK_EXT_depth_range_unrestricted` every defined value a depth attachment can hold is in
[0, 1]: the reporter checked the specification's chapters on fragment depth, clears and copies,
where values outside [0, 1] are either clamped, not allowed, or leave the result undefined. So
bounds that cover [0, 1] cannot reject a sample, and Mesa patch 0078 skips the emulation for them: no break of the render pass, no copy, no
shader variant. Depth written by such a draw still counts as changed, so a later draw with
narrower bounds reads it from memory again. The reporter's version of the same check held DOOM at
6.4 GB in the scene that grew to 30 GB.

`tests/mac/vk-depth-bounds-memory.sh` records 128 such draws on a 1024×1024 depth buffer and then
checks bounds of [0.4, 0.6] (which must draw) and [0.6, 0.9] (which must not). With the 0.3.2
driver the process grew by 597 MB, with 0078 by 18 MB; both draw correctly. The 26,830 depth
bounds cases of the Vulkan CTS give the same 1,986 pass and 24,844 not supported with and without
it, case for case, and `tests/mac/vk-depth-bounds-msaa.sh` passes.

Left open: a draw that writes depth with narrower bounds still copies the whole plane every
time. Copying only the view's level and layers, and reusing one copy per depth image in a command
buffer, would bound it; no game is known to draw that way yet.

## A game that restarts into another executable lost Steam (fixed, #59, issue #128)

DOOM (2016) started from Steam with the Vulkan renderer runs `DOOMx64.exe`, which starts
`DOOMx64vk.exe` and exits. The second one then failed to initialise Steam (issue #128, where
starting `DOOMx64vk.exe` directly worked around it). `hadron-steam.exe` registers itself as the
running Steam process (`HKCU\Software\Valve\Steam\ActiveProcess\pid`), which is how `steam_api`
decides that Steam runs, starts the game and waited for that one process: when it exited,
`hadron-steam.exe` wrote 0 there and exited too, so the game's own child found no Steam.
`steam-run` already waits for the whole Wine session, so Steam still showed the game running.

`hadron-steam.exe` starts the game in a job now and stays registered until no process of the job
is left; the exit status is still the first process's. Wine puts a process in its parent's job,
and that includes Wine's desktop process, `explorer.exe`, which the first process to make a
window starts: in the job it kept `hadron-steam.exe` waiting 5 s after the game had gone (9 s
in all where 3.8 s is the game's own time), and would keep it as long as anything in the prefix
had a window. So `hadron-steam.exe` starts the desktop itself first, outside the job.
`services.exe`, and the services it starts, come from the first process of a Wine session, which
is `hadron-steam.exe` before the job exists.

`tests/win/steam-relaunch.c` is a game that starts itself again and exits; the second process
checks the registered Steam process the way `steam_api` does, at once and a second later, with
a window up. With the old `hadron-steam.exe` it finds pid 0; with the new one it finds the
launcher running, the launcher returns when the second process has exited (3.8 s), and the Wine
session ends at once after it.

## Mouselook turned twice as fast in Retina mode (fixed, #61, issue #131)

Since 0.3.1 made Retina mode the default (#45), games that capture the mouse to look around
turned about twice as fast for the same hand movement; menus and the visible cursor were as
before. Raw input (`WM_INPUT`, which mouselook reads: Portal 2 has `m_rawinput 1`, Wine's
DirectInput mouse is built on it) took its movement from the cursor's position: wineserver
reports the difference between the new position and the last as the raw movement, unless the
driver sends the raw movement itself. The cursor's position is in pixels in Retina mode, so a
point the Mac's pointer moved became two counts of raw input. On Windows raw input is the
device's movement and does not depend on the display's pixel density. Wine's X11 and Wayland
drivers already send it separately (`SEND_HWMSG_RAWINPUT`); winemac did not.

Wine patch 0043 sends it in points, separately from the cursor, which stays in pixels and under
the Mac's pointer. A first version took it from the events' deltas, and Portal 2's view snapped
back with every move: the game puts the cursor back in the middle after each movement, and the
deltas of the first event after `CGWarpMouseCursorPosition` include the warp (the comment in
`cocoa_cursorclipping.m` says so; its event tap cancels the warps it makes itself). The patch
takes the movement from the events' locations instead, starting again where a warp put the
cursor, which is what raw input did before 0.3.1 at point scale; while the cursor is pinned at
the edge of its clip rect or the desktop, from the deltas, as the cursor's own relative moves
are. Mouse movement over windows of other programs is not counted; on Windows it would be, for
a program that asked for raw input in the background. Movement that is in Wine's event queue
when a program sets the cursor's position is dropped with the queued events, as before.

A game that reads mouselook from the cursor's position rather than raw input, putting the cursor
back and measuring how far it moved, still gets pixels, twice as many as before in Retina mode.
Changing that would mean moving Wine's cursor by a pixel for each point while such a game holds
it, which halves the cursor's visible speed and needs a way to tell when a game does it.

With the patch, mouselook in Portal 2 from Steam "seems more normal", and is good in Subnautica
(Unity) (2026-10-26, owner's runs); with the first version Portal 2's view snapped back. No
automated test: mouse events that a command-line tool posts (`CGEventPost` at
`kCGHIDEventTap`, or `CGEventPostToPid`) moved the pointer, and a posted click activated the
test program, but winemac got none of them, neither the moves nor the click (`+cursor` traced
no `macdrv_mouse_moved` or `macdrv_mouse_button`). Why was not found.

## Fullscreen at a mode of another shape than the screen's was not letterboxed (fixed, #66, issue #137)

A game in exclusive fullscreen at 1280×720 on a MacBook's 3024×1964 panel (16:9 on a 1.54 screen)
should look as it does on Windows: the picture scaled to fit, 3024×1701 pixels, centered, black
above and below, nothing else. Through Wine's d3d9 (wined3d on Zink) and DXMT's D3D11 alike, as #136
found with mtld3d 0.15, the picture was cut off at the bottom, rows 132 to 1699 of the window (1568 of
1701), under a black bar 264 rows tall, and the 132 rows above it showed the window's own GDI
surface. At 1024×768 (pillarboxed) the picture began at column 406 instead of 203: a bar of
twice the width covered its left side.

win32u does its part. A window with a present rect (`D3DKMT_ESCAPE_SET_PRESENT_RECT_WINE`, which
wined3d, DXMT and DXVK set on entering exclusive fullscreen), or any borderless window covering the
monitor, reaches the driver with its visible rect as the whole screen and its window and client
rects as the mode scaled to fit (`map_window_rects_virt_to_raw`), and win32u places client surfaces
in the client rect. winemac's Cocoa window covers the screen, and the Direct3D view was where it
belonged. Four things in winemac were wrong:

- The black bars (upstream's 2d9a21350e, `-[WineWindow setMask:]`) were given the window rect as it
  is on the desktop, in pixels, and drawn in the window's points: twice as far from the edges as
  they should be in Retina mode, and off by the display's position on any display but the one at
  the desktop's origin.
- They were upside down. They were a `CAShapeLayer` path, and copying the content view layer's
  `geometryFlipped` does not make a path follow it. A native test (a flipped, layer-backed view as
  winemac's) put a path at y 0 to 50 at the bottom of the view; a plain layer framed with
  `-[NSView convertRectToLayer:]` lands where the view's coordinates say. Wine patch 0044 draws the
  bars that way, from the window rect relative to the window, in points.
- They were never taken down: `BOOL fullscreen = swp_flags & WINE_SWP_FULLSCREEN` went into a
  one-bit field, and the flag is bit 31, so the field always held 0 and leaving fullscreen did not
  look like a change. Upside down, the bar left behind was at the bottom of the screen-sized layer,
  outside the smaller window that came back; the right way up it blacked out the top 132 rows of
  d3d11fs's 640×480 window. 0044 stores a boolean, as
  winex11 does.
- The window surface was anchored at the top of the screen. Its scaled surface starts at the
  letterbox's corner and is the letterbox's size (3072×1920 for 3024×1701); the content view's layer
  showed it from the top of the screen, 1964 rows tall. Wine patch 0045 crops it to the letterbox and
  places it there with the layer's `contentsRect`, whose edge pixels, repeated outward past the
  unit square, are under the bars. Since Wine 11.22 the surface is an IOSurface and is not cropped
  (#73).

That left a strip of the window surface beside the picture with Retina mode off: at 1024×768 the
window is 1310 points wide, from 101 to 1411, and the Direct3D view 1309, to 1410. win32u maps the
window's edges one by one (`map_monitor_rect`, rounding each) but placed a client surface by
scaling the present rect's size and adding the mapped origin (`get_client_surface_rects`), which
rounds differently; in Retina mode the same mode gives a surface a pixel wider than the window, under
the bar. Wine patch 0046 maps the present rect's edges as the window's.

Measured on the built-in display, Retina mode on, capturing only the test's own window
(`screencapture -l`) and counting rows and columns of its colour, 2026-11-16;
`tests/mac/picture-bounds.swift` prints the picture's bounds and the black bars around it in such a
capture, and on 2026-11-23 gave the same numbers for d3d9fs and letterbox-gdi at 1280×720. `tests/win/d3d9fs.c`
(wined3d), `tests/win/d3d11fs.c` (DXMT) and `tests/win/letterbox-gdi.c`, which sets the present rect
itself, draws only with GDI and marks the window's top-left quarter. "After" is with 0044 to 0046;
in Retina mode 0046 changes none of these numbers.

| Test | Before | After |
|---|---|---|
| d3d9fs, d3d11fs 1280×720 | picture rows 132–1699; GDI surface 0–131; black 1700–1963 | black 0–131, picture 132–1832 (1701), black 1833–1963 |
| d3d11fs 1920×1080 | | as 1280×720 |
| d3d9fs, d3d11fs 1024×768 | picture columns 406–2821; black 0–405, 2822–3023 | black 0–202, picture 203–2820 (2618), black 2821–3023 |
| letterbox-gdi 1280×720 | surface from row 0, top-anchored; quarter rows 0–848 | quarter columns 0–1509, rows 132–980 (half of 3024×1701, then a blended line) |
| letterbox-gdi 1024×768 | surface columns 406–2687 | quarter columns 203–1510, rows 0–979 |
| 1512×982, 3024×1964 (the screen's shape) | whole window | unchanged |
| d3d11fs back in a window | whole window | whole window (top 132 rows black with 0044's bars and the old flag) |
| d3d11fs 1280×720, Retina mode off | black 0–131, picture 132–1831, black 1832–1963 (the bars, upside down, are alike) | same |
| letterbox-gdi 1280×720, Retina mode off | quarter rows 132–849, surface ends at row 1701 | quarter rows 132–981 |
| letterbox-gdi 1280×720 norect (a borderless popup over the monitor, no present rect) | | black 0–131, picture 132–1832, black 1833–1963: letterboxed like the rest |
| d3d11fs 1024×768, Retina mode off | picture columns 202–2819 | 0044 and 0045: a 2-pixel strip of surface at 2820–2821; with 0046: picture 202–2821 (1310 points), black 0–201, 2822–3023; d3d9fs the same |

The issue also saw the Dock and asked for the displays to be captured. winemac captures no display
for fullscreen at any mode (that is the `CaptureDisplaysForFullscreen` option, off by default); it
hides the menu bar (level 24) and the Dock (20) by putting an active fullscreen window above them, at
level 27 here (`NSStatusWindowLevel` + 1, + 1 for a topmost window), and a letterboxed window is
fullscreen to it like any other, as its frame covers the screen. With the test made active the way
Steam's handoff does it (#35: a helper app, started with `open`, yields activation to it), d3d11fs
at 1280×720 was at level 27 covering the screen with nothing in front, before and after; with Finder
made active instead, at level 0 under the menu bar, still letterboxed; active again, level 27. DXMT
kept the 1280×720 mode while Finder was active, where DXGI on Windows leaves fullscreen; that is
DXMT's. A program started from a shell, which macOS does not let activate itself, stays at level 0
under the menu bar and the Dock at any mode, which may be what was seen.

Subnautica (DXMT) from Steam, fullscreen at 1920×1080, showed equal black bars above and below and
came back letterboxed after Cmd-Tab out and back (owner's run, 2026-11-23).

Not tested: mtld3d 0.15's patch 0004 and FNaF (#136), an external display, and Vulkan and D3D12
(vkd3d-proton) programs, which take their surfaces' place from the same client rect.

Left open: 0044 places the letterbox at the window rect clipped to the screen. A window whose
window rect starts past the monitor's edge, a decorated window whose client area fills the mode,
would have its surface anchored at the clipped corner rather than at the surface's own origin (the
virtual visible rect's, in `get_surface_rect`). Whether such a window reaches the driver as
fullscreen at all is unchecked. In the GDI-only test the window's last pixel row is off-colour at the screen's
shape, before and after: win32u's scaled surface, not the letterbox.

## FEX moved to FEX-2611.1 (#67)

FEX moved from `0df84d384` (2026-09-28) to the FEX-2611.1 release (`4f9c1f1e3`, 2026-11-11),
which is FEX-2611 with the CPUID crash fix (FEX 0006 before) and the forced-assert fix
(`cf2f831ad`: a FEX assert now ends the process with 0x42 instead of faulting on). One upstream
commit from after the release is on top: `bfad5d692`, without which 2611 decodes RDPKRU and
WRPKRU as SERIALIZE. Hadron's five patches rebased with two conflicts, both where upstream's new
`CheckSupportsTPIDRRO_CPU` unix call sits in the same places as ours (its `PR_GET_TPIDRRO_CPU`
define, the function enum, `__wine_unix_call_funcs`); ours follow it.

What it changes for Hadron, checked with a test program in x86-64 and i386 against the old
build (same prefix setup, `FEX_DISKCACHE=1`):

- **HotSpot's null checks.** `4e1ad46b1` keeps a guest load whose value is unused. HotSpot's C1
  checks for null with `cmp reg, [obj]` whose flags the next instruction overwrites, and relies
  on the access violation. The old build dropped the load and no exception came; the new one
  raises it. This may be #27: not yet tried with a JRE.
- **SERIALIZE** is now reported (CPUID 7 EDX bit 14) and runs; RDPKRU and WRPKRU still raise
  illegal instruction, as before.
- **CLFLUSH** now becomes `DC CIVAC` on Wine (`7d0cf9b16` turned an inverted check around); it
  ran without a fault on macOS, as did CLFLUSHOPT.
- **TPIDRRO.** FEX now asks the unix side whether `TPIDRRO_EL0` holds the CPU number, to offer
  RDTSCP and RDPID. Hadron's `prctl` stub (FEX 0001) answers no, so both stay hidden, as before.
- **Disk cache** format 28 to 44: each game's cache is rebuilt once.
- **Unwind information.** `ef006bdb1` builds the DLLs with `-fno-asynchronous-unwind-tables`
  (a clash with `preserve_all` under MinGW). `libwow64fex.dll` keeps 2304 of 4015
  `RUNTIME_FUNCTION`s (`llvm-readobj --unwind`; `llvm-objdump --unwind-info` reads only x86-64).
  The entry points in `Source/Windows` keep theirs (`BTCpuSimulate`, `ProcessInit`,
  `ResetToConsistentState`, the memory notifications); FEXCore's internals lose them (the JIT,
  `ExitFunctionLink`, `InvalidateRange`, `HandleUnalignedAccess`). Wine's unwinder takes such a
  function for a leaf, so a backtrace through it, or an exception raised inside it, unwinds
  wrongly. Guest exceptions are not affected: they are raised from the context FEX rebuilds. Keep
  it in mind when reading a FEX crash, as in #53.
- **Build.** FEX's Windows `FEXOfflineCompiler` now links FEX's unix-call code through the
  TPIDRRO check, and with it FEX 0005's `AllocateJIT`, whose `VirtualAlloc2` only the DLLs'
  own Windows API layer provides: the link failed. `AllocateJIT` now calls
  `NtAllocateVirtualMemoryEx` itself, with the same address requirement for WoW64.

Found along the way, the same in both builds: an integer division by zero raises no exception
under FEX (`div` by a zero register returns), where Windows raises
`EXCEPTION_INT_DIVIDE_BY_ZERO`. Open.

## Subnautica hung loading a world: FEX's x87 fallbacks returned with RBX overwritten (fixed, #79)

On the 0.4.0 test build Subnautica showed its menu, and loading a save stopped for good at
"loading scene: Essentials", one core busy (#77, on the `subnautica-hang` branch). Run by hand
from a copy of its prefix with `WINEDEBUG=+seh FEX_SILENTLOG=0`, the main thread's last exception
was an execute fault at `0x6500000054`, which FEX passed through: the pc was in neither its JIT nor
its dispatcher. The native registers (logged by a debugging build of FEX) put the jump in the
dispatcher's ABI handler for the F80 fallbacks, `blr x13` with `x13` loaded from
`Pointers.FallbackHandlerPointers`: entries 18, 19, 42 and 43 of that table held pairs of small
integers, the same every run, in the shape of Subnautica's `Int3` bounds. The guest had stored them
there. At the moment the table changed, the guest's RBX held the `CpuStateFrame` pointer, and the
code before it was Mono's `Math.Cos`: `fld qword [rsp-8]; fcos; fstp qword [rsp-8]`.

The cause is in the compiler. FEX-2611 enables `preserve_all` for MinGW builds with clang 22.1 or
newer (`c76fccf25`, with `ef006bdb1` turning asynchronous unwind tables off for it), so its ABI
handlers keep the guest's callee-saved registers live across a fallback call. Clang 23.1.2 (our
llvm-mingw) places a spill slot over the save slot of a callee-saved register in these functions,
in the ARM64EC and the AArch64 builds alike, with or without unwind tables:

```
stp  x27, x30, [sp, #16]   // save RBX
...
str  x8, [sp, #16]         // spill the frame pointer over it
...
ldp  x27, x30, [sp, #16]   // "restore" RBX
```

`tests/win/x87-registers.c` runs each x87 instruction with a known value in every register: under
FEX-2611.1 FSIN, FCOS, FPTAN, F2XM1 and FPATAN return with RBX replaced by the frame pointer, FYL2X
and FYL2XP1 with R12; FSQRT, FPREM, FSCALE and the rest keep everything. 0.3.3's FEX (`0df84d384`
with its queue) passes it all. Any program that uses x87 transcendentals is exposed: Subnautica's
next store through RBX wrote its cell bounds over FEX's thread state, and the next F80 fallback
jumped to them. In the AArch64 (WoW64) build the overlapped save slot is x28's in most of these
handlers, which holds the same frame pointer there, but x19's in FYL2X; no 32-bit program was tried.

FEX 0007 treats `preserve_all` as unavailable under MinGW again, as before 2611, which also brings
the asynchronous unwind tables back (`libwow64fex.dll` has 4033 `RUNTIME_FUNCTION`s again, against
2304, see #67). The ABI handlers then spill and fill around fallback calls as they did in 0.3.3; the
cost is a few more stores per x87 transcendental, to be measured if a game spends its time there.
The change was written by an agent, and FEX takes no AI-written code, so it stays downstream; the
compiler bug is worth reporting to LLVM with the reduced handler.

Why it hung instead of crashing is Wine's: the AV at the bad address went to the SEH handlers, and
the ARM64EC dispatcher unwound a frame without unwind data as a leaf, `Pc = Lr` with the stack
pointer kept, which it then unwound to itself again forever (#77 has the sample). Wine 0055 makes
`virtual_unwind` fail a frame whose pc, sp, fp and lr come out unchanged, and the dispatchers treat
that like an invalid frame: the stack is marked invalid and the exception goes unhandled, so the
program ends with its code. Raising `STATUS_INVALID_DISPOSITION` instead, as for a frame without
unwind data, recursed through `KiUserExceptionDispatcher`'s frame back to the same one until the
stack overflowed. `tests/win/unwind-no-progress.c` hangs without the patch, as ARM64EC and as ARM64,
and its child ends with `0xc0000005` with it. Subnautica on FEX-2611.1 with Wine 0055 quits when the
load reaches the bad jump instead of hanging.

With FEX 0007 Subnautica loads a save in about 19 seconds ("LOADING FINISHED", `'Root' took
18.89 seconds`) and keeps its heartbeats going in the world. `tests/win/jit-unwind.c` (including
the null check that now faults, #67), `mono-host.c` with Subnautica's Mono, `hello` (x86-64 and
i386), `is-ec-code` and `thread-allocation` pass.

## Geometry Dash with Geode: FEX's call-ret stack pointer lost to Wine's NtContinue, and races in FEX's SMC handling (#80, issue #208)

In short: Geometry Dash's failures (crashes with `invalid frame ...0008`, an x86 function run as host
code, FEX's heap handing out JIT memory, and hangs) all came from one thing, found last: FEX's ARM64EC
JIT keeps its call-ret stack pointer in x17, FEX resumes from its own exceptions (most often the
rewrite of an unaligned atomic access) with NtContinue, and Wine's return from it sometimes left x17 =
sp, because the SIGUSR2 that sets the full context didn't reach the thread in time: steamclient.dylib's
OpenSSL, probing the CPU when lsteamclient loads it, had left the thread with SIGUSR2 blocked, since
on macOS `sigprocmask` sets every thread's mask. `scripts/play` now passes `OPENSSL_armcap` so the
probe isn't made, and Wine 0057 no longer depends on the signal arriving at once (the last part of
this entry). On the way, Geode's hooks turned up three real races in FEX's
handling of self-modifying code (0008, 0009, 0010), a branch to address 0 through empty lookup entries
(0011), a heap owner race in rpmalloc (rpmalloc 0001) and a hang when an exception frame doesn't fit
(Wine 0056); each is fixed below, with its test, though none was what Geometry Dash hit.

On 0.4.0 about one start of Geometry Dash with Geode in ten failed (issue #208, #53): Geode had
logged only "Setting up internal mod", where it writes its hooks into the game's code while the
game's other threads run, and Wine's log ended with `frame at pc 00007FF5082B0228 sp
00007FF4F5590000 does not unwind` and `Exception frame is not in stack limits`. That pc is not
where the thread faulted but a return address 0x228 into FEX's dispatcher, which runs on the
emulator stack (the sp): the thread had called from the dispatcher into FEX code that faulted, and
FEX passed the fault on. Before 0.4.0 most failures were hangs.

`tests/win/smc-hook-race.c` does what a hook installer does, without the game: the main thread
makes a function's page writable with `VirtualProtect`, writes a jump over its first instruction as
one aligned 8-byte store, restores the protection and flushes the instruction cache, while six
threads call the 1,024 functions directly and through callers that call them with direct calls,
two threads start short-lived threads and one allocates, runs and frees code. Each function returns
an address only one version can produce. It found three races; each fix below is a FEX patch.

**Code compiled from half-written bytes (FEX 0008).** FEX traps writes to a page of code only once
it holds compiled blocks, and compiling the first block from a page protected it after the block
was decoded. `VirtualProtect` lifts the trap and invalidates the page, a thread compiles from it
unprotected, and the store lands while the decoder is in the instruction: it reads the first byte
of the old 8-byte NOP and the rest from the new `jmp`, and builds a block from that mix. (Every block
FEX handed back matched the guest address it was asked for; the blocks themselves were wrong.) The
disk cache then stored the block under a hash of the bytes read after compiling, the finished
jump, and loaded it again whenever those bytes came back, later in the run and in later runs; real
hardware runs either the old or the new instruction. On 0.4.0 with the disk cache on, as
`scripts/play` runs games, 26 of 30 runs of 10 to 20 s ran garbage and crashed, 5 of 6 with a
fresh cache; with the cache off, 1 of 24. 0008 has the decoder write-protect each page that holds
no compiled code when it first reaches it, before reading from it: a racing write then faults, its
invalidation waits for the compilation, which holds the code invalidation lock, and discards the
block, and the cache hashes the bytes the block was built from. In one build with a switch for it,
0 of 10 runs failed with it, 3 of 4 without. The count of protection changes is the one per page
there was, made earlier, plus a lookup under the lookup cache's read lock per page and compile.

**A link to an invalidated block (FEX 0009).** With its stale-code check on, every run on 0.4.0
caught a caller still running a function's old version after the patch and its
`FlushInstructionCache`, within the first two patches, cache on or off. `ExitFunctionLink` looks up
or compiles the target of a branch, releases the invalidation lock, and takes it again to patch the
caller; an invalidation in between erased the target, and the link made after it was to the erased
block (a debugging build counted 82,463 such links in 20 s). 0009 links, under the lock, to the
block the target is mapped to then, and returns to the dispatcher if it isn't mapped.

**A lookup cache that lost its range (FEX 0010): Geometry Dash's message, and #53's hang.** With
0008 and 0009 about one run in 25 still ended in Wine's exact message, `does not unwind` at a
return address into the dispatcher, or hung with threads waiting for FEX's `ThreadCreationMutex`
(`RtlpWaitForCriticalSection` names it by address). A thread's lookup cache reserves its L1 and L2
memory, and the frontend commits it page by page on access violations, for the range the cache
marks. Its destructor freed the memory and then unmarked the range. A debugging build logged the
interleaving: an exiting thread freed its range and logged its unmark, a new thread was given the
same addresses and marked them, the exiting thread's unmark then removed them, and the new thread's
first L1 access in `FindBlock`, inside `CompileBlock`, faulted with nothing to commit it. That
fault is passed on, the process ends with Wine's message, and the return address is the
dispatcher's call of `CompileBlock`. Or, when another thread is in a memory notification, holding
`ThreadCreationMutex` and waiting for the code invalidation lock that the compiling thread holds,
the fault handler waits for `ThreadCreationMutex` and both hang: the main thread holding it and a
thread in `ResetToConsistentStateImpl`, as #53 saw. 0010 unmarks before freeing.

With the three, 200 runs of 10 s passed (100 with each layout of the test, both with the
stale-code check on and with thread and allocation churn), where on 0.4.0 the same runs failed at
once. `hello` (x86-64 and i386), `is-ec-code`, `thread-allocation`,
`x87-registers` and `jit-unwind` (with the HotSpot-style null check) pass as before, and
`tests/win/bench.c` runs in the same time. The test makes fewer patches with 0008 (about 39,000
against 57,000 in 20 s), because more of its writes now fault, as they should. The three races are
in upstream FEX's shared code as well.

Disk caches written before 0008 can still hold mixed blocks, and FEX's cache format did not change,
so a game's cache was not rebuilt; FEX 0012 rebuilds each once (the end of this entry). The trap is
per 4K page and does not cover 16K host-page neighbours (PR #94). The lock order that turns a fault
during a compilation into a hang remains, for any other such fault. #53's other suspect,
`CompileBlock`'s `NtProtectVirtualMemory` reaching `NotifyMemoryProtect`, does not happen: the
dispatcher sets `InSyscallCallback` around compiles and Wine skips the notification.

**Review fixes.** An independent review of the three patches found two gaps, both real. 0009
required the target to still be mapped to the block that was found, which fails whenever two
threads compiled the same address or a disk cache hit raced a compile: that exit then never linked
and took the lookup cache's write lock each time it ran. It now links, under the lock, to the block
the target is mapped to then, and returns to the dispatcher only when the target isn't mapped.
0008 protected a disk cache hit's pages only after the lookup had hashed them (except those the
decoder had reached), so a write in between installed the old version. The hit's other pages are
now protected first, those without code, and the block is looked up again from a fresh decode,
which also reads the guest data patched into cached code with every page protected; a hit that
spans pages the decoder hadn't reached costs a second lookup.

**Geometry Dash still failed: FEX's JIT branched to a non-code address on its own stack.** With
0008 to 0010, 30 starts of Geometry Dash with Geode (the prefix's disk cache cleared first) gave 27
ok and 3 failed, about 0.4.0's rate, each while Geode logged "Setting up internal mod" and each on
the 13th thread the game starts (the one that loads `rsaenh.dll` and `wininet.dll` in a good start):
`call_seh_handlers invalid frame 7ff511fd0008`, `7ff4ead50008`, `7ff4fbac0008`, then "Exception
frame is not in stack limits". The frame is the base of the thread's FEX emulator stack plus 8.
`ThreadInit` allocates the 256K emulator stack top-down, so its base is 64K-aligned, and the
dispatcher sets sp to it whenever it enters JIT code; `is_valid_arm64ec_frame` accepts the thread's
stack and the emulator stack up to its base. Wine unwinds a native context whose pc is not ARM64EC
code as x86-64, and without a function table entry as a leaf: its frame is rsp, the base, which
passes; it pops the 8 bytes above the stack as the next rip, rsp becomes base + 8, and that frame
fails. So each was a native fault with a pc outside ARM64EC code and sp at the emulator stack base,
which FEX passed on: JIT code had branched natively to something that isn't code. (The call-ret
stack's default position is 64K-aligned too, but nothing sets sp there.) #53's crashes of
2026-10-24 on the older FEX had the same message, and one log with `+seh` shows the fault directly:
an execute fault at `97FD0889FC39B4D4`, rsp at the emulator stack base.

**A branch to address 0 through an empty lookup entry (FEX 0011).** FEX's lookup caches mark an
empty entry with a guest address of 0: a zeroed L1 entry or call-ret stack entry is {0, 0}, and an
invalidated L1 entry keeps its host code with a guest address of 0. The JIT's fast paths compare
only the guest address with the target, so an indirect call or jump to 0 through the first L1
entry, and a return to 0 predicted from an empty call-ret stack entry, branched to the entry's host
code, 0 or a stale block, where Windows raises an access violation at 0 that the program can handle.
`tests/win/null-branch.c` makes the three branches from a new thread and from one that has run code,
with a vectored handler that resumes at the caller. On 0.4.0 and with 0008 to 0010 each case ends
the process with Wine's message (`invalid frame 7ff5889d0008`); a diagnostic build that prints the
native context of faults on the emulator stack shows pc 0, sp the emulator stack base, the branch
register 0, and lr in JIT code (the call) or at the dispatcher's +0x228 (the jump and the return), as
in 0.4.0's message. 0011 sends a branch to 0 to the dispatcher, which compiles a block that raises
the fault, does the same for a native caller entering the JIT at 0 (ARM64EC's call-ret shortcut on
entry; the test can't reach it, as Wine's call checker faults first on a null target from native
code), and keeps `FindBlock` from looking address 0 up in L1. It costs a `cbz` per indirect branch.

Whether Geometry Dash branches to 0 was not shown; on Windows that only works if something handles
the fault. Probes that add more of what a game does to the hook race found no other cause, 3 to 5
runs of 10 to 15 s each with no failure: fresh code filling the JIT buffer (813,000 new functions
in 15 s, so the 16 MB buffer was replaced several times) while other threads take guest access
violations; x86 callbacks from native code (qsort) that fault; loading and freeing `rsaenh.dll`,
`cryptnet.dll`, `wininet.dll` and `schannel.dll` in a loop; split-lock atomics; suspending threads
and reading their context. Reading found one more way to the same message: when the op dispatcher
can't translate the first instruction of a block, `CompileBlock` returns 0 and the dispatcher
branches to it; not changed, as nothing points at it yet. The diagnostic build (scratch, not in the
queue) prints `DBG pass:` with the native registers, the code around pc and lr, the call-ret stack
around x17 and the guest stack top whenever such a fault reaches the frontend, so a failing start
with it shows which one it is.

With 0008 to 0011 (and the review fixes), 200 runs of `smc-hook-race` of 10 s pass, 100 with each
layout, with the stale-code check, thread and allocation churn, the disk cache cleared once at the
start; `null-branch` passes 20 times in 20; `hello` (x86-64 and i386), `is-ec-code`,
`thread-allocation`, `x87-registers` and `jit-unwind` pass, and `tests/win/bench.c` runs in the same
time (int 0.745 s against 0.752 s).

**Geometry Dash with 0008 to 0011: an x86 function run as host code (open).** 30 starts with FEX's
log on (`FEX_SILENTLOG=0 FEX_OUTPUTLOG=stderr`) gave 28 ok and 2 failed, about the rate before 0011 (3 in 30). One
failing log ends with the only two exceptions of thread 0x190: an alignment fault in JIT code at
`7FF522E40864`, handled ("Handled unaligned atomic: new pc" the same address), then an illegal
instruction at `6FBE7C416010`, Geode.dll + 0x756010, the first instruction of a function (`push
r15`) that Geode calls only with direct calls, run as ARM64 code; Wine then reports `invalid frame
7ff47eb50008`. That frame is 64K-aligned + 8 and off the thread's stack, as in the earlier failures:
the branch to the guest address came from JIT code or the dispatcher, with sp at the emulator stack
base. The diagnostic build's `DBG` report didn't appear: it wrote to the process's standard error
handle, which a game started from Steam need not have.

The alignment faults are FEX's emulation of x86 memory ordering. Loads and stores are emitted as
load-acquire or store-release (`LDAPR`, `LDAPUR`, `STLR`, `STLUR`) with a `nop` after the load or
before the store; one that crosses 16 bytes faults, and `HandleUnalignedAccess` (`Arm64.cpp`)
rewrites it in the shared code into a plain load or store with a barrier in the `nop`'s place, then
resumes at the load (new pc = pc) or at the barrier before the store (new pc = pc - 4). So a new pc
equal to the fault address is a load, not a site found patched already; thread 0x154 logged 177 of
both kinds in the same run. Each step of the rewrite is one aligned 4-byte store that leaves valid
code (the barrier first, then the access), under a spin lock in the block's tail, and a thread that
faults on a site another thread has rewritten finds the new instruction and runs it again.

`tests/win/unaligned-atomic-race.c` makes that race as hard as it can: 256 functions that load,
store and add across 16-byte and cache line boundaries and make a locked add across a line, run by
workers while a patcher hooks and unhooks them as `smc-hook-race` does (each recompile brings fresh
sites), and copied with their callers into new memory each round, where a batch of new threads,
released together, runs all of them in the same order before the copy is freed. A build that logs
each rewrite logged 56,800 in 3 s, 8,800 of them by a thread that had faulted on a site another
thread had just rewritten. With 0008 to 0011 it passed 15 runs of 10 s (4 workers, rounds of 8
threads), 15 with 16 workers and rounds of 24, and 15 of rounds of 32 threads without the patcher,
and 20 of an earlier version whose rounds copied only the functions: no wrong result, hang or crash. Nothing shows the rewrite going wrong; that thread 0x190's fault came
right before its crash may only be what FEX's log records, exceptions, both of them its first.

A new diagnostic build (scratch, not in the queue) writes through Wine's debug output, so its lines
reach the game's log with FEX's log off. For an exception FEX passes on with sp on its emulator stack,
or with a pc outside ARM64EC code and sp off the thread's stack, `DBG pass:` gives the native
registers, which of x9 to x13 holds the pc (the registers the dispatcher, the jump thunks and the
indirect branches branch through), the code around pc and lr, the call-ret stack, the guest stack
top, the block the thread last entered and the L1 entry for pc; `DBG bp:` gives every rewrite of an
unaligned access (thread, site, the instructions before and after, where it resumes, the block);
and `DBG compile`, `DBG link-map` and `DBG link-ret` report a lookup, compile or link that returns a
host address outside the code buffer.

**A hang with the diagnostic build: FEX's heap gave out JIT memory, and Wine's signal handler spun on
an exception frame it couldn't write (Wine 0056, rpmalloc patch).** 30 starts with 0008 to 0011 and
the diagnostic build gave 29 ok; the 30th hung while Geode logged "Setting up internal mod", with no
`DBG pass` and no `err:seh`. A 3 s `sample` of it has one busy thread, Geode's `arc-worker-0`
(0x188): all 1,814 samples at `setup_raise_exception + 156` (`signal_arm64.c:812`, the store of the
exception record into the new frame), under `_sigtramp` and `segv_handler`. Below the signal frame
its frame pointer chain is in `xtajit64.dll` (symbolized with the build's own symbols):
`CompileBlock`, `DiskCache::Lookup`, then 46 pairs of `ResetToConsistentState` and
`ResetToConsistentStateImpl` calling the diagnostic `DbgReport`, the last in `LogMan::Msg::MFmtImpl`.
No other thread is in FEX: the others wait in `NtWaitForAlertByThreadId` or the server, the main
thread called from libcocos2d's code, with no frame of FEX's on any of their stacks (FEX keeps frame
pointers, as thread 0x188's stack shows). There is no lock cycle: the main thread waits at game level
for the worker that spins.

The log has how it started. Thread 0x188's first access violation is at `xtajit64.dll + 0x815c`, with
Wine's "write fault at 0x7ff4dfc26170 in MAP_JIT memory, written outside a JIT write window": the
store of the first element into the new buffer of `GuestPages.push_back` in `DiskCache::Lookup`, so
`FEXCore::Allocator::aligned_alloc` (rpmalloc) had just returned a block inside FEX's code buffer,
19K past the block the thread had last patched. The next fault is in `memmove`, then 44 at one
`ldr x8, [x0]` in rpmalloc's `heap_allocate_block_aligned`, which pops the heap's free list: the
diagnostic `DbgReport` allocates from the same heap for each fault FEX passes on, and its own fault
is passed on again, each a frame deeper on the 256K emulator stack. When the stack had run out, the
fault came in `MFmtImpl`, and Wine's signal handler wrote the next exception frame below the stack.
That store faulted with the same signal, which is blocked while its handler runs; macOS leaves a
blocked synchronous signal pending and runs the faulting instruction again, so the thread spun on it
(96.6% CPU in the reproduction below). Without the diagnostic report the first fault would have been
passed on and ended like the other failures; the heap that gave out code buffer memory is what may be
common to them.

**Wine's half (0056).** `virtual_setup_exception` writes the frame below the stack pointer, unchecked,
for a stack outside the thread's stack limits, which FEX's emulator stack is for every exception FEX
handles. When the frame's store faulted with another signal than the first fault's, Wine caught the
nested fault ("nested exception on signal stack") and ended only the thread, and the others waited for
it. Windows ends the process when it can't write an exception frame to the stack. 0056 checks, under
the virtual mutex, that the frame's pages are committed, writable and not guard pages (making
write-watched and W^X-executable ones writable as a write fault would, and refusing MAP_JIT views),
and otherwise ends the process with the exception's code. `tests/win/fault-off-stack.c` (native
ARM64, as FEX's frontend is) runs code on a stack of its own with reserved memory below it, in a
child with a second, idle thread: a fault with sp 256 bytes above the bottom, a vectored handler that
faults again until the stack runs out (as FEX's handler did), and recursion off the bottom. Without
0056 all three hang, the last with Geometry Dash's exact stack, `setup_raise_exception + 156` under
`segv_handler`, at full CPU; the first two in a thread ended alone. With 0056 each child ends with
`0xc0000005`, 200 runs of 200. An x86-64 program whose own stack can't take the frame takes other
paths, FEX's `NtRaiseException` of the guest exception and Wine's writes of an emulated context in
`restore_context`, and still hangs: a build of the test for x86-64 hung in both cases before and
after 0056. That is open.

**The heap (rpmalloc patch 0001).** rpmalloc frees a block without atomics when its heap's
`owner_thread` is the current thread's id, and through atomic deferred lists otherwise, and in FEX's
Windows modules the id is the TEB address (`get_thread_id` reads x18). A thread that exits releases
its heap to a queue for the next thread (`DeinitCRTThread`, `rpmalloc_thread_finalize`) and kept its
id as the owner. Wine frees an exited thread's TEB when the next thread exits and gives it to a later
thread, which may take another heap from the queue: that thread then freed the released heap's blocks
as its own, onto the page's local list and with the heap's page lists changed without atomics, while
the thread that took the heap allocated from the same pages. The exiting thread itself did the same
with the frees it still made after the release (FEX's own threads run `ThreadTerm` after
`DeinitCRTThread`). `tests/win/rpmalloc-thread-heaps.c` builds FEX's rpmalloc with FEX's settings and
runs threads that start, allocate, free each other's blocks and exit, 8 at a time, checking each free
against rpmalloc's state: 862,133 frees in 10 s (77,609 threads) were taken as local into another
thread's heap. No block was overwritten in those runs; with a short spin added where such a free
starts, 3 runs of 3 crashed on a bad free list pointer at once. The patch clears the owner when a heap
is released, so its blocks go through the deferred lists until a thread takes it: 0 such frees in
75,183 threads, and with the same spin no crash in two runs of 115,000 threads. Whether this race is
what put a code buffer address on thread 0x188's free list isn't shown, but it corrupts exactly those
lists, and it needs what Geode's start has: threads ending and starting (its async runtime starts its
workers then) while others free what they allocated. rpmalloc is a submodule of FEX, so the patch is
in `patches/fex/External/rpmalloc/`; `scripts/fetch.sh` and `scripts/check-patches.sh` now take a
submodule's queue in the directory of its path.

With 0056 and the rpmalloc patch on 0008 to 0011 (scratch runtime `dist-fsx2`): `smc-hook-race`
20 of 20 runs of 10 s in each layout, `null-branch` 20 of 20, `unaligned-atomic-race` 10 of 10,
`unwind-no-progress` (ARM64EC and ARM64), `hello` (x86-64 and i386), `is-ec-code`,
`thread-allocation`, `x87-registers` and `jit-unwind` pass; `tests/win/bench.c` runs in the same time
(int 0.762 to 0.814 s against 0.752 to 0.804 s, three runs each, interleaved). An independent review of
0056 found no serious problem; its two small gaps, a stack pointer below the frame size and an
`mprotect` failure, are handled, and 50 more runs of `fault-off-stack` and short runs of the others
passed with that. What stays open: the x86-64 paths above; the frame check is made under the lock but
the store after it isn't, so a stack in executable and writable memory that another thread flips back
to executable in between still faults; and Geometry Dash itself has not been run with these. The
diagnostic build with both fixes is the scratch `dist-fsx2-diag`.

**The cause of all three: Wine's NtContinue came back with x17 = sp, and x17 is FEX's call-ret stack
pointer (Wine 0057).** With 0056 and the rpmalloc patch, 40 starts gave 39 ok and one crash with the
hang's signature: on thread 0x18C, right after two unaligned-atomic rewrites, `aligned_alloc` returned
an address in the code buffer (`write fault at 0x7ff4d2d67480 in MAP_JIT memory`), then about 200 faults
popping garbage from rpmalloc's free list, ended by 0056. A scratch FEX build traps (`brk #0xfe0d`) at
the first sign of the heap handing out or linking memory outside its spans (every block returned, every
free list next pointer followed or pushed, every pointer freed, checked against rpmalloc's reservations;
every code buffer allocation against them and the reverse; any other `NtFreeVirtualMemory` of either),
and keeps a ring of those events for a debugger. Geometry Dash was run with it under lldb (from
Steam, in a loop that stops on the trap, an illegal instruction or an execute fault). The heap checks
never fired. The first two captures were the illegal-instruction kind: Geode.dll + 0x756010 (`push r15;
push r14`) run as ARM64, reached through the JIT's return path (`ldp x10, x11, [x17], #16`, the
guest return address matched, `ret x11`) from a call-ret entry {Geode + 0x756339, Geode + 0x756010},
which no JIT push writes. x17, the ARM64EC JIT's call-ret stack pointer (`REG_CALLRET_SP`, spilled to
`State.callret_sp`), was the emulator stack base - 0x40: the JIT had been pushing and popping its
call-ret entries on the top of its own 256K emulator stack, where FEX's frames and Wine's exception
frames overwrite them, and its 4 MB call-ret stack had no dirty page. That accounts for all three
failures:

- an x86 function run as host code (with `invalid frame ...0008` after it), and in one capture a jump
  onto the stack: a `ret` whose popped entry matched the guest return address, with a host half that was
  a guest or a stack address;
- the heap's JIT addresses: Wine maps rpmalloc's 4K heap structure for a thread (its first allocation)
  right above the emulator stack that `ThreadInit` allocates next, and a push from just above the base
  overwrites the heap's owner and `local_free[]` heads with a guest address and a host return address
  (lldb read {Geode RIP, code buffer address} in the heap's first 16 bytes). The next allocation of that
  size class returned code buffer memory. So it wasn't rpmalloc's owner race, which is real but not this;
- the 64K-aligned `invalid frame ...0008` of the first failures: the same emulator stack base.

A second build traps when a C++ entry of the JIT (`CompileBlock`, `ExitFunctionLink`, an exception in
JIT code) sees x17 or `State.callret_sp` outside the call-ret stack, and logs every exception with its
x17 and sp. It caught it within a block: x17 valid at an unaligned-atomic fault, and at the next
`CompileBlock` the emulator stack base + 0x10, which is the JIT's sp plus one pop. FEX resumes from such
a fault with `NtContinueNative`, a direct NtContinue with the native context. Wine's arm64 syscall
dispatcher can only restore x16 and x17 through a signal: when they differ from the pc and sp it calls
`syscall_dispatcher_return_slowpath`, which raises SIGUSR2, and usr2_handler switches to the frame's
context; if that returns, the fast return runs and ends with `ldp x30, x17, [sp, #0xf0]; mov sp, x17;
ret x16`, so x16 = pc and x17 = sp. Instrumented (scratch `wtrap/signal_arm64.c`), the failing starts
logged exactly that: `pthread_kill(pthread_self(), SIGUSR2)` (what `raise()` does, falling back to a
signal for the whole process on ENOTSUP) returned 0, usr2_handler had run 0 times for it, SIGUSR2
wasn't blocked, and the frame held the right x17; in one of these starts another thread had fallen
through the same way in native code, where x16 and x17 are scratch and nothing breaks. In a start that
didn't crash, a SIGUSR2 reached a thread in JIT code, outside any syscall, where the handler returns
without doing anything. These captures were made with lldb attached, which receives each signal first
(`EXC_SOFT_SIGNAL`) and passes it on, and loses some of them itself (below). It wasn't reproduced
outside Geometry Dash: `tests/win/ntcontinue-x16-x17.c` (native ARM64, NtContinue to contexts whose x16 and x17
aren't their pc and sp; 100 runs of 2 s with 4 threads, 52M continues, before 0057 and as many after,
and about 7,000 continues under lldb) never sees it,
nor does it with threads that suspend others, read their context, make syscalls or call
`FlushProcessWriteBuffers` in a loop, nor does an x86 program that runs 35,000 fresh functions a second
with unaligned accesses under FEX while another thread suspends it.

0057 doesn't depend on when the signal arrives: the slowpath marks the thread as waiting and calls
`pthread_kill` (not `raise`, so the signal can't go to another thread) and `sched_yield` in a loop
until the handler has switched to the frame's context, which doesn't return to it; the handler acts
only on a waiting thread, so a late SIGUSR2 no longer switches a thread to the frame of whatever
syscall it is in by then. An independent review found no way for it to apply a wrong frame; its one
risk is a thread that reaches the slowpath with SIGUSR2 blocked (which the fault path of a blocked
section, `handle_syscall_fault`, could do), which would loop instead of returning wrongly. The
instrumented starts read the mask right after pthread_kill had returned and found SIGUSR2 unblocked;
0057 unblocks it all the same before each try (code returned to doesn't run with it blocked), and logs
an `err` if 1,000 tries haven't been answered, so a lost signal shows in the log instead of as a silent
spin. A synchronous trap (`brk` recognised by the trap handler) would not depend on delivery at all,
but a debugger stops on every one.

With 0057 (and logging where it acts, scratch `wfix/signal_arm64-diag.c`, FEX with the call-ret
check), Geometry Dash started 20 of 20 times under lldb, where the build without it had failed about
one start in five, and 14 of 14 without lldb, with no trap. Under lldb it showed both halves of the
misdelivery: in three starts a thread's first pthread_kill wasn't answered and the second was
(`SIGUSR2 delivered after 1 retries`; in two of them the frame's pc was in JIT code, its sp the
emulator stack base and its x17 a valid call-ret pointer, so starts that would have crashed, in the
third FEX's own code), and in another a SIGUSR2 reached a thread that wasn't waiting, inside a syscall,
right after another thread's continue had been done normally. Before 0057 that thread would have been
switched to its syscall frame in the middle of the syscall, another way the same signal could break a
thread. So under lldb the signal for one thread sometimes went to another; why is the next part.

**Why the signal went astray: steamclient.dylib's OpenSSL, and under lldb the debugger.** A build
of ntdll that keeps a ring of every SIGUSR2 sent and every SIGUSR1 and SIGUSR2 handler entered
(thread, time, whether the thread was waiting) and prints it when a send goes unanswered or a SIGUSR2
reaches a thread that isn't waiting (scratch `wring/sring.c` with 0057, `wring/sorig2.c` with the
original `raise`, which also prints the thread's mask and pending set and SIGUSR2's action; linked
from main's objects, where the same link of the unchanged sources gives the tested ntdll's code byte
for byte) was run with Geometry Dash and Geode, with and without lldb.

*Without a debugger,* with the original `raise` and FEX's call-ret check (scratch `btrap3`), 6 of 75
starts failed as on 0.4.0 (`does not unwind` at the dispatcher's +0x228, after FEX's `TRAP
callret-sp-outside-callret-stack` on the same thread): 2 of 40, 2 of 21 and 2 of 14 in three sets.
Each time `raise(SIGUSR2)` had returned without the handler having run, and in the four starts
with the build that prints it SIGUSR2 was blocked and pending, `pthread_kill` had returned 0,
SIGUSR2's action was still usr2_handler, and the thread's mask was `0xfffef867`:
everything blocked but SIGILL, SIGTRAP, SIGFPE, SIGBUS and SIGSEGV (and the two that can't be). In
five of the six it was the process's 206th full-context return, the first on another thread after
the main thread's 205.

That mask is OpenSSL's. A library inserted to log the calls that block most signals, with a
backtrace (scratch `sigrepro/interpose/maskspy.c`, through `STEAM_DYLD_INSERT_LIBRARIES`, which
`scripts/play` passes on), shows in every start the thread that loads steamclient.dylib (lsteamclient's
`dlopen` at `SteamAPI_Init`) calling `sigprocmask(SIG_SETMASK, 0xfffff967)` from one of the library's
initializers: OpenSSL 1.1's `OPENSSL_cpuid_setup` (`armcap.c`), which, unless `OPENSSL_armcap` is
set, blocks every signal but those five, installs its own SIGILL handler, tries NEON, PMULL or AES,
SHA-1, SHA-256 and the counter register under `sigsetjmp`, and sets the old handler and mask back.
On macOS `sigprocmask` sets the mask of every thread in the process (XNU's `sigprocmask` calls
`set_procsigmask`, which walks all the process's threads; POSIX leaves `sigprocmask` in a
multithreaded process unspecified, and macOS's man page doesn't say). In both failing starts of the
last set, and in one start that ran on, another thread was in `server_select` between its
`pthread_sigmask(SIG_BLOCK, &server_block_set, &old_set)` and `pthread_sigmask(SIG_SETMASK, &old_set,
NULL)` during the probe: it saved the probe's mask, OpenSSL set every thread back, and
`server_select` then set the probe's mask again on that thread alone, for good. It was the thread
whose next continue failed (the same thread id in both logs). A thread that calls `raise` during the
probe itself has its SIGUSR2 left pending, and macOS delivers it only when that thread is signalled
again: setting other threads' masks doesn't make them look at their pending signals. Such a thread
also keeps SIGUSR1 (suspension), SIGQUIT (`NtTerminateThread`) and the rest of `server_block_set`
blocked, so suspending or ending it would wait for ever; whether that is the hang at "Setting up
internal mod" isn't known. `tests/mac/sigprocmask-all-threads.c` does the probe's two calls while one
thread signals itself and another saves and restores its mask: with `sigprocmask` a self-signal isn't
delivered until the end, and in two runs of three the other thread ends with the probe's mask; with
`pthread_sigmask` neither happens (0 of about 300,000 self-signals).

*Under lldb* the same ring, debugserver's log (`LLDB_DEBUGSERVER_LOG_FILE`, flags `0x8`) and lldb's
`gdb-remote packets` log showed two more ways, both in the debugger's own handling, which is why
the failure was more frequent under lldb. In 19 starts (about 620 SIGUSR2 each), 8 had a
send that wasn't answered and 4 a SIGUSR2 at a thread that wasn't waiting; with 0057 every start ran
on.

- **The kernel swaps signals between threads that stop for them at the same time.** A traced
  process's signals stop its thread with an `EXC_SOFT_SIGNAL` exception, and debugserver answers each
  with `ptrace(PT_THUPDATE, pid, thread, signal)` and a reply. In XNU's `issignal_locked`
  (`bsd/kern/kern_sig.c`) a thread waits in `sig_try_locked` while another is stopped, but then
  calls `proc_signalstart`, which can sleep and drop the process lock, and doesn't check again: two
  threads end up stopped at once, on one set of per-process fields (`p_xstat`, `sigwait_thread`,
  `p_stat`). The first PT_THUPDATE sets the process running, the second fails with EBUSY because it
  isn't stopped any more (`bsd/kern/mach_process.c`), and each thread then takes `signum =
  p->p_xstat`, the signal passed for the first. debugserver logs `PT_THUPDATE ... signal = 31) err
  = Resource busy` for the lost SIGUSR2 (starts 10 and 27), and every stray came with one for
  signal 30: a thread wineserver had sent SIGUSR1 ran usr2_handler instead, and its SIGUSR1 was lost.
- **lldb drops a thread's signal when it steps another thread over a breakpoint.** In start 21,
  thread 0x194 stopped for its SIGUSR2 in the same stop as the main thread at lldb's breakpoint in
  dyld's `lldb_image_notifier`, which a library load had hit. lldb stepped only the main thread
  (`vCont;s:`), debugserver answered every exception of the stop and gave thread 0x194 signal 0, and
  lldb's `C1f` for it at the next continue had no exception left to go with. Starts 4, 5, 8 and 9
  lost a send without an EBUSY for signal 31, three of them on thread 0x194, which fits this; they
  ran without the packet log. One more was lldb detaching at the end of start 3.

Both reproduce without Wine or FEX. `tests/mac/traced-signal-swap.c` is a debugger of its own: the
child traces itself (`PT_TRACE_ME`, `PT_SIGEXC`), one thread signals itself in a loop and another
sends SIGUSR1 to four sleeping ones, and the parent answers each signal stop as debugserver does. In
3 s, 1,171 of 302,345 self-signals were lost and 9,900 SIGUSR2 ran on another thread, with 11,174
PT_THUPDATE calls failing with EBUSY, and of 37,157 SIGUSR1 sent 9,132 were handled; not traced,
1,185,029 self-signals with none lost, and every SIGUSR1 handled. `tests/mac/lldb-signal-step.sh` runs
a self-signalling thread under lldb while the main thread hits a breakpoint every millisecond: 460 of
1,147 self-signals lost, none of 1,371,531 alone. Two threads signalling themselves with the same
signal lose nothing visible (they swap the same signal). An independent review of the test and of
the source reading agreed (with the shipped kernel possibly differing from the open source), and
pointed out the lost SIGUSR1s, which the test now counts. `man 2 ptrace` doesn't document
PT_THUPDATE; a draft report for Apple is in the scratch `sigrepro/feedback-draft.md`.

Ruled out on the way: wineserver signals a thread with `__pthread_kill` on its port, never the
process; hardware TSO is off by default; and a native program with signal stacks or none, threads
toggling `MAP_JIT` write protection, `SIGBUS` from misaligned `casal`, `brk` traps and SIGUSR1 to the
self-signalling threads lost none of 24 million self-signals, untraced and without a library calling
`sigprocmask`.

**The fix.** `scripts/play` passes `OPENSSL_armcap` (unless it is set already) with what the kernel
reports of the features the probe tries (`hw.optional.arm.AdvSIMD`, `FEAT_AES`, `FEAT_SHA1`,
`FEAT_SHA256`, `FEAT_PMULL`; `0x3d` on the M2 Pro), so OpenSSL takes them from there and doesn't
touch the signal mask or the SIGILL handler. It leaves out the counter bit, which the probe also
finds and which OpenSSL 1.1 reads only as a timer for its entropy, falling back to the clock
without it. With it, 40 of 40 starts with the original `raise` and FEX's call-ret check ran on,
where 6 of 75 had failed, and the logging library saw no `sigprocmask` from steamclient.dylib in
any; with the release build of this branch (0057, the release loader, no FEX logging), 30 of 30 ran
on, with no `err` from the slowpath. 0057 stays: it unblocks SIGUSR2 for the thread and signals until
the handler has run, so a full-context return survives any other library's `sigprocmask` and the
debugger's lost signals; without either it signals once. Its comment and message now give these
causes.

A review of the pull request found three gaps, now closed or stated. 0057 unblocked SIGUSR2 once,
before its loop, so a `sigprocmask` of another thread that blocked it again after that left the loop
signalling a thread that never takes the signal; it unblocks it before each try now.
`tests/mac/slowpath-reblock.c` runs the loop outside Wine and blocks SIGUSR2 process-wide between
its first unblock and its first signal: unblocked once, 20 of 20 rounds spin with the signal
pending; before each try, 1,000 of 1,000 take it at the second. 0057 repairs SIGUSR2 only: a thread
left with the probe's mask also keeps SIGUSR1 (suspension), SIGQUIT (`NtTerminateThread`), SIGALRM,
SIGIO and every other signal but the probe's five blocked, so only `OPENSSL_armcap`, which keeps the
probe from running, removes the cause. And the helpers `scripts/steam-run` starts without
`scripts/play` (installer scripts, redistributables) didn't get it; the value is computed in
`scripts/openssl-armcap.sh` now, which both source. Still open: another native library that calls
`sigprocmask` while Wine's threads run would leave the same masks behind; making `sigprocmask`
per-thread in a library of Hadron's inserted into every process would cover that.


Without lldb, with the release's loader and no FEX logging (scratch `dist-fsx3`), 17 of the first 18
starts were ok. The 11th hung at "Setting up internal mod" with its memory flat; it ran an earlier
version of 0057 that spun silently when the signal wasn't answered, and no `sample` was taken, so
whether that was the slowpath or another hang (the lock order of the earlier part of this entry) isn't
known. Starts from the 14th on ran the final 0057, which logs after 1,000 tries.

With 0057 on 0001 to 0011, the rpmalloc patch and 0056 (scratch `dist-fsx3`): `smc-hook-race` 20 of 20
runs of 10 s in each layout, `null-branch` 20 of 20, `unaligned-atomic-race` 10 of 10,
`fault-off-stack` 10 of 10, `rpmalloc-thread-heaps` 2 of 2, `ntcontinue-x16-x17` 100 of 100, `hello`
(x86-64 and i386), `is-ec-code`, `thread-allocation`, `x87-registers`, `jit-unwind` and
`unwind-no-progress` (ARM64EC and ARM64) pass, and `tests/win/bench.c` runs in the same time (int 0.759
to 0.779 s against 0.781 to 0.814 s, three runs each, interleaved).

**Caches from before 0008 are rebuilt once (FEX 0012).** FEX keeps its disk cache in a bucket
directory named by a hash of `FormatVersion` and the host's features, and at each start
`PruneStaleEntries` (on unless `FEX_DISKCACHEPRUNESTALEENTRIES=0`) deletes every other bucket.
0.4.0's update of FEX moved `FormatVersion` from 28 to 44, so every cache was rebuilt then; 0008 to
0011 leave it at 44, so a cache 0.4.0 wrote, which can hold blocks built from half-written code,
would have been kept. Bumping `FormatVersion` to 45 would do it in one line, but its buckets would
then be the ones an upstream FEX at 45 writes, so a later FEX update that drops the patch would load
0.4.1's caches into another codegen. 0012 instead hashes a separate `DownstreamVersion` (1) into the
bucket next to `FormatVersion`: an old cache is in another bucket, isn't loaded, and is deleted at
the next start, so the disk holds one cache, not two; and no upstream build's bucket can match. Bump
it when a downstream fix makes cached blocks unsafe without a change of upstream's version. The AOT
image caches (`CodeCache`, from `FEXOfflineCompiler`) aren't touched; Hadron doesn't make them.
Checked with the scratch prefix of the tests and with Geometry Dash's: each held one bucket from the
earlier build (`fe63fce69aa1e023`); the first start removed it and made `74181c7d43e0891a`, and the
next starts used that one.

Retest of these changes (Wine 0057 with the unblock in the loop, FEX 0012, scratch `dist-fsx4`):
`ntcontinue-x16-x17` 100 of 100 runs of 2 s with 4 threads (39M continues), `hello` x86-64 and i386.
Through `scripts/steam-run` from this branch's scripts, Geometry Dash's process had
`OPENSSL_armcap=0x3d`, and a helper started outside the game's folder (`cmd /c set OPENSSL`) printed
`OPENSSL_armcap=0x3d`. The 20 starts of Geometry Dash with Geode weren't made: Mac Steam wasn't
running, so the game ended at `SteamAPI_Init` each time.

## Voice lines in Call of Duty: World at War decode to nothing (open, #63)

Reported for 0.3.3 (Steam app 10090, 32-bit, XAudio2 2.0): voice lines are silent, and play
all at once after pausing and unpausing; the game's frame pacing gets worse at each event that
should start one. The game's sounds are xWMA, which XAudio2 (FAudio, in `libs/faudio`) decodes
with Wine's WMA decoder transform (`winegstreamer/wma_decoder.c`, GStreamer's `avdec_wmav2`).

The first idea was that the decoder keeps the end of each stream until a drain, which
`wma_decoder.c` ignored (its `ProcessMessage` was a stub). It does not: `tests/win/wma-decoder-drain.c`
decodes raw WMA packets through the transform and counts what comes out, and every packet's
frames come out of `ProcessOutput` right after `ProcessInput`; a drain adds nothing, before the
fix below or after it (3, 9 and 44 packets at 22050 Hz mono and 44100 Hz stereo, encoded by
FFmpeg, and Wine's `dlls/mf/tests/wmaencdata.bin` from the Windows encoder; i686 and aarch64).
gst-libav sets `AV_CODEC_FLAG2_SKIP_MANUAL` for WMA and does not collect FFmpeg's last frame on
a drain (`gstavauddec.c`, gstreamer issue 1474), so there is nothing left to drain. The source
reader drains at the end of a stream; it got all but 9 to 19 samples of what the transform gives.

What the stub did lose is the reset between streams. With the bit reservoir (the Windows
encoder's streams, and what FAudio declares for xWMA), the bytes of a frame that continues in
the next packet stay in libavcodec, so a second stream on the same decoder came out one frame
longer (24576 samples instead of 23552 for `wmaencdata.bin`), the first frame made from the end
of the old stream, and a flush did not drop it. Wine patch 0047 drains and flushes the
`wg_transform`, as the video decoder does; the second stream then gives 23552, after a drain and
after a flush. FAudio does not drain between the buffers of a voice (only when the voice is
destroyed), so a second buffer queued on one xWMA voice still starts with that extra frame; that
would be a change to FAudio.

None of it explains the game. Its log has about 2,200 `transform_ProcessMessage` fixmes; per
decoder, most voices get one `NOTIFY_START_OF_STREAM`, which FAudio's `decode_wma` sends only
while it has no output for the buffer. Two voices get 944 and 834 of them, one per mixing pass
for about nine seconds each, with no output at all, and each run starts right after a burst of
libavcodec errors (`block_len_bits 6 out of range` and the like, the only such errors in the
log): FAudio pushed the whole buffer in one pass and the decoder rejected every packet. The test
reproduces that kind of failure by declaring the wrong format: `wmaencdata.bin` with 2500 or 6000
bytes a second instead of its 4003 decodes to 0 samples with 15 to 17 errors, and an FFmpeg
stream declared with FAudio's flags (`0x1f`, bit reservoir and variable block length) to 0 with
242. FAudio declares fixed codec flags for xWMA and corrects `nAvgBytesPerSec` to a table of
rates (`fixup_wma_bitrate`); a format of the game's that does not match either would give this.

Wine patch 0053 logs what is needed to find out. When a buffer of an xWMA voice gives no output by
the end of its stream, or a decoder call fails, FAudio writes four `err:faudio:report_failure`
lines, once per voice (FAudio's voice, not the game's `IXAudio2SourceVoice`): what failed and how
much of the buffer was pushed; the format the game passed to `CreateSourceVoice`, with `cbSize`
and its extra bytes in hex, which FAudio drops when it turns `WAVE_FORMAT_WMAUDIO2` into an
extensible format; the media type FAudio gave the decoder, with the corrected bytes a second and
the codec data; and the buffer's packets, decoded sizes, play and loop range and first 16 bytes.
A buffer that decodes costs one comparison after the decode loop and logs nothing.
`tests/win/xwma-voice.c` plays packets on two voices through XAudio2 2.9, each with the buffer
queued twice and a volume meter on it. `wmaencdata.bin` declared as what it is (22050 Hz stereo,
1487-byte packets, 4003 bytes a second) sounds and logs nothing, on i686 under FEX and on aarch64.
Declared as 44100 Hz it is silent, with the game's pattern (libavcodec's `next_block_len_bits 5
out of range`, 214 `NOTIFY_START_OF_STREAM` fixmes a voice over two buffers) and one report for
each voice (i686):

```
err:faudio:report_failure voice 007AEAE0: no output at the end of the stream, 4461 of 4461 bytes pushed.
err:faudio:report_failure voice 007AEAE0: the game's format: tag 0x161, 2 channels, 44100 Hz, 4003 bytes/s, block align 1487, 16 bits, cbSize 0, extra bytes none.
err:faudio:report_failure voice 007AEAE0: given to decoder 007AB8FC: {00000161-0000-0010-8000-00aa00389b71}, 2 channels, 44100 Hz, 4000 bytes/s, block align 1487, 16 bits, codec data 000000001f0000000000000000000000.
err:faudio:report_failure voice 007AEAE0: buffer 007ACE50: 3 packets, decoded bytes 31400 after the first, 94208 in all, play 0+0, loop 0+0 x0, starts 09000177e9480c8444884a4064222443.
```

An FFmpeg stream (44100 Hz stereo, 278-byte packets, 6000 bytes a second, codec flags `0x0001`)
played the same way is silent and reported too, its codec data given to the decoder as
FAudio's `0x1f`.

What to ask the reporter, with a build that has 0053: a report (Save a report in the app) of a
session that reaches a silent voice line, and the four lines for each silent voice from it. If
the game's format and what the decoder was given differ (bytes a second, or extra bytes in
place of which FAudio declares its flags), that is the candidate. `xwma-voice.exe` takes the
game's rate, channels, block align and bytes a second, `wma-decoder-drain.exe` also codec data in
place of FAudio's. Both need the game's own packets, cut from its sound files, which the buffer's
first 16 bytes can find.

No call in the path blocks. Measured in the test (i686 under FEX, then aarch64), before and after
the patch alike: `ProcessOutput` at most 0.6 ms (0.2), `ProcessInput` 0.1 ms (0.2 on i686 with
the patched DLL, which FEX had not translated before; 0.00 on aarch64), a drain 0.05 ms,
`ReadSample` at most 2.8 ms (0.3), creating a decoder 0.8 ms (about 18 ms for the first in a
process, which loads GStreamer's plugins), destroying one 0.05 ms. FAudio runs `decode_wma` on its
mixing thread holding the voice's buffer lock, which the game's `SubmitSourceBuffer` and `GetState`
on that voice also take, and destroys a voice's decoder holding the engine's source lock. A voice
whose packets all fail is decoded in a single pass, every packet of the line at up to 0.2 ms each
in the test; whether that is the game's hitch was not measured.

Seen while testing: about one run in four of the test hung at process exit, after `MFShutdown`,
with one thread left waiting (`NtWaitForAlertByThreadId`); the test now ends with
`TerminateProcess`. Not looked into.

## Mesa moved to main of 2026-11-23 (#74)

The Mesa pin moves from `30da39187d` (2026-09-30) to `b7f76842460`, Mesa main on 2026-11-23:
3,975 commits later, 45 of them in KosmicKrisp. The queue goes from 89 patches to 79.

Ten patches left it, because upstream has the same change or its own fix of the same bug:

| Old | What | Upstream |
|---|---|---|
| 0004-0009 | The geometry shader merge request !44786, by its author | merged as `9a40f0c6150`, `5c145789399`, `531e208d92e`, `14f59d06388`, `2d817e53680`, `d9d36e788e8`, in their reviewed form |
| 0037 | Zink looks the pipeline up again when only the vertex layout changed, on a driver without dynamic vertex input | `fd12422cce0` (vertex input as a draw atom, which marks the pipeline dirty in that case) |
| 0083 | Zink's races between a batch's submission and waits on its usage | merge request 45147: `aa6740cae14` (broadcast under the usage mutex), `c103abf4193` (wait in a loop on the condition), `5c3c8e94c0c` (read `unflushed` before `usage`, both atomic), `ac3c0d9870a`, `ca96e474477` |
| 0087, 0089 | Cherry-picks of upstream fixes | `bb172922a46`, `1d396c4031a` |

One more left because a later patch had undone it: 0070, the first workaround for the indirect
dispatch bug, which 0076 (now 0068) replaced line for line (below). One is new: 0079, a fix in the
Metal emitter that upstream's scalarized tessellation outputs needed (below).

The rest were rebased with `git am -3`. Where upstream had changed the code they touch, they now
follow upstream's version:

- KosmicKrisp's geometry shaders as merged moved `outputs_written` out of the vertex shader info,
  compile the rasterization shader as the stage's own MSL, and pass a new `apply_wa19` flag to
  `kk_compile_msl` and `kk_compile_shader`. The transform feedback, statistics, 64-bit atomics,
  flat input and depth bounds patches (0008, 0013, 0022, 0059, 0076) take their place in that
  code; the count and transform feedback passes of the geometry shader and the fragment shader
  variants pass the flag on as the stage they come from would.
- Timestamp pools (0003) split their counter heaps inside upstream's new guard for GPU captures,
  which use no counter heaps.
- Sampler min/max emulation and the 32-bit LOD bias (0012, 0073) sit beside upstream's native LOD
  bias from Apple family 10 on (`4d1b5322870`): the bias is still lowered in the shader below
  family 10, now in 32 bits, and is 0 in the descriptor above it, as upstream has it.
- Compute shader derivatives (0020): NIR's texture lowering now passes its options to the
  gradient helpers (`80431817a40`, for drivers whose texture size query needs a callback), so the
  exported `nir_tex_gradient_lod` takes them too; KosmicKrisp passes empty options.
- 64-bit image atomics, residency views, 3D render views (0023, 0026, 0053, 0061): upstream
  replaced `mtl_new_texture_view_with_no_swizzle` with a flag, gave format table entries a GPU
  family, moved the input attachment view into its own usage-gated block and computes usage per
  aspect; the patches use all of that.
- The EGL window surfaces on a Metal layer (0030) follow EGL's rework: no `_EGL*` typedefs, loader
  interfaces as `struct dri_loader_funcs` without an extension base, no `get_dri_drawable` in the
  platform table, and `swap_buffers` with damage rectangles, which go to `kopperSwapBuffers` as on
  X11 and Wayland.
- libkk kernels (0059, 0049, 0066) pass the alignment that `poly_heap_alloc` now takes (16, what it
  used to apply itself) and the read-only sink address `poly_index_buffer` now takes.
- Depth bounds (0076) use upstream's `kk_gpu_supports_depth_bounds` instead of a second helper of
  their own, and report `depthBounds` on every family. Upstream added `kk_fake_depth_bounds`, a
  driconf option that reports the feature without the test for idTech games (`5ecabeae837`); with
  the real test reported everywhere it does nothing here.

Upstream also found the mechanism behind the Metal bug that 0068 works around (and 0063 did
before it): under `dispatchThreadsWithIndirectBuffer`, registers that the compiler spills to
threadgroup memory read back as zero beyond the first few bytes, on M1 and M2 only (Apple
feedback FB25516856). Its workaround, `KK_WORKAROUND_19` (`a8ea6555e28`), adds an unused
threadgroup argument to the shaders that feed a geometry shader, which stops the spilling. 0068 is
kept; the old 0063, which 0068 had undone line for line, is dropped (the queue's tree is the same
without it). Checked on the M2 Pro (Apple family 8, where `KK_WORKAROUND_19` is on), with Mesa's
shader cache off, since its key does not include the workarounds (a cached shader from a run with
other workarounds is reused, which made one comparison look fixed when it was not):

- With neither (0063 and 0068 reverted, `MESA_KK_DISABLE_WORKAROUNDS=19`), the tests the two
  patches cite fail again: Vulkan `clipping.user_defined.*.vert_tess_geom` (6 fail) and
  `tessellation.geometry_interaction.limits.output_required_max_geometry` (timeout); ES 3.1
  `per_patch_block_array` (9) and `tessellation_geometry_interaction.feedback` (6) fail and its two
  `limits` tests time out; OpenGL 4.6 `geometry_shader.primitive_counter.*_rp` (8) and
  `gpu_shader_fp64.fp64.varyings` fail and `.max_uniform_components` times out.
- With upstream's workaround alone, all of them pass (82 Vulkan, 40 ES 3.1, 21 OpenGL 4.6).
- An indirect tessellation draw is not covered by it. `tests/mac/gl-tess-indirect.sh` draws 1,024
  patches with `glDrawArraysIndirect` and with `glDrawArrays`, with vertex and control shaders
  that hold N floats live, and compares the two. With upstream's workaround
  alone, 676 of 1,024 patches differ at 60 and 64 floats and 1,004 at 72 (none up to 56); with
  0068, none at any count. Applying `KK_WORKAROUND_19` to those two passes as well (the threadgroup
  argument, and `setThreadgroupMemoryLength` in the tessellation launch; a local experiment) also
  gives none, which confirms the mechanism. The indirect path of a tessellation draw dispatches its
  vertex and control shaders with `dispatchThreadsWithIndirectBuffer` in upstream's code too, so
  the gap is upstream's as well.

With 0068 the driver no longer makes that call at all, so on M1 and M2 `KK_WORKAROUND_19` costs a
threadgroup argument and a branch that never runs in the shaders before a geometry shader. It is
left as upstream has it rather than removed by another patch. Offering 0068 upstream, or
`KK_WORKAROUND_19` for the tessellation passes, would close upstream's gap.

Build requirements did not change: the same meson options, LLVM 23, libclc, SPIR-V tools and
Python modules configure and build both KosmicKrisp and Zink.

Checked on an M2 Pro with macOS 27.0.1, against the installed 0.4 test build:

- Every commit of the queue builds on its own: KosmicKrisp for each, and Zink as well for each one
  that touches code Zink shares.
- `vulkaninfo`, with and without `MESA_KK_EXPERIMENTAL=dgc,xfb,sparse`: the same extensions,
  features and limits, except `storageInputOutput16`, which upstream reports now (`26e66124a0b`).
  (The heap budget differs too, but it follows the memory the system has free at the time.)
- Vulkan CTS lists that touch what the move changed, 1 in 10 of transform feedback and sparse
  resources, everything else in full: geometry, tessellation, clipping and transform feedback
  (14,979 tests: 1,885 pass, no failure); `dgc.ext` (266 pass, the 6 known `_lib` crashes); a third
  of the query pool list with every timestamp test (6,050 pass); every LOD bias, min/max reduction,
  compute derivative, border colour and `max_varyings` test (154 pass); format properties (the
  same 111 failures as `vk-full-r4`, test for test); half of the 64-bit atomic tests (316 pass); input attachments
  (857 pass); the 26,830 depth bounds cases of `dbounds-full-range-all` (1,986 pass, the rest not
  supported, the same case for case).
- The depth bounds emulation first drew wrong: draws that do not write depth read zeros for the
  depth (`tests/mac/vk-depth-bounds-msaa.sh` and `-memory.sh` failed, and one CTS case). Upstream
  now makes an input attachment view only for images that are used as input attachments
  (`181fc89ccab`), and the emulation reads the depth attachment through that view. 0076 now makes
  it for depth views that are attachments too, when the test is emulated; both scripts and
  `tests/mac/vk-ubo-range-past-end.sh` pass.
- OpenGL on Zink: `tools/zink-test` gets 4.6 core and compatibility contexts and draws its
  triangle right. One test in 20 of the OpenGL 4.6 (744 pass), ES 3 (2,126 pass, 1 warning) and
  ES 3.1 suites (1,746 pass, 2 fail).

Found by that ES 3.1 sample, and fixed by 0079: all 18 `tessellation.user_defined_io.per_vertex_block`
tests failed (in the evaluation shader, the check of `teBlock[0].blockS.y`). They passed with
upstream's `26e66124a0b` reverted, which turns the inputs and outputs of the tessellation control
shader into scalars. The scalars were not the bug; they exposed one in the Metal emitter:

- Zink packs varyings: here it put the control shader's per-vertex block into `VAR0` and into the
  components of `gl_Position`, which the stages do not use otherwise (`ZINK_DEBUG=spirv`: the
  output `blockS` is decorated `BuiltIn Position`), and writes the block a piece at a time, each a
  read-modify-write of the slot. The Vulkan versions of the tests have no such packing, so they
  passed.
- The NIR before and after scalarization is the same program, and so is the NIR handed to the
  Metal emitter (printed before `nir_to_msl`, a local change): every store and load goes to the
  right address of the control shader's output buffer.
- The MSL is not (`MESA_KK_DEBUG=msl`): the emitter typed each global load and store after its
  value, so the scalar code stored `*(device float*)p = v` and then read `*(device uint*)p`.
  Metal's compiler applies C++'s type-based aliasing rules: a store through a `float` pointer
  cannot change what a `uint` pointer reads, so it reused the value read before the store, and the
  shader wrote the old contents back over `blockS.y`. A ten-line kernel shows it with `xcrun metal
  -O2 -S -emit-llvm`: the second load is gone; with `-fno-strict-aliasing`, or with both accesses
  typed `uint`, it stays. This is the language's rule (the Metal shading language is based on C++),
  not a Metal bug. The vector code before `26e66124a0b` also mixed `packed_uint2` and
  `packed_float2` at one address and was right by luck.
- 0079 makes the emitter's type inference give every `load_global` and `store_global` an unsigned
  integer type of its size, as it already did for shared and scratch memory: values are bitcast
  into and out of memory, and all accesses to device memory have one type.

With 0079 the 18 pass. The ES 3.1 tessellation and geometry groups (655 pass, 149 not supported),
OpenGL 4.6 `tessellation_shader` and `geometry_shader` (278 pass), the Khronos ES 3.1 tessellation
and geometry tests (275 pass, 1 fail, below) and the Vulkan geometry, tessellation, clipping and
transform feedback lists (1,885 pass, the rest not supported, as before) have no other failure.
Since every shader that touches device memory changes, also one ES 3.1 test in 10 (3,485 pass, no
failure) and one in 50 of the Vulkan `ssbo`, `compute`, `spirv_assembly`, `memory_model` and
`binding_model` lists (3,531 pass, nothing new against `vk-full-r4`). The full suites are still to
run on it.

Khronos ES 3.1 `geometry_shader.layered_fbo.fb_texture_invalid_level_number` fails with the new
Zink, with or without 0079. The suite's test is wrong, and Mesa's new behaviour is right. The test
makes 3D and 2D array textures with two levels by `glTexStorage3D`, attaches level 2 of each with
`glFramebufferTexture` and expects `GL_INVALID_VALUE`. Zink on KosmicKrisp gives an ES 3.1 context
(it does not reach 3.2). With the Zink of the 0.3.3 runtime, the call gives `GL_INVALID_VALUE`;
with the new one it gives no error, and `glCheckFramebufferStatus` gives
`GL_FRAMEBUFFER_INCOMPLETE_ATTACHMENT` (a short EGL program, both against the new KosmicKrisp).
The change is upstream's `384eddfdbf7` ("mesa: check right levels depending on the context"):
Mesa used to require level < `TEXTURE_IMMUTABLE_LEVELS` for an immutable texture in every API,
and now does so only on desktop OpenGL and ES 3.2. ES 3.1's section 9.2.8 asks only that the level
be no larger than log2 of `MAX_3D_TEXTURE_SIZE` (3D) or `MAX_TEXTURE_SIZE` (2D array); the
`TEXTURE_IMMUTABLE_LEVELS` condition first appears in ES 3.2's 9.2.8, and `OES_geometry_shader`
refers to 9.2.8's "supported texture level". On ES 3.1 such an attachment is legal and leaves the
framebuffer incomplete. The commit names this test as one it breaks; VK-GL-CTS fixed the test on
2026-11-06 (`b62f70f03ae4`, Khronos issue 7122), on its main branch only, after the 1.4.6.2 that
Hadron builds and in no release yet. The fixed test expects exactly what the new Zink does. Mesa's
main of 2026-11-25 has the same `fbobject.c`. Nothing to fix in Mesa; the failure goes away with a
CTS that has the fix.

Old numbers to new: 0001-0003 stay; 0010-0036 are now 0004-0030 (six less); 0038-0069 are
0031-0062 (seven less); 0070 is dropped; 0071-0082 are 0063-0074 (eight less); 0084-0086 are
0075-0077; 0088 is 0078. 0079 is new. The documents now use the new numbers; the few dated notes
that name a range of the queue as it was then say so.

## Node and Electron stopped with "open EBADF" when their output was a pipe (fixed, #70)

Riot Client, and any Node or Electron program, stopped at once with `open EBADF` when Hadron logged
it. `scripts/play` with `HADRON_LOG` points the game's stdout and stderr at a FIFO read by
`scripts/logcap`, and Wine makes a Unix descriptor it is given into a file object, which
`GetFileType` reports as `FILE_TYPE_PIPE` (`get_device_info`: `S_ISFIFO` or `S_ISSOCK`). Node takes
such a standard handle for a pipe and libuv opens it with `SetNamedPipeHandleState(PIPE_READMODE_BYTE
| PIPE_WAIT)`. On Windows the handle is an anonymous pipe, a named pipe end in byte mode, and that
succeeds. In Wine the server's `set_named_pipe_info` took only named pipe ends and failed with
`STATUS_OBJECT_TYPE_MISMATCH`, error 6, which libuv turns into `UV_EBADF`; querying the mode
(`FilePipeInformation`, which `GetNamedPipeHandleState` reads) failed with
`STATUS_NOT_IMPLEMENTED`. Neither upstream Wine (to 11.22, which moved setting the mode into the
server's `set_file_info`) nor Proton's Wine (`bleeding-edge`) handles it.

Wine patch 0048 answers on such a handle what a pipe from `CreatePipe` answers: its mode is byte mode,
blocking; setting that mode succeeds, message mode fails with `STATUS_INVALID_PARAMETER` as on any
byte pipe, and the access checks are the named pipe's (`FILE_READ_ATTRIBUTES` to query,
`FILE_WRITE_ATTRIBUTES` to set). The server answers it, from the file's `st_mode`, so ntdll now sends
`FilePipeInformation` queries there for every handle. Patch 0049 gives the standard handles that are
pipes the access `CreatePipe` gives the same end: the read end also `FILE_WRITE_ATTRIBUTES`, the
write end also `FILE_READ_ATTRIBUTES`. Without it `GetNamedPipeHandleState` on stdout failed with
`ERROR_ACCESS_DENIED`. Each end of a CreatePipe pipe then has the same access as the standard handle
of the same direction (0x120189 and 0x120196).

`tests/win/stdio-pipe.c` checks a `CreatePipe` pair, then each standard handle that is a pipe, against
the same expectations. Run with the release runtime, 2026-11-23:

| Standard handles | Before | After |
|---|---|---|
| stdin, stdout, stderr pipes (`echo \| stdio-pipe.exe 2>&1 \| cat`), x64 and arm64 | 15 failures: set 6, query `c0000002`, access lacking | 0 failures |
| stdout, stderr on a FIFO with a reader, as `play` does | 10 failures | 0 failures |
| socket pairs (Python `socketpair`) | not run | 0 failures |
| the same pipes through `cmd /c` (inherited by a child) | not run | 0 failures |
| stdout a regular file | skipped | skipped |

Open: non-blocking mode (`PIPE_NOWAIT`), which Windows allows on an anonymous pipe, is refused with
`STATUS_NOT_SUPPORTED`, as the file's reads and writes are made on the Unix descriptor, which
blocks. `FilePipeLocalInformation` (`GetNamedPipeInfo`, the instance count of
`GetNamedPipeHandleState`) is still unanswered on these handles: its quotas and free space are not
known for a Unix pipe, and a made-up value would mislead programs that wait for write space. Riot
Client itself was not started with the fix.

## A fixed-base executable reaching 0x16c000000 never loaded: the main thread's stack (fixed, #71)

Black Myth: Wukong never started: `wine: 140000000-16c3d0000 still in use after 32 restarts`, then
`failed to create main module ... b1-Win64-Shipping.exe, status c0000018`. Its 708 MB executable has
no relocations, so it needs 0x140000000-0x16c3d0000, and patch 0042 (#56) starts the loader again
while anything is mapped there. What was there every time is the main thread's stack. Listing the
regions of a plain program at `main()` (`mach_vm_region_recurse`, 400 starts) shows macOS placing
the stack's top at random between 0x16ae10000 and 0x16fddc000, with 8 MB of stack below it and,
under that, 56 MB more of the same reservation (`VM_MEMORY_STACK`, no access, what `vmmap` calls
Stack Guard), the room the stack may grow into when `RLIMIT_STACK` is raised. 64 MB below a top of
at most 0x16fe00000 is always below 0x16c3d0000: every start had the reservation in the range, and
129 of the 400 the 8 MB of stack itself. Hogwarts Legacy's range ends at 0x15bcc2000, below all of
it, and was only hit by libmalloc (#56).

An executable that sets its main thread's stack size (`ld -stack_size`, `LC_MAIN`'s `stacksize`) gets
that much stack and one guard page below it, nothing more, and `setrlimit(RLIMIT_STACK)` then fails
with `EINVAL`. Wine never sets `RLIMIT_STACK`, and no Windows code runs on that stack: on macOS the
process's first thread runs the Core Foundation run loop (`apple_main_thread`), and Wine's own main
thread is a new one with a Windows stack. Wine patch 0050 links the arm64 loader with `-stack_size
0x800000`, the 8 MB it had. The stack region is then 8 MB and 16 KB; 104 of 300 starts of a probe
linked that way had it in Wukong's range, and the loader starts again for those as it does for
libmalloc's region. The patch also touches `loader/main.c`'s comment, so that an existing build
tree relinks the loader: `make` reruns configure when `configure` changes but does not relink an
executable whose flags alone changed.

Shrinking the reservation from the loader at run time, or unmapping the part in the range, would
leave the kernel believing the stack may grow there: a later `setrlimit` would change the
protection of whatever was mapped in its place, the game's image. Placing the stack elsewhere is not
possible: `LC_MAIN` takes only a size, and no public `posix_spawn` attribute sets a location.

`tests/win/fixed-base.c` built with `-DBULK_SIZE=0x2c3c0000` maps at 0x140000000-0x16c3d7000.
With the release runtime and the loader signed as its bundle is, 2026-11-23:

| Test | Before | After |
|---|---|---|
| fixed-base, Wukong's size, direct starts | 0 of 20 loaded (32 restarts each) | 30 of 30 |
| the same, 30 starts as a child | not run | 0 of 30 failed |
| fixed-base, Hogwarts' size, direct / as a child | not run (#56: 30 of 30, 0 of 40) | 30 of 30 / 0 of 30 failed |
| is-ec-code, a 32-bit hello | not run | pass |

In a running Wine process `vmmap` shows thread 0's stack as 8192K with a 16K guard. The game itself
was not started.

## Wine 11.22 (#73)

Wine moved from 6880117619 (wine-11.18-246) to the wine-11.22 release (9f8c4ae4d3, 2026-11-13),
1034 upstream commits, and the queue from 56 patches to 51. Upstream reworked the address space in
those releases (Alexandre Julliard, from 35a1ff5be8 to 5ab6d627ee): the reserved areas are one
array of states, the whole low 8 GB is reserved on 64-bit, top-down allocations take a range of
their own below 0x7ff600000000 that grows down 4 GB at a time, allocations and executable bases are
randomized, and `WINEPRELOADRESERVE` is set for 32-bit executables only. winemac's window surfaces
became IOSurfaces (b77a5f9b60), and setting `FilePipeInformation` moved into the server's
`set_file_info` (b7547f964c).

Dropped, as upstream has them:

| Old | Patch | Upstream |
|---|---|---|
| 0024 | wine.inf: VC runtime 14.51.36247 (#26) | 08cb610c0d, the same values with Version "14.51.36247.00" |
| 0038 | winemac.drv: HORZRES and VERTRES not doubled in Retina mode (#45) | d9590c210a |
| 0040 | ntdll: top-down allocations above 4 GB (#48) | superseded by the rework (1cae1f531b, 3480ed6ff1, 169fba59a7): a top-down request no longer falls into the loader's low reserve |
| 0044 | imm32: aliased HKLs not an IME (#52) | a07e981c59, of which it was a copy |
| 0048 | winemac: autorelease pools in the WineMetalSwapChain wrappers | 1300ec99c7 |
| 0049 | ntdll: threadpool worker timeout 60 s | c37cb58e4c |

Adapted to upstream's new code:

- 0003 (`WINE_HIGH_USER_SHARED_DATA`, the `--dev` build): `mmap_init()` is gone; the low allocation
  range now starts empty at 0x7000000000 and grows up from there. Compiled, not run.
- 0005 (16 MB below the top): only the lower host limit is left, as there is no top-down area at the
  top any more. A top-down request that does not fit the new range still goes to the highest free
  address.
- 0042, before 0046 (the loader starts again while a fixed-base range is in use, #56, #71): ntdll set
  no `WINEPRELOADRESERVE` for a 64-bit executable any more, so the loader had no range to check. On
  arm64 macOS ntdll now sets it for a 64-bit executable that is only mapped at its base (relocations
  stripped or no dynamic base, the test `map_image_view` makes since 8eb8dd9977).
- 0045, before 0051 (the letterboxed surface, #66): the surface is an IOSurface given to the layer
  whole, drawn unscaled from the corner (`NSViewLayerContentsPlacementTopLeft`), with no image to
  crop. The surface is rounded up to 128 pixels, 3072×1920 for a 3024×1701 letterbox, so the
  `contentsRect` is now worked out from the surface's size. Worked out from the letterbox's, as
  before, the picture came out 17 rows too low: letterbox-gdi's marked quarter on rows 132–997
  at 1280×720, against 132–980 with the old Wine.
- 0048, before 0054 (pipe mode on Unix pipes, #70): `set_named_pipe_info` is gone; a Unix pipe or
  socket now answers in the file object's `set_file_info`, whose request checks
  `FILE_WRITE_ATTRIBUTES` itself.
- Context only: 0002, 0014, 0015.

New, 0051: `alloc_free_area`, upstream's new search of the free areas, searched each area top-down
from the request's upper bound down to the area's own start, which can be below the request's lower
bound. `tests/win/thread-allocation.c` asks `VirtualAlloc2` for 64 KB top-down within
0x1000200000–0x10005fffff, inside the host's guard mapping at 0x1000000000–0x7000000000 (#28), and
got 0x17fe00000. The patch starts the search at the lower bound, as the bottom-up search does; the
request then fails, as it does with the old Wine. Upstream's master (2026-11-20) has the same code.

The others moved down one to six numbers: 0025–0037 are 0024–0036, 0039 is 0037, 0041–0043 are
0038–0040, 0045–0047 are 0041–0043, 0050–0056 are 0044–0050. The entries above name the new
numbers, except where they describe a dropped patch.

Tests, 2026-11-23, M2 Pro, macOS 27, one prefix per runtime (`scripts/wine-run`'s environment), the
loader signed as its bundle is. "Old" is the runtime in `dist/` at the time (the 11.18 queue with
0001–0056), "new" the same runtime with this Wine:

| Test | Old | New |
|---|---|---|
| `wineboot -u`, `cmd /c ver`, syswow64 `cmd` through FEX | pass | pass |
| hello, x64, i386, arm64 | pass | pass |
| is-ec-code (#49) | pass | pass |
| top-down-low-memory (#48) | pass, blocks from 0x7ffe7f000000 down | pass, blocks from 0x7ff56fe30000 down (no 0040) |
| decommit-zero x64 and i386, decommit-neighbours (#42) | pass | pass |
| shared-section, 4 KB alignment (#43) | private copy, as expected | the same |
| wma-decoder-drain, arm64 and i686 (#63) | 23552 / 23552, second buffer 24576 | the same |
| stdio-pipe: pipes x64 and arm64, FIFOs (#70) | 0 failures | 0 failures |
| console-title through hadron-steam.exe (issue #184) | pass | pass |
| fixed-base, Hogwarts' size, 30 direct / 30 as a child (#56) | 0 / 0 failed | 0 / 0 failed |
| fixed-base, Wukong's size, the same (#71) | 0 / 0 failed | 0 / 0 failed |
| odd-mode-dpi (#54), display-report (#45, `HORZRES` 3024) | pass | pass |
| thread-allocation (#28) | pass | pass (without 0051: a bounded top-down request got 0x17fe00000) |
| test-wine-address-search, host gaps injected, arm64 / x64 (#28) | pass, threads 0.46–0.54 / 0.96–1.06 ms | pass, 0.05–0.07 / 0.05–0.09 ms |
| gltri (Zink), d3d11tri (DXMT), d3d9tri | 102, 121, 114 fps | 119, 121, 120 fps |
| letterbox-gdi 1280×720 | picture rows 132–1832, quarter rows 132–980 | before the `contentsRect` fix: picture rows 132–1832, quarter 132–997; with it: not captured (the screen was locked) |

Not tested: the final 0045 on screen, games, the `--dev` build, d3d11fs and d3d9fs, Vulkan and D3D12, Steam's overlay
(0025), and the minimization and window-level patches (0026, 0028) against upstream's rework of
inactive window commands (c63ff8b706 to 1fd19f83c8).

What games may notice from upstream: allocations are placed at random, above 4 GB for a 64-bit
program with high-entropy ASLR, and an executable with relocations and a dynamic base no longer
loads at its preferred base.
winemac draws window surfaces through IOSurfaces, sends IME updates from the main thread
(8b2f29dfc2) and updates the clipboard asynchronously; win32u creates OpenGL compatibility contexts
by default (72a296b688) and gives macOS extra root contexts (cc91be7b65); ARM64EC gained XSTATE in
its contexts (fc0d79cf5b and the commits around it), which FEX's x64 code sees.

## An executable based at 4 GB never loaded: the page zero reaches past 4 GB (fixed, #75)

Forza Horizon 4's first start runs DirectX's June 2010 redistributable, whose x64 `infinst.exe` has
base 0x100000000 and no relocations. It never loaded: `wine: 100000000-100010000 still in use after
32 restarts`, then `failed to create main module ... infinst.exe, status c0000018`. #56 put that
down to the range starting below 4 GB; it starts at 4 GB. `tests/win/fixed-base.c` linked with
`--image-base,0x100000000` (and `-DBULK_SIZE=0x10000`, 0x27000 bytes in all) fails the same way.

At `main()` of the loader (lldb with ASLR on, the bundle's own signature), `mach_vm_region` at
0x100000000 returns one PROT_NONE region from 0x4000 to the loader's image, 0x100dd8000,
0x102740000 and 0x102104000 in three starts. With the cross-architecture entitlement the page zero
is that region: it does not end at 4 GB but at the executable, which the kernel slides. Over 2000
starts of a plain probe the slide was 0x8000 to 0x4ff8000, about evenly spread, so the region
always holds 4 GB itself. The loader replaced it below 4 GB only (`low_reserve`), so its rest stayed
mapped and nothing could be mapped there; patch 0042 saw it at every start and started again in
vain. Without the entitlement the kernel raises the lowest address instead, and a mapping there
fails as well.

Wine patch 0052 makes all of the region, rounded down to 64 KB, the loader's low reserve, which
ntdll uses like the rest of the low memory: an image based there is mapped into it. 0042 leaves that
part of an executable's range out of its check. What is left is the loader itself, at 4 GB plus the
slide: an executable based at 4 GB loads when the slide is larger than the image, and the loader
starts again otherwise (by the slide's spread, a third of starts for a 16 MB image, two thirds for
64 MB). One larger than 80 MB cannot load at 4 GB here. On Linux the preloader reserves the low
8 GB, and Windows maps nothing there before the executable; an arm64 macOS executable must be
position-independent, and `ld` ignores `-image_base` for it and caps `-pagezero_size` at 4 GB, so
the loader cannot be put elsewhere.

With the release runtime's loader rebuilt and signed as its bundle is, 2026-11-24:

| Test | Before | After |
|---|---|---|
| fixed-base at 4 GB, 0x27000 bytes (infinst.exe's case), direct starts | 0 of 5 loaded (32 restarts each) | 20 of 20 |
| the same, 30 starts as a child | not run | 0 of 30 failed |
| fixed-base at 4 GB, 16 MB / 64 MB, direct, and 30 as a child | 16 MB: 0 of 5 | 20 of 20, 0 of 30 failed, each |
| fixed-base, Hogwarts' size (#56), direct / as a child | 5 of 5 / not run | 20 of 20 / 0 of 30 failed |
| fixed-base, Wukong's size (#71), the same | not run | 20 of 20 / 0 of 30 failed |
| hello x64, i386 and arm64, is-ec-code, thread-allocation (#28), `cmd /c ver`, syswow64 `cmd` | not run | pass |
| `wineboot -u` in a new prefix | the same 8 `err` lines | the same 8 |

In a running process `vmmap` shows the reserved region from 0x7ffe4000 to 0x102950000, 16 KB below
the loader's image. ntdll places each thread's data and the ARM64EC emulator stacks bottom-up above
4 GB (`virtual_alloc_thread_data`, `limit_4g`), so these now go there too, after the image: in a
trace of the 16 MB test the main thread's data went to 0x101020000, where it was at 0x7000000000
before. That moves the allocations of a program without ASLR as well. 64 MB reservations by such a
program went to 0x7001060000 and up before, as ntdll's bottom-up search started where it had
reserved room for the thread data, and to 0x4040000 only from the 65th; now they start at 0xc80000
and fill the 4 GB first, as Windows places them. Not tested: the game itself, Steam's DirectX
install, the `--dev` build.

## Forza Horizon 4 stops while its DLLs initialize, holding the loader lock (open, #76)

Two reports (Hadron 0.3.3, M4 Pro, macOS 27.3) end the same way three times: the main thread loads
the game's imports (the last ones `libcef.dll` and `xrnm.dll`), runs their initialization
(`__telemetry_main_invoke_trigger` for `commonEventLoggingLibrary_Release.dll`; ETW registrations
from code in `PartyWin.dll` and `xrnm.dll`, by address), loads `winemac.drv`, calls
`GetPackagesByPackageFamily("Microsoft.VCLibs.140.00_8wekyb3d8bbwe")` and prints nothing more.
Another thread, 13 thread ids after the main one in every run, then reports every minute that it
waits for `loader_section`, held by the main thread. The loader lock is held while a DLL is loaded
and while `DllMain`s run, so the main thread is in one of those.

The waiting thread is very likely a bystander: winemac.drv starts one in its own `DllMain` when
`SteamGameId` is set (patch 0025, the overlay's input), and a new thread waits for the loader lock
before it runs. `tests/win/dllmain-display.c` has a `DllMain` that loads the display driver (screen
size, a screen DC, a window); with `SteamGameId=1` and `DM_SLEEP=1` the same message comes from that
thread, and without `SteamGameId` none. The first message comes 5 seconds into the wait, later ones
every 60 (`RtlpWaitForCriticalSection`), and the main thread's last line comes after the first, so
it was still running then. No other thread reports waiting for the loader lock, and the main thread
reports no critical section wait of its own: whatever it waits for, if it waits, is something else.
Loading the display driver in a `DllMain` is not it by itself: the test finishes in about a second.

Not known yet: what the main thread does after the last line. A new log with
`WINEDEBUG=err+all,+loaddll,+module,+timestamp,+pid` in the game's launch options says which
`DllMain` is running (`+module` traces each call and return), and a `sample` of the game's process
taken while it hangs shows where each thread is on the native side: a server wait, the Cocoa main
thread, or FEX.

## 32-bit D3D9 games ran out of memory with Wine 11.22: snmalloc's reservations went above 4 GB (fixed, #78)

With Wine 11.22 (#73), Five Nights at Freddy's, Portal 2 and Ultimate Custom Night, all 32-bit
D3D9 on mtld3d 0.15.5, failed from Steam: mtld3d refused every texture (`the resource's
system-memory copy cannot be allocated → E_OUTOFMEMORY`) or stopped on `PageBox alloc failed`.
mtld3d v0.11 and the 11.18-based Wine of 0.3.3 did not fail. It looked like the overlay's: with the
game's overlay disabled in Steam, FNaF ran. Run directly with the overlay's libraries inserted as
`scripts/play` does (a copy of the executable, a scratch prefix), it failed in 3 of 6 starts, but
without them in 2 of 6 too, also as `memory allocation of 2048 bytes failed` and snmalloc's `Failed
to initialise thread local allocator`. The overlay changes the odds, not the cause.

Nothing of the host was in the 32-bit range. In a `+virtual` trace of a failing start, snmalloc
(the Rust allocator in mtld3d's `d3d9.dll`) reserved 4 MB with `VirtualAlloc2` and an address
requirement that gives only an alignment, `{NULL, NULL, size}`, and Wine placed it at
0x7200800000. The WoW64 layer converts such a requirement as it is: a highest address of zero went
to the 64-bit ntdll, which takes it as no limit (`mem_extended_parameters_32to64` adds the 32-bit
limit only when there is no requirement at all). The game got the low 32 bits, 0x800000, which
was not its reservation, and the trace shows the same 4 MB commit at 0x800000 again and again.

Wine 11.18 placed such a request in the low reserve below 4 GB, as bottom-up searches started at
the bottom. 11.22 grows the reserved areas when they run out (3480ed6ff1) and starts bottom-up
searches in the part reserved last (a `static hint`). ntdll takes each thread's 64-bit data above
4 GB (`virtual_alloc_thread_data`, `limit_4g`), first from the part of the page zero above 4 GB
(#75, 0 to 80 MB by the loader's slide, about 1 MB a thread). When that is used up, the low range
grows past the shared cache and the host's guard at 0x1000000000–0x7000000000 (#28), 113 steps of
4 GB to 0x7200000000 in that trace, and from then on every such request lands there. So a game
fails when it has started enough threads before snmalloc reserves its first chunk, which depends on
the slide and on the threads Steam and the overlay add. Without 0052 the page zero above 4 GB was
not in the low reserve and it failed every time. A top-down request with no highest address went
above 4 GB with the old Wine as well.

On 64-bit Windows a WoW64 process gets memory only below its own highest address. Wine patch 0054
applies the process's limit (2 GB or 4 GB) when a requirement leaves the highest address at zero,
in `NtAllocateVirtualMemoryEx` and `NtMapViewOfSectionEx` from 32-bit code in the same process,
as it already did with no requirement. Upstream's master (2026-11-24) has the same code.
`tests/win/wow64-address-requirements.c` (i686) starts 128 threads, then reserves with an alignment
only, with an empty requirement, and top-down, and checks that Wine has each block where the
returned pointer says.

2026-11-25, M2 Pro, macOS 27.0.1, a scratch prefix and copy of FNaF's executable, mtld3d 0.15.5:

| Test | Before (queue 0001–0053) | After (0001–0054) |
|---|---|---|
| wow64-address-requirements | fail, all four (0EC00000 and so on, nothing reserved there); with 1 thread only top-down fails; 0.3.3's Wine: only top-down fails | pass, 3 of 3 (aligned at 0x9000000, top-down at 0xFFEE0000) |
| FNaF, 15 s, overlay libraries inserted | 3 of 6 starts failed | 0 of 6 |
| FNaF, 15 s, without them | 2 of 6 failed | 0 of 3 |
| FNaF traced with the overlay | 4 MB reservation at 0x7200800000 | 179 reserving steps, all 13 of the game's `VirtualAlloc2` reservations below 0xf000000 |
| as32 free space and 1 GB reservations, VirtualAlloc2 aligned and top-down, 64 threads | pass | pass |
| d3d9tex: 300 managed 1024² textures through mtld3d | pass | pass |
| fixed-base, normal, Wukong's size and at 4 GB, 20 starts each | not run | 0 failed each |
| hello x64, i386 and arm64, is-ec-code, thread-allocation x64 and arm64 | not run | pass |
| d3d11tri x64 (DXMT) | not run | 121 fps |

Not tested: the games from Steam, Portal 2 and UCN, and a 32-bit program that asks for memory in
another process with such a requirement (left as it was).

## vkd3d-proton moved to 3.1 (#72, issue #125)

vkd3d-proton is pinned to the v3.1 tag (2026-10-28) instead of v3.0.1. Patches 0005 and 0006 were
upstream commits picked onto 3.0.1 (5505762a, 49a1e2c7) and are in 3.1, so they are dropped. The
four of Hadron's own apply unchanged, except for one line of context in 0003 (`swapchain.c`, a
`WARN` that 3.1 casts to `int`); upstream's swapchain rework in 3.1 does not touch the latency
handle code 0003 changes.

What 3.1 asks of the driver and the toolchain, and what Hadron has: maintenance5 and maintenance6
are required now (KosmicKrisp has both); `VK_KHR_shader_untyped_pointers` is enabled when present,
for NVAPI's fp16 atomics only (KosmicKrisp has it); the DLLs link `version` and `pathcch`, which
llvm-mingw has. `scripts/build-vulkan.sh` builds 3.1 with no change. 3.1 also has a cross file for
ARM64EC (c1e0926d); Hadron still builds x86_64 PE, and an ARM64EC vkd3d-proton, run natively
rather than under FEX, is the step `build-vulkan.sh` already names for later.

Checked in a scratch prefix set up as `scripts/play` sets up a D3D12 game (vkd3d-proton's DLLs in
`system32`, DXVK's DXGI as `dxgi_dxvk.dll`, KosmicKrisp with `MESA_KK_EXPERIMENTAL=dgc,xfb,sparse`),
with the shader caches off. `tools/d3d12probe.c` reports the same capabilities on both builds
(feature level 12_0, shader model 6.6) and `tests/win/d3d12bigview.c` reads back what it wrote on
both. vkd3d-proton's own suite (`-Denable_tests=true`, stress tests left out, a test that aborts or
prints nothing for 180 s is excluded and the run goes on):

| Build | Tests | Pass | Fail | Abort or hang |
|---|---|---|---|---|
| 3.0.1 with its tests | 532 | 485 | 40 | 7 |
| 3.0.1, 3.1's tests | 578 | 510 | 56 | 12 |
| 3.1, 3.1's tests | 578 | 525 | 47 | 6 |

On the same tests no test does worse on 3.1. It passes 15 that fail or abort on 3.0.1 (among them
`test_renderpass_rendering`, `test_tight_resource_alignment`, `test_write_buffer_immediate`,
`test_resource_retain_workaround`); `test_resolve_image_exhaustive_descriptors` hung on 3.0.1 and
finishes on 3.1, with the same wrong values. The remap variants of `test_update_tile_mappings` fail a
different number of checks on every run (798 to 980), on both builds. The six aborts left on 3.1
abort on 3.0.1 too: `test_texture_feedback_instructions_{sm51,dxil}`, `test_sparse_default_mapping` (an
assertion in KosmicKrisp's MSL backend), `test_fence_wait_robustness_shared`,
`test_large_texel_buffer_view`, `test_large_buffer_descriptors`. Of the tests new in 3.1, these fail
on both builds, so on the driver: `test_custom_border_color_limits_compute` (zeros from some
border colour index on), `test_structured_buffer_addressing_wrap`,
`test_conservative_ssbo_vectorization_{dxbc,dxil}_heap_desc` (vectors read one element early),
`test_fp16_rounding_behavior_legacy` (one round-toward-zero case), and
`test_query_heap_cpu_resolve_timestamp`, which aborts on 3.0.1 and on 3.1 finds the timestamps
not monotonic.

Not tested yet: a game. Teardown, the D3D12 game installed here, and Jurassic World Evolution 2
(the big structured view of #36) are the ones to run before this ships.

## mtld3d 0.15.5: a windowed resize stopped the picture for good (fixed, #69, issue #177)

Portal 2 changing its windowed resolution, and Call of Duty: World at War picking its native one,
left the window black with the sound still playing. A `sample` of the game showed mtld3d's submit
thread stopped in Wine's `segv_handler`, called from `encode_pass` (`command.rs:2748`) retaining a
pass's colour texture. Upstream's #919 (fixed in `4aa8014`, #985, mtld3d 0.15): a windowed device
that binds its back buffer or implicit depth surface by hand and then gets a `WM_SIZE` has them
destroyed and recreated by mtld3d's auto-resize, while the saved bindings keep the old handles, and
the next `Present` puts them back into the frame. The fault is on mtld3d's own Unix thread, so no
frame is submitted again and nothing is logged at the default level.

`tests/win/d3d9resize.c` does what those games do: a windowed device with an automatic depth
surface, `GetBackBuffer` + `SetRenderTarget` and `GetDepthStencilSurface` +
`SetDepthStencilSurface`, then `SetWindowPos` to three other sizes, presenting 60 frames at each
and reading the back buffer's middle pixel back after each. On the old pin (2070771 with Hadron's
patches, the 0.3.3 build) it hangs in the first `Present` after the first resize, 32- and 64-bit
alike, and a sample shows the issue's stack (`execute_submit` `encoder.rs:9125` → `encode_pass`
`command.rs:2748` → `segv_handler`). On 0.15.5 all four sizes pass and read back their colour.

The pin moved to upstream's v0.15.5 (553d758), 2026-11-17:

- Patch 0001 (system-memory vertex buffers, #18) is rebased onto upstream's `buffer.drawTimeUpload`
  (55d7097): its pre-draw flush is now `flush_bound_buffers_before_draw` /
  `flush_staged_before_draw`, and the deferred upload of a system-memory buffer runs after it.
- 0002 (`DebugSetMute`, #18) is dropped: upstream exports it at Windows' ordinal 35 since
  `665dcd7`; the new `d3d9.dll`s (i386 and ARM64X) export it.
- 0003 (display sync, #20) rebased with one conflict, in its tests' imports. `a4c67eb` moved
  mtld3d's pure layer helpers (pacing, drawable sizes) out of `macdrv` into `metal/layer.rs`, but
  `configure_metal_layer`, the refresh pass and `clear_covered_window_layers` stay in
  `metal/macdrv.rs`, where this patch and the next still apply.
- #136's patch 0004 (present rect on entering and leaving fullscreen, cover test against the view's
  bounds) applies unchanged; upstream sets no present rect. The queue is renumbered 0001 to 0003.
- The unix crate is now a library (`crate-type = ["rlib"]`, for a native d3d9 upstream is
  building), so `build-mtld3d.sh` links `mtld3d.so` with `cargo rustc --crate-type cdylib` and the
  install name upstream's `make unix-arm64` gives it. Rust is pinned at 1.99.1, the minimum the
  crates name (`rust-version = "1.99"`). mtld3d's host unit tests pass (2,741); its e2e legs need
  upstream's own Wine build and were not run.

Measured 2026-11-23 on the built-in 3024×1964 display, Retina mode on, through a copy of the
letterbox build's runtime (Wine 0050–0052) with each mtld3d, new scratch prefixes, capturing only
the test's window (`tests/mac/window-id.swift` for its CGWindowID, `screencapture -x -o -l`, then
`tests/mac/picture-bounds.swift`):

| Test | 2070771 (0.3.3) | 0.15.5 |
|---|---|---|
| d3d9fs 1280×720 | `CreateDevice` makes it 3024×1964 (the mode list has only the screen's shape); whole window | 1280×720 set; picture rows 132–1832 (1701), 132 black rows above, 131 below, as wined3d's in #66 |
| d3d9fs 1024×768 | 1024×768 set, no present rect: a 512×384-point window at the top left, under the menu bar | picture columns 203–2820 (2618), 203 black columns each side, as wined3d's |
| d3d9resize, 32- and 64-bit | hangs after the first resize (above) | 4 sizes, every read-back right |
| d3d9ex (`Direct3DCreate9Ex`, `CreateDeviceEx`, `PresentEx`, `ResetEx`, `CheckDeviceState`, a refused `D3DPOOL_MANAGED`), 32- and 64-bit | `Direct3DCreate9Ex` fails, `D3DERR_NOTAVAILABLE` | passes, read-backs right |
| d3d9tri windowed, `IMMEDIATE`, 4 s | 59 fps 32-bit, 108 fps 64-bit | 120 fps both (the panel's rate: a windowed device syncs to it, 0003) |

In one of two 1024×768 runs on 0.15.5, mtld3d logged "app deactivated, fullscreen window left in
place: registry display mode 3024x1964 restored" a second in, with nothing in the test asking for it;
the window then covered the screen in dark grey (30, 30, 30) with no picture until the device was
released. The other run, and the 1280×720 one, stayed active. Where a fullscreen game should go when
it loses focus is #178's question (Windows minimizes it); this run did not settle it.

Not tested here: games (FNaF fullscreen at 16:9 and its focus loss #178 and office edges #135,
Portal 2's resolution change, Ultimate Custom Night, ROAM for #88), 0004's `Reset` that keeps
fullscreen, an external display.

## DXMT moved to upstream main; its geometry shaders drop strips restarted at odd positions (open, #68)

The DXMT pin moved from e86484e to upstream main, 25ea28f (2026-11-23), 163 commits. Eleven of
the thirteen patches were upstream commits and are gone; Hadron's own two (display sync, and
handing other devices' swapchains to DXVK's DXGI) apply unchanged. About 120 of the commits are
DXIL and Direct3D 12 work, built only with `enable_d3d12`, which stays off. The risk is a
refactor of the DXBC converter (`IOHelper`, 4b255b7, and `VertexPuller`, 5c80192, the code that
fetches vertex attributes in the shader). Two tests compare it with the old build, both run as
x86_64 and as i686 programs: `tests/win/d3d11vfmt.c` reads back what 43 vertex formats, a
per-instance step rate, a start instance and a base vertex give, and `tests/win/d3d11gs.c` draws
points and an indexed strip through geometry shaders. Both printed the same numbers with either
build, and nothing under Metal API validation. `d3d11tri`, DXMT's own cube and Blinn-Phong
tests and `d3d11fs` (exclusive fullscreen at 1280×720) looked and reported the same, at the
display's 120 Hz.

Both builds share two gaps the tests found. A strip restarted by a cut index through a geometry
shader: DXMT's geometry stage numbers a strip's triangles by their position in the index buffer
(`dxbc_converter_gs.cpp`, whose comment says restarts "can be broken"), so a triangle after a cut
at an odd position is wound the wrong way and culled (it is drawn with culling off), and
`SV_PrimitiveID` after a cut counts positions, not primitives (5 instead of 2 in the test).
Without a geometry shader the strip is right. And `CreateInputLayout` refuses
`R10G10B10A2_UINT`, a format Direct3D 11 requires for vertex buffers: it has no attribute format
in `dxmt_format.cpp`, though the vertex puller could fetch it. Neither has been seen in a game.

## Wine 11.23: upstream's own ARM64 macOS support, and 4K pages (#81, issue #217)

Wine moved from the wine-11.22 release (9f8c4ae4d3) to wine-11.23 (6a4bd25bb9, 2026-11-27), 301
upstream commits, and the queue from 57 patches to 50. 11.23's first news item is "Support for ARM64
macOS", by Brendan Shanks (CodeWeavers): the same problems Hadron's first patches solved, solved in
Wine itself.

- The loader is built as `wine.app`, signed at build time with the cross-architecture entitlement
  and a provisioning profile if one is given (8f5129a095, e973273c0c, 3803d16659). `bin/wine` is
  now a small launcher, `tools/wine`, which loads ntdll.so and lets it start the loader.
- `__PAGEZERO` is 8 GB, with `-segalign 0x4000`, and the loader reserves all of it as the low area
  (c76ef55eb5).
- ntdll starts the loader with `posix_spawnattr_set_4k_page_size_np()`, so a Wine process runs
  with 4K pages (a5c374e572). The mode needs the cross-architecture entitlement: without it
  `posix_spawn()` fails with `EBADMACHO` (`tests` below) and the exec goes on with 16K pages.
- The custom x18 ABI is switched on when entering PE code and off in the signal handlers and the
  dispatchers (f858e69b2c, 0864ebec92, 853419aaec, d6e8b8ee55), as Apple's `<os/arch/arm64.h>`
  asks: x18 is a normal register only on the PE side, and switching to the state already set
  aborts the process.
- W^X: `write_exec_disallowed` is detected at start, exec+write memory is mapped writable, and a
  page flips to executable on an execute fault and back on a write fault (9d639791ac, Alexandre
  Julliard).

Dropped, as upstream has them:

| Old | Patch | Upstream |
|---|---|---|
| 0001 | configure: default 4 GB `__PAGEZERO` | c76ef55eb5, an 8 GB one |
| 0052 | loader: reserve all of the page zero (#75) | c76ef55eb5 reserves the page zero, measured from its segment |
| 0002 | ntdll: flip exec+write pages between RW and RX | 9d639791ac |
| 0006 | ntdll: concurrent W^X flips | 9d639791ac: a fault on a page another thread already flipped is fixed up again |
| 0004 | ntdll: custom x18 ABI on every thread | f858e69b2c and the three after it; with both, ours would switch an already enabled thread on again, which aborts |
| 0019 | makedep: resources of ARM64EC-only modules | 3eb7946595 links the architecture-independent resources into every build; the same 197 aarch64 and 209 i386 DLLs carry a version resource |
| 0041 | win32u: approximate a DPI ratio | `struct ratio` is two `int`s now and `make_ratio` no longer asserts; odd-mode-dpi sets 126 modes, none wrong |
| 0050 | configure: the main thread's stack size (#71) | the 8 GB page zero keeps the stack out of the range of a fixed-base executable such as Wukong's |

Rebased onto upstream's code:

- 0004, before 0008: only the part that finds ntdll.so next to any `<name>.app`, which Hadron's
  links in bundles named after a program need (0017). The low reserve it claimed is upstream's.
- 0007, before 0011 (MAP_JIT buffers for FEX's JIT): on upstream's W^X handling. `VPROT_EXECMODE`
  now only marks the host pages of a JIT view that are MAP_JIT-backed; ordinary exec+write memory
  flips as upstream does it.
- 0028, 0029 (partial decommits on 16K hosts) and 0021 (minimizing): context only; 0021 no longer
  discards `WINDOW_GOT_FOCUS`/`WINDOW_LOST_FOCUS`, which upstream removed (caded8fea7, 7500e105b1).
- 0036, before 0042 (start again while a fixed-base range is in use): a range below the end of the
  page zero is in the low reserve, and starting again keeps the 4K page mode (`exec_self()`, also
  used by 0035's restart for the library path). A plain `execv()` drops the mode.
- 0049, before 0057 (keep signaling until the full-context return, #80): the slow path leaves the
  custom x18 mode before it calls into the system, as upstream's does, and `usr2_handler()` goes
  through `leave_handler()` when it ignores a signal, so that a stray one that interrupts PE code
  returns to it in the custom mode.

New, 0050: the loader switches to 4K pages when it was started with 16K ones. Upstream starts
processes through its launcher or through ntdll, which both use the 4K mode; Hadron starts the
loader directly, through `bin/wine` and the links named after programs, and the first test runs
had `host page size: 16k` in `WINEDEBUG=trace+virtual` until this patch. Without the entitlement it
goes on with 16K pages.

`scripts/build-wine.sh` follows the new install: Wine's `make install` signs `wine.app` ad hoc
again, so the script reads the profile, certificate and hardened-runtime flag before installing
and wraps the loader again afterwards. It also read the hardened-runtime flag through
`codesign | grep -q` under `pipefail`, where `grep -q`'s early exit can make the pipe fail: a
rebuild could drop the hardened runtime. The flag is now read from a variable.

The other patches moved down with the dropped ones: 0003 is 0001, 0005 0002, 0007 0003, 0009–0018
are 0005–0014, 0020–0040 are 0015–0035, 0042–0049 are 0036–0043, 0051 is 0044, 0053–0057 are
0045–0049.

What 4K pages change. The patches for 16K host pages under 4K Windows pages (0028 and 0029 for
partial decommits, 0030 for unaligned shared sections, FEX 0002 and 0003 for guard pages) have
nothing to do in a 4K process and are kept for builds without the entitlement. `shared-section`
now shares a 4K-aligned writable section between two instances, as Windows does, where 16K pages
gave each a private copy (#43). `decommit-neighbours` read the bytes of `PAGE_NOACCESS` neighbours
of a decommitted page, which faults on Windows; with 16K pages the neighbours shared a readable
host page with the recommitted one. The test now makes them readable first.

Tests, 2026-12-01, M2 Pro, macOS 27.0.1, one fresh prefix per runtime, the loader signed with the
development profile and the hardened runtime in both. "Old" is the runtime in `dist/` before (the
11.22 queue with 0001–0057), "new" the same with this Wine:

| Test | Old | New |
|---|---|---|
| host page size (`WINEDEBUG=trace+virtual`), x64, i386, arm64 | 16k | 4k, W^X detected |
| hello x64, i386, arm64; is-ec-code | pass | pass |
| top-down-low-memory, decommit-zero x64 and i386, wow64-address-requirements | pass | pass |
| decommit-neighbours (fixed test) | pass | pass |
| shared-section | private copy | shared |
| thread-allocation | pass | pass |
| fixed-base, 30 starts each: Hogwarts' size, Wukong's size, based at 4 GB | 0 failed | 0 failed |
| fixed-base based at 8 GB | fails: still in use after 32 restarts | the same |
| stdio-pipe, unwind-no-progress ARM64EC and ARM64, fault-off-stack, null-branch, x87-registers | pass | pass |
| ntcontinue-x16-x17, 10 s | 0 of 2.22 M with other x16/x17 | 0 of 2.25 M |
| odd-mode-dpi, display-report | 126 modes, none wrong; 3024×1964, 96 DPI | the same |
| `NtQuerySystemTime`, ns per call, arm64 / x64 / i386 | 25 / 196–199 / 98–101 | 26 / 245–269 / 114–115 |
| bench.c int, fp, atomic | the same within noise | |
| bench.c mem, x64 / arm64 | 0.080–0.104 s / 0.078–0.084 s | 0.097–0.101 s / 0.085–0.090 s |
| smc-hook-race, 20 s, loop iterations (noisy) | 0.42–1.7 M | 0.24–0.75 M, lower in every pair |
| unaligned-atomic-race, 10 s | the same within noise | |

Switching the custom x18 mode costs about 5 ns per on/off pair (a native test calling
`os_set_custom_x18_abi_enabled()`), so the 50–70 ns more per x64 syscall come from elsewhere, not
yet measured. Games, started from Steam with a runtime packaged from the branch
(`scripts/package-runtime.sh`) and, for comparison, 0.4.1's:

| Game (app id), started from Steam | New | 0.4.1 |
|---|---|---|
| Geometry Dash with Geode (322170), 1 start that updates the prefix, then 30 | 31 of 31 reached Geode's entry and ran 15 s; entry 83–111 ms | 11 of 11, entry 85–90 ms |
| Portal 2 (620), 32-bit Direct3D 9, 90 s | ran, no new errors in the log | |
| Among Us (945360), 64-bit Direct3D 11, 90 s | ran | |
| Teardown (1167630), OpenGL through Zink, 120 s | ran, 2.6 GB at most | |
| Half-Life (70), 32-bit OpenGL, 90 s | ran; the framebuffer errors in its log are in October's log too | |

One more start of Geometry Dash was stopped by the watchdog at 4.8 GB of free disk (swap and the
clones of the test prefixes), and a Half-Life start the same way; both are left out. Subnautica
was not run: Steam waited for its launch-option choice. Each game's prefix was cloned first and
put back afterwards.

Not tested: the `--dev` build (no entitlement, so 16K pages), Direct3D 12 and Vulkan games, the
Steam overlay, and minimizing a fullscreen game (0021, against upstream's removed focus events).

## A window restored from the Dock came back smaller by its frame (fixed, #82, issue #221)

Portal 2 in a window as large as the display (`setting.fullscreen 0`, 3024×1964) came back from
Cmd-M and a click on its Dock icon as a smaller window: a black bar along the bottom, and a mouse
pointing off. 0.4.1 (Wine 11.22) did the same. A change of resolution in the game set it right.

The cause is upstream's (8374df7003, 2024). When AppKit restores a window, the window posts
`WINDOW_DID_UNMINIMIZE`, Wine sends itself `SC_RESTORE`, and `macdrv_ShowWindow()` replaces the
restored rect with the Cocoa frame converted to a window rect by `window_rect_from_visible()` with
the window's current rects. Those are still the minimized ones, whose window and visible rects are
the same, so the frame was taken for the window rect:
`macdrv_ShowWindow rect (2,130)-(3026,2094) -> (2,130)-(3026,2094)`. Each restore from the Dock
took the frame off the window, 6×32 pixels at Retina scale for a captioned one, and moved its client
area down by the caption; the game kept drawing at its old size. A restore that Wine starts itself
(`ShowWindow(SW_RESTORE)`, `WM_SYSCOMMAND`) is not affected: the frame is not read then.

Wine 0051 keeps the rects a window had the last time it was not minimized and converts with those.
With it, the same Portal 2 window, minimized through Accessibility and restored with a reopen
event (what a Dock click sends), stayed at 1512×1014 points through two cycles, and the log shows
`(2,130)-(3026,2094) -> (-1,101)-(3029,2097)`, the window rect from before; without it the client
area lost 6×32 pixels each time. `tests/win/restore-cover.c` covers Wine's own restores and has a
`watch` mode for macOS-driven ones.

Not fixed here: AppKit places a window whose caption would sit under the menu bar below it, so a
captioned window as tall as the display starts with its bottom 65 points off screen. Windows lets
such a window cover its taskbar instead; a game in a window at the display's resolution is better
run in its fullscreen or borderless mode.

## Window tools could move a window that draws its own frame, but not resize it (fixed, #83, PR #171)

Many desktop programs draw their own title bar and border: ribbon toolbars, and programs with a
title bar of their own. Mac window tools such as Rectangle work through the Accessibility API. They
could move such a window but not resize it.

Two causes in winemac:

- A program that takes the whole window as its client area (`WM_NCCALCSIZE`), or a popup with a
  sizing border and no caption, has no frame Wine draws, and `get_cocoa_window_features` gave its
  Cocoa window no features at all, and AppKit refuses Accessibility's size requests for a window it
  doesn't count as resizable. Wine patch 0052 keeps such a window resizable when it has a sizing
  border (`WS_THICKFRAME`), and answers Accessibility's size requests itself for a resizable
  window that is borderless to AppKit. The Cocoa window stays borderless, so AppKit doesn't resize
  it from its edges or offer it a fullscreen Space: a drag at its edge goes to the program, and
  resizes the window only where its `WM_NCHITTEST` answers `HTLEFT`, `HTBOTTOMRIGHT` and so on, as
  on Windows. A program that answers `HTCLIENT` everywhere (CEF, Qt and launchers keep
  `WS_THICKFRAME` for the shadow and snapping) isn't resized from its edges. Window tools can resize
  it, as `SetWindowPos` from FancyZones can on Windows. The same holds for a popup with a sizing
  border that Wine frames, and for a layered window with one.
- Some ribbon libraries give a window that isn't maximized a window region: one rectangle a pixel
  larger than the window, set again after every size change. It doesn't change the window's outline,
  but winemac counted any region as a shape, and a shaped window isn't resizable from the Mac side.
  Wine patch 0053 doesn't count a region that covers the whole window as a shape, for a window that
  draws its own frame. The region is in the window's own coordinates, at its DPI, so it's compared
  with the window's rect at that DPI (`NtUserGetWindowRect` at `NtUserGetDpiForWindow`), not with the
  driver's rects, which are raw monitor pixels. The first version compared it with those, so at
  192 DPI in Retina mode a DPI-unaware ribbon program's region, half the raw size, didn't count.

`tests/win/own-frame.c` opens each kind of frame and `tests/mac/ax-window.swift` asks for a new size
through the Accessibility API, as Rectangle does (`ax-window <pid> --resize 800 500`).
`tests/mac/drag-pid.swift` drags inside the window from a point near its edge, posted to the
process. Measured in a scratch prefix with Hadron 0.3.3's runtime ("0.3.3"), the same runtime with
the first version of 0052 and 0053 ("first"), and with these ("now"); `LogPixels` set to each DPI
by hand (Hadron leaves it at 96), Retina mode on (Hadron's default):

| Frame | DPI | 0.3.3 | first | now |
|---|---|---|---|---|
| `standard` (Wine's frame, the control) | 96 | 800×500 | 800×500 | 800×500 |
| `popup` | 96 | refused (`kAXErrorFailure`) | 800×500 | 800×500 |
| `popup region` | 96 | refused | 800×500 | 800×500 |
| `nccalc region` | 96 | refused | 800×500 | 800×500 |
| `popup layered` | 96 | refused | 800×500 | 800×500 |
| `popup region` | 192 | refused | 800×500 | 800×500 |
| `popup region unaware` | 192 | refused | **refused** | 800×500 |
| `nccalc region unaware` | 192 | refused | **refused** | 800×500 |
| `popup no-sizing` (no `WS_THICKFRAME`) | 96, 192 unaware | refused | refused | refused |
| `popup shape`, `nccalc shape` (an elliptic region) | 96; 192 unaware (popup) | refused | refused | refused |

At 96 DPI the window's DPI and the monitor's are the same, so the first version passed the unaware
cases there too.

Edges, now, at 192 DPI (`drag-pid` by 100 points to the right, from 1 point inside the right edge,
then from 20 points inside as the control):

| Frame | From the edge | From inside |
|---|---|---|
| `popup`, `nccalc` (`HTRIGHT` at the edge) | resized by the program: 1000 points wide | unchanged |
| `popup hit-client`, `nccalc hit-client` (`HTCLIENT` everywhere) | unchanged | unchanged |

Window tools resize every one of them. Ruling out AppKit's own edge zones takes the style mask: a
drag posted to the process doesn't start AppKit's edge resizing even on a window with a Mac title
bar, so `drag-pid` can't show them. With these patches the Cocoa window keeps the borderless style
it has on 0.3.3 (`ax-window` reports subrole `AXUnknown` for `popup`, as 0.3.3 does; the first
version made it `AXStandardWindow`, resizable to AppKit).

A `nccalc` window without a region starts with a Mac title bar, until it's first sized, on 0.3.3 as
with these patches: asked for 800×500 before that, it comes out 800×468, 32 points short.

## A DPI-aware program's cursors were twice the Mac pointer's size at 192 DPI (fixed, #84, PR #181)

Hadron runs programs at 96 DPI: `LogPixels` is never set, and winemac gives every display the
system DPI. There this changes nothing. At 192 DPI, which a user or a tool such as Gentes sets
by hand (`LogPixels` in `HKCU\Control Panel\Desktop`), the cursors went wrong.

Since issue #98 (#45, Wine patch 0032, numbered 0039 before #81), a cursor covers a point per pixel, as the Mac's own do.
Windows shows every cursor at its size in pixels, and loads a cursor in the size for the DPI: 32
pixels at 96 DPI, 64 at 192 (200% scaling, what Windows would use on a Retina panel). So at 192 DPI
a DPI-aware program's hourglass, and any cursor it loaded from a resource, a `.cur` or an `.ani`
file, was 64×64 points, twice the Mac pointer.

Wine patch 0054 shows every cursor at 96 / DPI points per pixel in Retina mode, the DPI of the window
it is set for: a point per pixel at 96 DPI, as 0032 has it, and a display pixel per pixel at 192, as
on Windows. One rule for every cursor, however it was made. The cursor cache keeps the frames as
they were made, and the scale goes on each time the cursor is set, so one cursor set over windows of
two DPIs is right over each. Without Retina mode a pixel is a point, as for the program's windows,
and nothing changes. Wine swaps the arrow and a few other standard cursors for the Mac's own; they
were never affected.

`tests/win/cursor-size.c` sets a cursor over a small window under the pointer: `bitmap` (a game's
own, from `CreateIconIndirect`, not DPI aware), `wait` (the hourglass, per-monitor DPI aware),
`wait-unaware`, `file` (a `.cur` file with 32 and 64 pixel images, `LoadCursorFromFile`), `ani` (an
animated cursor of two such frames) and `cache` (one hourglass over a window that isn't DPI aware,
then over one that is). `tests/mac/nscursor-log.m` logs each `NSCursor` the process makes. With
Hadron 0.3.3's runtime, and the same runtime with this patch's `winemac.so`, at 192 DPI unless said:

| Case | Windows cursor | Window DPI | 0.3.3 | Patched |
|---|---|---|---|---|
| `bitmap` | 32×32 px, hot spot 5,9 | 96 | 32×32 points, 5,9 | 32×32 points, 5,9 |
| `wait` | 64×64 px, hot spot 30,30 | 192 | 64×64 points, 30,30 | 32×32 points, 15,15 |
| `wait-unaware` | 32×32 px, hot spot 15,15 | 96 | 32×32 points | 32×32 points |
| `file` | 64×64 px, hot spot 10,18 | 192 | 64×64 points, 10,18 | 32×32 points, 5,9 |
| `ani` | 64×64 px, hot spot 10,18 | 192 | 64×64 points | 32×32 points, 5,9 |
| `cache`, first | 64×64 px | 96 | 64×64 points | 64×64 points |
| `cache`, then | the same cursor | 192 | 64×64 points (cached) | 32×32 points, 15,15 |
| `wait`, `file` at 96 DPI | 32×32 px | 96 | 32×32 points | 32×32 points |

Over a window that isn't DPI aware, a 64-pixel cursor stays 64 points: Windows enlarges a program's
cursors with its windows when it scales a program that isn't DPI aware, and 96 / DPI is 1 there.

Only 192 DPI, the Retina display's own scale, matches Windows exactly. At 120 or 144 DPI a cursor
still covers 96 / DPI points per pixel, so the hourglass Windows loads at 40 or 48 pixels shows at
32 points, 64 display pixels, while the program's pixels are display pixels: relative to the
program, the cursor is 1.6 or 1.33 times the size Windows shows it at. At Hadron's 96 DPI nothing
changes.

Cocoa applies Retina mode as it makes the `NSCursor`: the frames carry 96 / DPI, and without Retina
mode a pixel is a point. When the mode changes, the cursor in use is made again. In Hadron the mode
changes only when the Mac's main display changes its own mode (`check_retina_status`), never for a
program's mode change, which Hadron emulates (Wine 0027). This wasn't measured: it would have
changed the display mode of the Mac the tests ran on.

A cursor set over none of the program's windows takes the DPI of the program's awareness: 96 for
a program that isn't DPI aware, as on Windows, the system's for an aware one. win32u passes no
window or the desktop window then; the desktop's DPI is the system's, whatever the program's. It
is the process's awareness, not the thread's: win32u hands the driver a cursor while it handles a
hardware message, with the thread made per-monitor aware for that. The cases above don't reach
this: each sets its cursor over a window of its own.

`WINEDEBUG=+cursor` gives the scale Cocoa applies: 1 without Retina mode. With `RetinaMode=n`
the `wait` case's hourglass is 64×64 points, and the trace says 1 point per pixel (before, 0.5).

`scripts/play` drops `STEAM_DYLD_INSERT_LIBRARIES` for a program (`HADRON_PROGRAM`), so the logger
went in through a copy of `play` without that line. The same cases run with `play` as shipped, and
`WINEDEBUG=+cursor` shows winemac's scale: `cursor shown at 0.5 points per pixel` for `file` and for
`cache`'s second window. (macOS shows only the active app's cursor, and a program started from a
script can't make itself active, so the cursor on screen can't be read from outside.)

## Small strips of 8- or 16-bit indices from client memory ran 37 times slower (fixed, #96, issue #231)

Z (275530), a fixed-function OpenGL game, ran at about 2 fps on Zink (#231). Its reporter found
the pattern: about 2,700 draws a frame, each a 4-index `GL_TRIANGLE_STRIP` of `GL_UNSIGNED_SHORT`
indices from client memory, and on Zink's driver thread KosmicKrisp ending the render encoder, running
a compute pass and starting a new render encoder around each one.

**Cause.** Metal has no 8-bit indices and always restarts a strip of 16-bit indices at 0xFFFF. With
primitive restart off, 0xFFFF is an ordinary vertex, so KosmicKrisp rewrites such indices into 32-bit
ones on the GPU (`requires_unroll_index_promotion` in `kk_cmd_draw.c`): for 8-bit indices of every
topology, and for 16-bit ones of line strips, triangle strips and fans. That costs a compute pass, and
the render pass is split around it, for every draw. OpenGL without `GL_PRIMITIVE_RESTART` is exactly
that case.

`tests/win/gl-strip-draws.c` draws Z's pattern (2,700 textured 4-index strips a frame, client arrays)
on the mini, its window on screen, 60 Hz:

| Indices | Before | Mesa 0080 |
| --- | ---: | ---: |
| `GL_UNSIGNED_INT` | 60 fps | 60 fps |
| `GL_UNSIGNED_SHORT` | 2.3 fps | 60 fps |
| `GL_UNSIGNED_BYTE` | | 60 fps |

**Fix, Mesa 0080.** Indices from client memory are copied on the CPU before any driver sees them, by
glthread (the usual path, Z's and the test's) or by the threaded context. A new cap,
`widen_unrestarted_user_indices`, has them widened to 32 bits as they are copied when restart is off
and KosmicKrisp would otherwise rewrite them. A 32-bit index draws the same vertex, so only the cost
changes. Zink sets the cap for KosmicKrisp only. Indices in a buffer object can't be widened that way
and still take KosmicKrisp's rewrite.

**Checked.** `tests/win/gl-index-widths.c` draws strips, fans, triangles and line strips through
vertex 0xFF or 0xFFFF with restart off, from client memory and from a buffer object; every case draws
on both runtimes. The dEQP GLES 2, 3 and 3.1 suites, the stock runtime against one with only this
library changed, on the mini (`~/hadron-probes/cts`, a copy of `build/gl-cts` pointed at a runtime with
`DYLD_LIBRARY_PATH`): the same tests pass, warn and skip in each pair (GLES 2 14,312 pass, GLES 3
42,494, GLES 3.1 35,078), GLES 3 also with `mesa_glthread=true` and `false`. Z itself was not run.

**Run tests in the GUI session.** A program started over ssh runs outside the logged-in session:
Wine makes no Mac window for it, its framebuffer is incomplete (`GL_INVALID_FRAMEBUFFER_OPERATION`),
nothing is presented and nothing paces its frames. The first measurements here were taken that way
(22 fps against 820, and a footprint that grew by 1.7 GB a second until the watchdog stopped it at
8.4 GB, with over a hundred command buffers queued and unfinished); a run started through
macagent's `launch`, in the session, presents and stays a few command buffers ahead. There, the
rewrite path's footprint levels off at about 3.6 GB, against 0.5 GB with 32-bit indices: heavy, as
each rewritten draw is its own render pass, but bounded.

## Subnautica 2 gets past Metal's compiler; dual-source blending broke NIR validation (fixed, #97, issue #61)

Subnautica 2 (1962700, Unreal Engine 5.7, Direct3D 12 through vkd3d-proton on KosmicKrisp) was
retried on the mini (M4, 16 GB, macOS 27.2.1) on 2026-12-05.

**Metal's compiler no longer dies.** The 8 to 13 MB shaders that made `MTLCompilerService` fail
in October (`build/logs/failed-msl/`) compile now, through `MTLDevice` as the driver does
(`tests/mac/metal-compile-file.m`): `31300-7.metal` in 35 s plus 3 s for its pipeline, the
compiler service at about 4 GB; three of them at once in about 50 s each, 6.4 GB together, memory
pressure normal. In the game no compile failed in four runs. The game reaches its loading screen
and loads its lobby map, further than ever.

**It stops on compile time.** Unreal's render thread waits on single pipeline creations for up to
819 s (`LogD3D12RHI: Waited for PSO creation`), and the game thread gives up after 120 s
(`GameThread timed out waiting for RenderThread`); the game then shows "Application Hang
Detected" and exits. A second start with vkd3d-proton's pipeline cache got to the lobby map and
stopped the same way after a 102 s wait. Its footprint reached 14 GB, with swap growing. This is
the same problem as Ready or Not's (#84): a few huge shaders, each tens of seconds in Metal's
compiler.

The size is the game's own: NIR unrolls nothing here (KosmicKrisp sets no
`max_unroll_iterations`), and `31300-7.metal`'s 2,341 texture samples were already in its DXIL.
Of its 204,000 lines, about 75,000 declare temporaries, about 20,000 are the per-comparison
`math_mode(safe)` scopes of KK_WORKAROUND_14 and 12,918 carry KK_WORKAROUND_10's buffer-address
term in a select. What each costs the compiler is the next measurement.

**Fixed, Mesa 0081: dual-source blending with outputs stored in two places.** The second start
crashed in `vkCreateGraphicsPipelines`: NIR validation failed after `nir_lower_blend`, a blend
using a dual-source colour its store's block does not see. `nir_lower_io_vars_to_temporaries`
copies the outputs before every jump to the end block, so a shader with an early exit stores them
twice, and `nir_lower_blend` blended every colour store with the last dual-source colour it saw.
Each colour store now takes the dual-source store of its own block; without one, the last
dual-source colour if it dominates the store, and zero otherwise. With it, two more starts ran
without a validation failure. The Vulkan CTS blend tests of the monolithic pipeline list (12,210,
8,078 of them dual-source) give the same results with it as without, 7,141 passing and 5,069
skipped, on the mini; their shaders store each output once, so they show only that nothing else
changed. panvk runs the same two passes.

**Open:** while the game shows its "might not have exited correctly" message box at start,
vkd3d-proton recreates its swapchain on every present (about 60 a second, 55,000 log lines in
15 minutes).

## Vulkan swapchains were recreated on every present in windows Wine scales for DPI (fixed, #98, issue #61)

The open item of #97: behind Subnautica 2's start-up message box, vkd3d-proton recreated its
swapchain about 60 times a second, 8,300 times in one run. Every present answered
`VK_SUBOPTIMAL_KHR`, and vkd3d-proton recreates on that. It is not the message box's doing: any
Vulkan or Direct3D 12 program in a window Wine scales for DPI does it, which with Hadron's default
Retina mode (192 DPI) is every program that is not DPI-aware. `tests/win/vk-hidden-swapchain.c`
shows it in five presents.

**Two bugs together.** Win32u creates the host swapchain at the program's size and asks the driver
to stretch it to the window's pixels with `VkSwapchainPresentScalingCreateInfoEXT`, but only when
the instance has `VK_EXT_surface_maintenance1`, and its check read `has_VK_KHR_win32_surface` after
the line that clears it for the host's extension list. The struct was never passed (upstream Wine
still reads the flag there, as of 2026-12-04; Wine 0055 keeps it before it is cleared). And
Mesa's Metal WSI had stretching as a TODO: it reported no present scaling, and it called a present
suboptimal whenever the layer's size in pixels differed from the swapchain's. Mesa 0082 reports
`VK_PRESENT_SCALING_STRETCH_BIT_KHR` (a `CAMetalLayer` scales its drawable to its bounds), sets the
layer's `contentsGravity` to resize when a swapchain asks to stretch, and stops calling those
presents suboptimal.

With both, the test's ten presents return `VK_SUCCESS` (they returned `VK_SUBOPTIMAL_KHR` with
either fix alone), and Subnautica 2 creates its swapchain twice in a run, on the mini.

## Most of Subnautica 2's shader size was the driver's emulations; the min/max one now loops (fixed in part, #99, issue #61)

#97 said the size of Subnautica 2's shaders was the game's own. It is not: most of it is
KosmicKrisp's emulations, which went into every shader because vkd3d-proton turns on the features
they emulate whether a game uses them or not.

**How it was measured.** Fossilize's capture layer (`VK_LOADER_LAYERS_ENABLE=VK_LAYER_fossilize`,
built from ValveSoftware/Fossilize with three Linux-only calls guarded) recorded every pipeline of
a 20-minute run: 3,609 graphics and 6,011 compute. `fossilize-replay` then compiled all of them
again, outside the game, with each driver variant in turn, 4 threads, the KosmicKrisp cache off,
on the mini (M4, macOS 27.2.1). A local timer in `kk_compile_shaders` logged each pipeline's time
in KosmicKrisp and in Metal's compiler, and a local switch left out one emulation at a time
(wrong results where a program uses it; measurement only). Two things nearly spoiled it: Metal's
on-disk shader cache is shared by every process of a user, so a variant that emits the same
source as an earlier run or game is served from it (each variant's sources started with their own
comment, which no cache entry matches); and in-game times say little, since they depend on what
else is compiling (the same build's longest pipeline wait was 102 s in one run, 13 s in another).

| Variant | Metal source | Metal compile, summed | Slowest pipeline | Over 120 s | Failed |
|---|---|---|---|---|---|
| min/max emulation unrolled (before) | 9,591 MB | 19,228 s | 975 s | 18 | 7 |
| min/max emulation in a loop (Mesa 0083) | 6,314 MB | 9,013 s | 132 s | 4 | 0 |
| no min/max emulation | 2,985 MB | 4,052 s | 8.1 s | 0 | 0 |
| ... nor sparse buffer store guard | 2,251 MB | 3,288 s | 3.1 s | 0 | 0 |
| ... nor custom border colours | 2,802 MB | 3,661 s | 8.0 s | 0 | 0 |
| ... nor null descriptor checks | 2,803 MB | 3,952 s | 7.1 s | 0 | 0 |
| ... nor image view min LOD | 2,985 MB | 3,368 s | 5.3 s | 0 | 0 |

The seven that failed did so after 25 to 35 minutes each in Metal's compiler. The min-LOD
variant's sources are the same as the line above it (vkd3d-proton does not enable `minLod`), so
the difference in their times, 17%, is the noise of a summed time; sizes are exact.

**Sampler min/max (Mesa 0012, 0016).** Metal takes `reductionMode` on every GPU but honours it
only from Apple family 10: on the M4 under macOS 27.2.1 every mode still returns the weighted
average (`tools/metal-probes/minmax*.m`, Metal 3, Metal 4 and argument buffers). So M1 to M4 need
the emulation. It unrolled 8 reads (16 for 3D) with their coordinates and weights at every float
texture read, behind a run-time check of the sampler's mode; Mesa 0083 takes the taps in a loop
whose trip count is known only when the shader runs, so each read carries one emulated tap. The
CTS sampler reduce cases (`pipeline.monolithic.sampler.*.{mag,min}_reduce.*`, 25,470 run, 2,640
of them colour min/max through the emulation) give the same results as before: 4,248 pass,
21,222 not supported. Subnautica 2 created no min/max sampler in a whole run, yet even looped the
emulation is two thirds of its Metal compile time.

**Next**, measured in this order of cost: compile the emulations only into the shaders of a device
that has used the feature (a min/max sampler, a sparse buffer), and build a full variant when a
pipeline compiled without one meets it; the sparse buffer store guard (Mesa 0018), which compiles
every shader that stores to a buffer twice, guarded and plain, and grows 2,147 of these pipelines
by half or more; then custom border colours and null descriptors.

## The min/max filter emulation cost every game, used or not; it is now built only once used (fixed, #100, issue #61)

#99 measured the emulations' cost in compile time. They cost run time too, in every game, because
the emulated read sits behind a check of the sampler's mode at every filtered float texture read.

**Run time.** A Metal kernel of 200 texture reads (`metal-compile-file` and a dispatch benchmark,
M4, best of 5 dispatches of a million threads) took 28 ms with plain reads, 43 ms with only the
per-read check, 54 ms with the check and the emulation in a loop (Mesa 0083). In a game, Teardown's
menu (High quality, 1920x1080, Metal HUD's GPU time per frame over 3 minutes of the same scene)
took 113 ms with every emulation, 98 ms without the min/max one and 91 ms without any. Teardown
creates no min/max sampler, so all of it was spent on a feature it never uses.

**Ways tried.** A Metal function constant that switches the emulation off removes its run-time
cost completely (26 ms), but Metal's front end still optimises all of it before the constant is
applied: a 2,000-read kernel took 103 s to compile with the constant off, as without it. One
shared `noinline` copy of the emulation called from every read, behind the constant, compiled in
14 s (8 s plain) and ran at 26 ms; but NIR to MSL inlines every function, so it would need
function support there or the emulation rewritten in MSL. A visible function called through a
function table compiled fast but left the common path at 54 ms.

**The fix (Mesa 0084).** KosmicKrisp translates each shader to MSL twice, with and without the
emulation, builds the pipelines from the sources without it and keeps the emulated sources,
serialized and compressed. The device's first min/max sampler marks the emulation live, and from
then on a pipeline is rebuilt from the emulated sources when a draw or dispatch next uses it; the
replaced pipelines stay alive until the shader is destroyed, since command buffers recorded before
may still use them, and a draw after the rebuild re-binds the render pipeline. The pipeline cache
keeps both sets of sources.

**Open gap, for a decision: command buffers recorded before the first min/max sampler exists.**
The rebuild happens while a command buffer is recorded, at the draw or dispatch. A command buffer
recorded while the device has no min/max sampler binds the pipelines without the emulation, and
keeps them. If the program then creates its first min/max sampler and writes it into a descriptor
that command buffer reads (legal only for an update-after-bind descriptor set, a descriptor buffer
or heap, which is how vkd3d-proton gives D3D12 its descriptor heaps) and submits the command
buffer, that sampler filters as a plain average, the wrong result and no error. Every command
buffer recorded after the first min/max sampler exists is right, and so is one recorded before it
whose shaders never meet a min/max sampler. Closing the gap needs either a check at submission
(every pipeline bound since the last rebuild, re-recorded or patched) or the emulated pipelines
built from the start, which is the cost this change removes. Not seen in any game tested; a D3D12
game that creates its first min/max sampler after recording a command list that uses it would hit
it.

**A failed emulated build is an error** (review fix). Building the pipelines with the emulation can
fail (out of memory, or Metal rejecting the larger source). The first version then went on with
the pipelines without it, so min/max samplers averaged with no error: loading a cached shader
built the plain pipelines over the failure, and a draw or dispatch ignored it. Now loading the
shader fails (the pipeline cache treats that as a miss and compiles, which reports the error to
the program), and a command buffer that binds such a shader records `VK_ERROR_OUT_OF_DEVICE_MEMORY`
(out of host memory if that was the cause), which `vkEndCommandBuffer` returns, as Mesa 0015 does
for the statistics pipeline. The shader keeps the error, so it is not rebuilt at every use, and
keeps its emulated sources for serialization. Checked by compiling the changed KosmicKrisp files;
not run on the GPU (no Vulkan runs on the mini while a GPU hang there is being investigated), and
no test forces the failure.

**Checks.** The CTS sampler reduce cases (`pipeline.monolithic.sampler.*.{mag,min}_reduce.*`)
give the same results as before: 4,248 pass, 21,222 not supported. `tools/minmax-test` now has two
modes the CTS does not reach, `late` (samplers created after the pipeline) and `reuse` (the
pipeline also used before they exist), and `minmax-draw` (`run.sh draw [late|reuse]`) does the
same from a fragment shader, with the first min/max sampler created between two draws of one
command buffer. All pass; a build with the rebuild switched off fails both late modes, so the path
is really taken. Teardown's menu takes 98 ms per frame, as without the emulation. The CTS cases and both tests
were run again on KosmicKrisp built from the pinned Mesa with this queue applied, with the same
results; Teardown and the replay ran a build that also had the KosmicKrisp disk cache, which is not
in this queue (the replay with that cache off).

**Subnautica 2's 9,171 pipelines**, replayed as in #99:

| Variant | Metal source | KosmicKrisp | Metal compile | Slowest | Over 120 s |
|---|---|---|---|---|---|
| emulation in a loop (Mesa 0083) | 6,621 MB | 549 s | 9,013 s | 132 s | 4 |
| no emulation (measurement only) | 3,130 MB | 232 s | 4,052 s | 8.1 s | 0 |
| built once used (Mesa 0084) | 3,130 MB | 1,110 s | 3,375 s | 5.3 s | 0 |

**Next.** Translating twice and compressing doubles KosmicKrisp's own share, to a quarter of the
total; keeping the NIR before the emulation instead, and translating it only when needed, would
remove that. KosmicKrisp also keeps every pipeline's MSL text in memory for the pipeline cache,
and the vertex shader a copy of the other stages': about 3 GB for Subnautica 2's pipelines, which
matters within 16 GB. Then the sparse buffer store guard (Subnautica 2 creates one sparse buffer,
so for it the guard is live), custom border colours and null descriptors.

## KosmicKrisp kept 6 GB of shader source text in Subnautica 2; it now keeps it compressed (fixed in part, #101, issue #61)

KosmicKrisp keeps every shader's MSL after its pipelines are built: to serialize it into pipeline
caches, to build fragment variants and min/max rebuilds (#100) later, and a vertex shader keeps a
copy of the other stages' sources besides. A counter of the live sources (a local build, not
committed) found 6.1 GB of it in Subnautica 2 after ten minutes, in 13,587 shaders, with the
game's footprint at 20.3 GB and 5.6 GB of swap on the 16 GB mini.

**Compression.** Mesa's `util_compress` used zlib at its slowest level, because the build passed
`-Dzstd=disabled`, for no recorded reason. On 44 MB of the game's MSL, zlib level 9 compressed
9.7 times in 2.06 s, zlib level 1 7.0 times in 0.14 s, zstd level 3 (Mesa's) 8.6 times in 0.06 s
and decompressed it in 0.025 s. `build-vulkan.sh` now builds KosmicKrisp with zstd, linked
statically, so the runtime gains no library; an existing build directory is reconfigured. The
replay of #100 spent 772 s in KosmicKrisp instead of 1,110 s, Metal's time unchanged.

**The fix (Mesa 0085).** Each shader's sources are compressed once its pipelines are built and
decompressed where they are read again: serialization and later pipeline builds. Over the same
ten minutes the game kept 2.3 GB: 0.95 GB of compressed sources (4.1 GB uncompressed; sources
compress less in small shaders than in the large ones measured above) and 1.33 GB of the emulated
sources #100 keeps for min/max rebuilds. The footprint was 15.3 GB with 1.5 GB of swap, and the
game got further in the time (17,097 shaders).

**Checks.** A Vulkan CTS list of 26,747 cases (the pipeline cache list of #97, and a quarter of
every depth bounds, statistics query, pipeline cache, creation cache control and pipeline binary
case) gives the same results before and after: 15,407 pass, one fails in both. The min/max tests
of #100 pass in all six modes; they rebuild from the compressed sources. Both were run again on
KosmicKrisp built from the pinned Mesa with this queue applied, with the same results; the game's
counts came from a build that also had the KosmicKrisp disk cache, which is not in this queue.

**What is left.** The emulated sources for min/max rebuilds do not shrink by compressing them
against the plain ones (zstd with the plain source as dictionary: 251 MB against 248 MB alone on
573 pairs), since the translation renumbers every value; keeping the NIR from before the emulation
instead needs the pipeline state that shapes the build kept with it. At the same point of a later
run, `footprint` divided the game's 16.0 GB into 7.2 GB of Metal allocations (`IOAccelerator`,
60,247 regions), 5.0 GB of small `malloc` blocks and 2.6 GB untagged (the game's own Windows
heap and FEX); what the Metal allocations hold is next.

## KosmicKrisp compiled every shader again in every process; it now keeps them on disk (fixed, #102, issue #61)

KosmicKrisp computed a pipeline cache UUID but never created Mesa's disk cache, and its device never
created the in-memory cache Vulkan's runtime uses when a program passes no pipeline cache. Each start
compiled every pipeline again: SPIR-V to NIR, NIR to MSL, then Metal. Subnautica 2's own shader step
("Compiling Initial Shaders", 6,807 pipelines from the game's pipeline cache file) took 1,722 s on the
16 GB mini, at every start.

**The fix (Mesa 0086).** The physical device creates the disk cache as NVK does, identified by the GPU
family, the MSL version, the workarounds in effect (which follow the macOS version) and the debug and
experimental flags, and the device creates the memory cache. `scripts/play` puts the cache in the
game's prefix (`pfx/shadercache`, beside vkd3d-proton's), with a limit of 8 GB per game: Mesa's
default, `~/.cache` with 1 GB for every program together, is smaller than Subnautica 2's 3.3 GB.
Zink's OpenGL games now get a cache of their own the same way.
Mesa keys the cache by the driver's build, so a Hadron update that changes KosmicKrisp starts a
new set beside the old one, which stays until the limit makes Mesa drop it: a game as large as
Subnautica 2 can hold two sets, 6-7 GB, for a while. Each experimental driver build did the same
on the test Mac (13 GB after three builds).

**Measured.** The game's shader step, as the game logs it (wall time since it opened its cache file):

| Start | Time | Cache after |
|---|---|---|
| no disk cache (every start) | 1,722 s | none |
| first with the cache (ended early, see below) | | 2.3 GB |
| second | 748 s | 3.3 GB |
| third | 420 s | 3.3 GB |

The first start ended about seven minutes into the step: a submission on the game's 3D queue had not
completed after 5 s, Unreal's render thread then stopped answering for 120 s and the game exited;
KosmicKrisp reported no Metal error and did not mark the device lost itself (the lost-device errors
came from vkd3d-proton's waits afterwards). Not seen in about six other long runs; open. Two starts
after it were stopped by the watchdog at critical memory pressure while the mini's nightly backup
held 3.5 GB, and are not counted. The 420 s that remain are the game's frame rate, not compiling:
a few frames in, Unreal switches its pipeline cache to background batching, one pipeline per
frame (`Batch mode changed (0): Size: 57 -> 1, Time: 16 -> 0`), and the menu behind the progress
bar runs at about 16 fps: 6,807 pipelines at 16 a second is 425 s. During the step the game used
1.3 cores and Metal's compiler service did not show in `top`. The menu's frame rate is the next
thing to fix; at 60 fps the step would take about two minutes.

**Checks.** The Vulkan CTS pipeline cache list (#97, 15,128 cases), run on KosmicKrisp built from
the pinned Mesa with this queue applied, gives the same results as without the cache, with it cold
and warm: 10,281 pass, the same one failure. The run took 77 s cold and 67 s warm, and left a
519 MB cache. The game's runs above used the same build.

**A key that was too short (Mesa 0087).** With a cache in place, two pipelines with the same vertex
shader and no fragment shader got the same key, and the second was given the first's. KosmicKrisp
builds the whole Metal render pipeline, with its attachment formats, blend state and static
depth/stencil state, into the vertex shader, but its state hash covered those only when a fragment
shader was compiled. Depth-only draws that differ only in their depth or stencil writes therefore
shared one pipeline. vkd3d-proton's tests found it: `test_dynamic_depth_stencil_write` (8 failures)
and `test_depth_stencil_front_and_back` (5) failed with this cache and passed on 0.4.1's driver.
The state hash now covers that state whenever the vertex stage is compiled. Both tests then pass,
and the CTS list above still gives 10,281 passes and the same one failure, cold and warm.
`test_copy_subresource_depth_stencil_batch` (11 failures) and `test_depth_bias_formats` (3) fail
the same way with and without the cache and are separate bugs.

## Mesa moved to main of 2026-12-06, after KosmicKrisp's barrier rework (#103)

The Mesa pin moves from `b7f76842460` (2026-11-23) to `ce503fb252f`, Mesa main on 2026-12-06:
1,050 commits later, 8 of them in KosmicKrisp. The queue keeps its 87 patches, rebased with
`git am -3`, and gains one, 0088. The KosmicKrisp changes that matter here:

- `2768560fc3f` and `e06eb32f0e6`, a rework of barriers. Vulkan barriers become Metal 4 producer
  and consumer barriers between the stages named, applied when the next encoder opens, instead of
  a full barrier at the end of every encoder. Internal kernels (`libkk_*`) no longer get a barrier
  before and after each dispatch: whoever dispatches one orders what it reads and writes.
- `88c65221e2b`, MSL temporaries declared without a value, which 0025 used to do; 0025 keeps only
  its other half, the pragmas that turn off Metal's uninitialised-variable analysis, and is
  renamed for it.
- `674c54fd70e`, a driconf option, `kk_sync_render_passes`, set for DOOM (2016) only.

Code in our patches had relied on the old full barriers, and the rebase compiled and ran but
broke it. 0088 adds the barriers it needs:

- Statistics written after a render pass opened the compute encoder before the barrier on the
  render pass was queued, so the barrier was never applied and `cs_get_compute` asserted (the
  statistics query list crashed in every test).
- Copying and resetting statistics and transform feedback queries waited only for dispatches; the
  shaders of the draws count into them too, so `kk_query_stages` names the vertex and fragment
  stages for them.
- The map from Vulkan to Metal stages had no entry for the transform feedback and command
  preprocess stages and asserted (1,200 transform feedback tests crashed).
- What the device generated commands, the byte-count draws and the transform feedback counter
  kernels write is read by the next dispatch or draw. `kk_cmd_internal_writes_done()` orders it.
- The geometry shader's prefix sum, and the tessellation and geometry statistics kernels, read
  counts that the dispatch just before them writes.

Each was found by running the same 216,730 Vulkan tests (transform feedback, queries, geometry,
tessellation, device generated commands, sparse, synchronization, draw and pipeline groups) with
the old and the new driver on the mini, and the transform feedback query case by putting the old
barriers back one at a time in a local build. With 0088, 50,281 pass and 6 crash, against the old
driver: one test fails only on the new one (`dgc.ext.graphics.tess_state.dynamic_states.fast_lib`,
a crash in pipeline libraries that the old driver shows in the other tests of the group: a null
`state->mv` in `kk_hash_graphics_state`, not yet looked into) and one passes only on it.

Subnautica 2's menu on the mini, the old and the new driver one after the other, 60 seconds each
once the shader step had finished: 13.7 frames a second with the new driver, 13.1 with the old,
which is within what runs of the same build vary by. The barrier rework neither gains nor costs
the menu anything that shows. The new driver's shader step took 29 minutes, a cold one, since a
driver update starts a new cache set (#102); the old driver's 15 minutes with the cache it already
had. Footprint 17.6 and 16.2 GB, with 4.6 and 4.3 GB of swap, as before.

OpenGL ES through Zink, built on the mini with `scripts/fetch.sh mesa` and `scripts/build-vulkan.sh`
from this branch, against the installed runtime: ES 2 (14,312 pass), ES 3 (42,494) and ES 3.1
(35,078) give the same result for every test.

A first build on the mini used its macOS 26.5 SDK, the newest its Command Line Tools had then
(Homebrew's clang otherwise picks the 15.4 SDK, which has no Metal 4 headers and fails). That build
failed `texture.multisample.samples_3.sample_mask_only` and `samples_4.sample_mask_only` in ES 3.1
every time: draws wrote samples that the sample mask excludes. The same source built with the
27.2 SDK passes them. Running the 26.5 build's Zink with the old KosmicKrisp still fails, so the
difference is on the Zink side; the only SDK-dependent code in the tree is in KosmicKrisp's
texture views (`MAC_OS_VERSION_27_0`), so what changes is not known. Hadron targets macOS 27 and is
built with its SDK; a build with an older SDK is not a tested configuration.

## Timestamp resolves kept 2 GB of Metal driver memory in Subnautica 2; they are now batched (fixed in part, #104, issue #61)

#101 left 7.2 GB of the game's footprint in Metal allocations (`IOAccelerator`), most of it in about
70,000 pieces of 48 KiB that no Metal object KosmicKrisp creates on its own accounted for. Replaying
the game's 9,620 pipelines with Fossilize made none of them (the replayer stayed under 550 MB), so
they come from what the game does with its pipelines, not from building them.

**Finding the caller.** Instruments' Allocations template cannot attach to the game (the release
loader does not allow injection), but `MallocStackLogging=lite`, set for one run (play forwards it
only with a local edit), records the stack of every region the kernel maps for Metal. Six minutes
into the game, 8,254 of the 8,394 live 48 KiB regions had been made in
`mtl_command_resolve_counter_heap`: `-[MTL4CommandBuffer resolveCounterHeap:...]` opens a compute
context inside the driver, and its `DataBufferAllocator::grow` takes command buffer storage.

**What Metal does** (`tools/metal-probes/resolve-storage.m`, M4, macOS 27.2.1). A command buffer
object reused 3,000 times keeps 1 such piece with one resolve per use, 21 with 8 and 69 with 32;
four objects in flight with 32 resolves each keep 171. The pieces stay with the command buffer
object for its next use; they are not a leak, but the high-water mark of each object. The command
allocator is not involved: without `reset` it levels off at 1.2 MB with each command buffer waited
for, 2.3 MB with two in flight and 4.5 MB with four, so upstream's removal of the reset
(`0126f4388a5`) is right despite the header's wording.

KosmicKrisp resolved every timestamp with a call of its own at the end of every encoder, and keeps
a Metal command buffer for every Vulkan command buffer, so Unreal's per-pass GPU timing multiplied
into tens of thousands of pieces.

**The fix (Mesa 0089).** Pending resolves wait until the command buffer ends, or until a reset or a
copy of query results needs them, which already ended the encoder for them. Sorted by heap and
entry, a run of entries that follow each other in the heap and in the pool's reports (one 8-byte
report per timestamp query) is resolved with one call. An encoder that wrote a timestamp still
puts a barrier between its stages and later blit work, where the resolves run. A query has its own
heap entry and may only be written again after a reset, so the later resolve reads the same value.

**Measured** on the mini, Subnautica 2, six minutes after clicking into the game, the same Mesa
with and without 0089: 67,004 Metal regions and 7.46 GB against 25,034 and 5.50 GB; footprint
15.7 GB against 13.7 GB. The query pool and timestamp tests (18,532 cases) pass and skip the same.

**What is left.** 25,000 regions and 5.5 GB of Metal memory remain, against 2 GB of buffers and
1 GB of textures the game creates itself (Metal System Trace); the rest of the 48 KiB pieces come
from compute and render encoders, which take the same storage. 2.9 to 6 GB of small `malloc`
blocks remain too: about 1 GB is KosmicKrisp's shaders (deserialized, packed sources, precompiled
NIR), 0.9 GB Metal heaps behind the game's device memory, 0.4 GB the driver's command data.

## Timestamp pools past the 32nd failed, and timestamps after the fourth in an encoder read 0 (fixed, #105)

Both turned up while timing Subnautica 2's compute work per dispatch with a measurement-only build
that made 32 counter heaps of its own: the game then stopped two seconds in with "Out of video
memory trying to allocate a rendering resource", because its own timestamp query pool could not get
a heap.

**32 counter heaps per process** (`tools/metal-probes/counter-heap-limit.m`, M4, macOS 27.2.1).
Metal creates 32 timestamp counter heaps of any size up to 4,096 entries and refuses the 33rd with
"Cannot create heap; there are too many heaps already allocated in this process or on the system";
16,384 entries are refused as too large. KosmicKrisp gave every timestamp query pool heaps of its
own, so the 33rd pool failed with `VK_ERROR_OUT_OF_DEVICE_MEMORY`, and vkd3d-proton makes a pool for
each D3D12 timestamp query heap. Whether heaps in other processes count against the limit, as the
message allows, is not tested yet.

**Fix (Mesa 0090).** The device keeps up to 32 heaps of 4,096 entries, created when first needed,
and hands pools chunks of 64 entries; a destroyed pool's chunks go to later pools. A resolve always
reads an entry the same command buffer wrote just before, so nothing leaks between pools. Creating a
pool still fails once 131,072 timestamps are held by live pools.

**Relaxed timestamps in a compute encoder** (`tools/metal-probes/timestamp-granularity.m`). Seventy
timestamps written into one compute encoder, each after a dispatch, come back with relaxed
granularity as one value in the first four entries and 0 in the other 66; with precise granularity
as 70 increasing values. After `fillBuffer` instead of a dispatch both granularities give the four
and the zeros; with one encoder per timestamp, neither gives zeros. The header says only that relaxed
timestamps may be grouped for a pass. A timestamp query must not read 0, and KosmicKrisp wrote
compute timestamps relaxed, so in our test (`tests/mac/vk-many-timestamp-pools.c`, 100 pools of 70
queries written in one command buffer) 6,996 of 7,000 read 0, in the shipping build too. The review below found why.

**Independent review** (a fresh agent given the probe, not this conclusion; its variants are in
`~/hadron-probes/review-ts/` on the mini). Metal API and shader validation report nothing, and the
command buffer reports no error. The entries past the fourth are not written at all: filled with
precise timestamps first, they keep the old values after a relaxed run. The limit is four writes per
encoder, counted in the order written and across all heaps (two heaps alternated in one encoder:
two of 16 entries each), the same in render encoders after draws. Precise timestamps are written
only when a dispatch comes before each one: after fills, copies or draws they leave the same zeros,
and with no work since the previous timestamp the entry is 0. Timestamps written on the command
buffer, and one encoder per timestamp, have no zeros. The header promises only grouping for relaxed
and "the most detail" for precise, so this is most likely a Metal bug, undocumented at best; it has
not been reported to Apple yet.

**Fix (Mesa 0091).** Compute timestamps are written with precise granularity. KosmicKrisp already
puts a small dispatch before each one, which precise timestamps need. The test passes; what precise
timestamps cost in a game that writes many has not been measured.

**Timestamps in render passes (Mesa 0092).** In a render encoder Metal behaves the same way: after
draws it fills at most four entries, all with one value for the pass, and with no draw before them
none; nothing orders them after earlier encoders either. KosmicKrisp wrote one timestamp per render
stage and heap and reused it, so such queries read 0 or decreased. Now every timestamp written while
a render encoder is open resolves from one entry, written with the command buffer's
`writeTimestampIntoHeap` right after the encoder ends; Vulkan allows a timestamp to be taken at any
later point at which its stage has completed. A probe wrote 64 command-buffer timestamps around
compute work in each of 2,000 command buffers: none 0, none decreasing.
`tests/mac/vk-render-timestamps.c` (111 timestamps, 108 in four render passes: before draws, no
draw, 70 after draws, multiview, a copy of the results) failed before (two zeros, nine decreases)
and passes. Cost: one command-buffer timestamp per render encoder with timestamp queries, and a
resolve of its own for each query that shares the entry; all timestamps in a pass read its end,
so a begin and end pair inside one pass measures about 0, as Metal's own values did.

**Checked.** `dEQP-VK.query_pool.*` and `dEQP-VK.pipeline.*.timestamp.*` (19,204 cases): 18,384 pass
and 820 skip with and without both patches. The CTS writes neither this many pools nor this many
timestamps in an encoder.

## A copy of one aspect of a depth/stencil image overwrote the other aspect (fixed, #108)

vkd3d-proton's `test_copy_subresource_depth_stencil_batch` failed 11 checks on KosmicKrisp, with and
without the shader cache. The values read back showed the cause: copying only the depth aspect of a
`D32_FLOAT_S8X24` subresource also replaced the stencil under it with the source's stencil, and the
other way round. vkd3d-proton merges a depth copy and a stencil copy with the same regions into one
copy of both aspects, which is why only the copies that could not be merged failed.

KosmicKrisp sent every copy between images of the same format and sample count to Metal's texture
to texture copy, which has no options and takes every plane of a combined depth/stencil texture.
**The fix (Mesa 0093)** sends a copy of one aspect of a single-sampled depth/stencil image through
the buffer path instead, whose blit options (`DepthFromDepthStencil`, `StencilFromDepthStencil`)
take only that aspect. Metal cannot copy a multisampled texture to a buffer, so a single-aspect copy
of a multisampled depth/stencil image still copies both; no test covers it.

**Checks.** The test passes (8,281 checks). The Vulkan CTS's 4,104 copy and blit cases on depth and
stencil formats give the same results before and after (533 pass, the rest skip); none of them
looks at the aspect that was not copied.

**Not fixed: depth bias on `D24_UNORM_S8_UINT`.** `test_depth_bias_formats` fails its three D24
cases with a bias of 1. Apple GPUs have no 24-bit depth format, so vkd3d-proton stores D24 as
`D32_SFLOAT_S8_UINT`. Direct3D defines a bias unit on D24 as 2^-24, but a float depth buffer's unit
is the float's precision at the primitive's depth, 2^-29 at the test's depth of 1/64. vkd3d-proton
corrects this only through `VK_EXT_depth_bias_control`'s `FORCE_UNORM` representation, which
KosmicKrisp does not offer: Metal's `setDepthBias` takes the format's own unit, and a constant
2^-24 offset cannot be given to it for a float format. An offset added in the vertex shader would
get the clamp and the clipping wrong. The difference only shows below a depth of 0.5 (from 0.5
to 1 a float's unit is 2^-24 as well), where a D24 game's bias is weaker than on Windows.

## Quad operations and derivatives in compute shaders paired the wrong threads (fixed, #110)

Shader model 6.6 gives compute shaders whose thread group is a multiple of 2 in X and Y 2x2 quads
taken from the thread's (x, y) in the group, for `QuadReadAcross*` and for derivatives. Unreal
Engine 5 relies on this. In Vulkan it is `VK_KHR_compute_shader_derivatives` with
`DerivativeGroupQuadsKHR`, which KosmicKrisp advertises; vkd3d-proton and dxil-spirv request it
(checked in the dumped SPIR-V). vkd3d-proton's `test_shader_sm66_quad_op_semantics` and
`test_shader_sm66_compute_derivatives` still failed 256 checks each: the neighbour "across Y"
was the thread two places further along X, the linear layout.

Metal assigns SIMD lanes in linear thread order, so KosmicKrisp has NIR remap the local invocation
ID (`shuffle_local_ids_for_quad_derivatives`) so that each run of four lanes covers a 2x2 block.
But KosmicKrisp reads the global invocation ID from Metal (`thread_position_in_grid`,
`has_cs_global_id`), and NIR left that one alone. A shader that addresses its data by
`SV_DispatchThreadID`, as these tests and most real shaders do, kept the linear layout while its
quad operations followed lanes.

**The fix (Mesa 0094)**, in NIR: when the shuffle applies, the global ID is built from the workgroup
ID and the shuffled local ID. The two tests pass (556 and 823 checks). The Vulkan CTS's 1,042
compute derivative and compute quad cases give the same results before and after (367 pass, the
rest skip): they address their data by local ID. panvk is the one other driver that combines the
shuffle with a hardware global ID, so it should have had the same bug; it was not tested.

## Large texel buffer views aborted the process (fixed, #111)

vkd3d-proton's `test_large_buffer_descriptors` and `test_large_texel_buffer_view` ended with Metal
aborting the process: `MTLTextureDescriptor has width (268435457) greater than the maximum
allowed size of 268435456`. A game that made such a view would end the same way.

KosmicKrisp makes a texel buffer view as a Metal texture buffer starting at the 16-byte aligned
offset at or below the view's own, so the texture holds up to 15 one-byte texels of lead before
the view's first element. It advertised `maxTexelBufferElements` as Metal's whole width, 2^28, so
a view of 2^28 elements at an offset that was not 16-byte aligned (which
`*TexelBufferOffsetSingleTexelAlignment` allows) asked Metal for one texel more than it makes.

**The fix (Mesa 0095)** advertises 2^28 - 15. A view past the limit breaks a valid usage rule, and
vkd3d-proton makes one when an application asks for a larger typed view; KosmicKrisp now keeps its
first `maxTexelBufferElements` elements and warns, where Metal ended the process. The row size of
the texture, a 32-bit field, then stays below 4 GiB for 16-byte formats too.

`test_large_buffer_descriptors` passes (343 checks). `test_large_texel_buffer_view` runs to the
end: the view of 2^27 elements, Direct3D's minimum, reads right; the views of 2^28 and 2^29
elements, which the test notes AMD and NVIDIA support beyond that minimum, read zeros past
Metal's width. The CTS's 22,999 texel buffer and buffer view cases give the same results before
and after (12,762 pass).

## Sparse reads through a possibly null descriptor broke the shader compiler (fixed, #112)

vkd3d-proton's `test_sparse_default_mapping` and both `test_texture_feedback_instructions` tests
ended in an assertion in KosmicKrisp's MSL backend, `num_components <= 4 || sparse` in
`alu_src_to_msl`. Without assertions (the release build) the same shaders fail to compile and
the pipeline is not created. Sparse reads with residency feedback are what virtual texturing
does, Unreal Engine 5's included.

The compute NIR printed up to the assertion (`NIR_DEBUG=print_cs`) shows the cause.
`kk_nir_lower_null_images`, which makes an access through a null descriptor read zero, puts each
image access in an `if` and merges its result with zero in a phi. A sparse result is the value
and the residency code in one more component; the phi carried all five components out of the
block, and MSL has no five-component type. The backend handles sparse results only as the
direct result of the sparse access, where it keeps the code in a separate variable.

**The fix (Mesa 0096)**: for a sparse access whose uses are all ALU, the pass merges the value
and the code in two phis and rewrites each use to read its channels from them, as KosmicKrisp's
custom border lowering already does. The three tests pass (36, 394 and 393 checks) with
assertions on. The CTS's 115,921 sparse resource and robustness cases give the same results:
every case that differed between the runs was run three more times with each driver, and the
same 15 never pass with either; the rest pass or fail by chance with both.

## Subnautica 2 drew a flat colour where its world should be: plain 2D reads through array views (fixed, #113)

On the mini, Subnautica 2 reached its menu and its game but drew the world as one flat colour,
the interface on top intact. Capturing each render pass's output in the driver (a local,
measurement-only build) showed the scene itself rendered: the frame went wrong at Unreal's
tonemapper, whose input was uniform across the screen. The tonemapper samples a 1920x1080
r11g11b10 image, the scene colour after temporal upscaling, and the values it read matched
another render target (TSR's 1440x812 history), not the image bound.

That image's only views are VK_IMAGE_VIEW_TYPE_2D_ARRAY; the shader declares it a plain 2D
image (`Texture2D` in HLSL, SPIR-V `OpTypeImage` 2D with Arrayed 0). Vulkan allows that: a view's
type must match the shader image's dimension, and a 2D image may use a 2D or a 2D_ARRAY view,
a cube a CUBE or a CUBE_ARRAY one (VUID-vkCmdDispatch-viewType-07752 and its table). KosmicKrisp
made the Metal view with the Vulkan view type (MTLTextureType2DArray) and declared the MSL
argument from the shader's type (`texture2d`), and Metal requires the two to be the same type:
with them different, the read returns data from elsewhere. Rewriting only the tonemapper's MSL
to declare `texture2d_array` and sample layer 0 brought the world back.

`tests/mac/vk-plain-image-array-view.sh` shows it without the game. Through a 2D_ARRAY view of
one layer read as a plain 2D image (texelFetch, textureLod, imageLoad) and a 2D view read as an
array image, every texel came back as texel 0's value; a cube read through a CUBE_ARRAY view
came back as 0. Sizes were right. The CTS has no case for this: 172,636 image, texture, sampler,
binding, robustness, copy, render pass, sparse and multisample cases pass and fail the same with
and without the fix.

**The fix (Mesa 0097)**: every sampled and storage view of a 2D, multisampled 2D or cube view is
made a Metal array view (2DArray, 2DMultisampleArray, CubeArray; storage cubes were 2D arrays
already), and a pass after KosmicKrisp's texture lowering turns every plain 2D, multisampled
and cube access, sampled or storage, into the arrayed one at layer 0, trimming size queries to
what the shader asked for. 1D images, which KosmicKrisp makes 2D, go through the same path.
Metal accepts these views of plain textures, and of linear (buffer-backed) ones: a 2DArray view
of a linear 2D texture reads and writes correctly under API and GPU validation, though a linear
texture cannot itself be created as an array. With it the test passes, and Subnautica 2's menu
on the mini shows its world (with the shipping vkd3d-proton and no other change). Its cost is
the layer coordinate each access now carries; it has not been measured.

**Atomics on linear images (found in the 0.4.2 conformance run).** The full run of 2026-12-14
had 54 new failures, every one a `dEQP-VK.image.atomic_operations.*.2d.*.r32{ui,i}_end_result_linear`
case ("Comparison failed"): image atomics on a 2D image with linear tiling. `inc` and `dec` passed
there, which only count how many atomics reached a texel. `tests/mac/metal-linear-array-atomics.m`
shows it in plain Metal: on a linear R32Uint texture (made from a buffer, 256-byte rows),
`atomic_fetch_add` and `atomic_fetch_max` through a 2D view land on the right texels, and through
a 2DArray view of the same texture at slice 0 4,088 of 4,096 texels end up wrong (the sum meant
for (2,0) is 655, it reads 5,645). Increments come out right, so every texel still gets five
atomics; they are values meant for other texels. The same texture made private (tiled) is right
through both views, and API and GPU validation say nothing. Loads and stores through the 2DArray
view are right, as the CTS's linear load and store cases show. Metal's documentation says
nothing about views of a linear texture as an array; this is unspecified behaviour, not
reported as a bug.

Since shaders reach every 2D image through an array view now, linear images no longer report
`STORAGE_IMAGE_ATOMIC` (part of 0097). Vulkan requires that feature for optimal tiling only. The
78 linear 2D `r32*` cases on the mini (`scripts/cts.sh vk --caselist`): 54 fail, 12 pass (`inc`,
`dec`) and 12 not supported (`r32f`) before; all 78 not supported after. A program that wants
atomics on a linear image is told the format lacks them, as on any driver without them.

## Subnautica 2's speed on the M4: what was measured, the barriers' cache flushes, encoder costs (open, #114)

With the world drawn (#113), Subnautica 2 runs its menu at about 15 fps on the mini and its
game at 15 to 17, with the GPU busy the whole of each second (per-second command-buffer
timing in a local measurement build of the driver). In the game, the driver's per-encoder
timestamps put about 56 ms of GPU work in a frame: 28 ms in some 260 compute encoders, and 19
ms in two render encoders that draw the virtual shadow maps. Their vertex shaders are 3,000 to
9,000 lines of MSL with about 100 bounds-checked 4-byte loads each; their fragment shaders do little
more than a 64-bit atomic maximum into the shadow map. Metal's shader profiler (Instruments) attributes
258 ms per second to compute shaders, 200 to fragment and 136 to vertex, and finds a shader
running during only 42% of the time, though encoders cover 82% of it.

Three ideas measured no gain, each with an A/B in one session or both builds warm: skipping
the queue barrier before query resets (14.8 against 14.5 fps), committing several Vulkan
command buffers as one Metal command buffer (3,900 commits a second down to 600, 15.0 against
15.1 fps), and merging robust storage-buffer loads of neighbouring words into vector loads
with a whole-vector bounds check (15.0 against 15.0 fps once its shaders were compiled).

**The barriers' cache flushes cost about 5%.** KosmicKrisp issues its Metal barriers with
`MTL4VisibilityOptionResourceAlias` (55 of 58 sites; an upstream comment notes it should only
be needed for occlusion queries). With a switch that turns those into
`MTL4VisibilityOptionDevice` while the game runs, the menu went from 14.7 to 15.5, 14.6 to 15.5
and 14.8 to 15.6 fps in one session, 15.0 to 15.6 in a second, 14.7 to 15.4 and 14.7 to 15.5
in a third. Doing so only for the barriers that order
the driver's own work (indirect-draw patching, tessellation and geometry emulation, render
pass restarts, 30 sites in the draw and dispatch paths) gained nothing (14.7 against 14.6 and
14.7): the cost is in the barriers that carry the application's own.

`tools/metal-probes/alias-visibility.m` shows when the stronger option is needed: a write
through a placed buffer, then a read through a placement-sparse buffer whose pages map the same
heap memory (or the other way round), reads stale data in every word unless the barrier uses
`ResourceAlias`; `Device` is not enough. One buffer, one sparse buffer, and a texture and a
buffer placed at the same heap offset read correctly with `Device`, and even with no flush. So
the stronger flush is needed when memory is reached both through a sparse resource and
through another address. Subnautica 2 creates a sparse buffer and a sparse image at startup
(vkd3d-proton makes them only for reserved resources), so a device-wide rule ("device flushes
until a sparse resource exists") would not help it, and deciding per command buffer at
recording time misses command buffers recorded before memory became aliased and run after.
Open: a rule that is correct for those and still cheap; dropping every barrier, measured as an
upper bound, hangs the game.

**Where the frame goes instead.** Not to the quality settings: with every scalability group at
Low the menu runs at 17 to 18 fps against 15, still with about 250 command buffers, 300 compute
and 115 render encoders a frame. Not to the CPU: the game uses about 1.4 cores in gameplay and
no thread is near 100%. Not to robust buffer access: a build that drops every bounds check (a
measurement only; Direct3D 12 needs them) runs the menu at 16 fps. Not to the number of barriers:
merging each encoder's producer barriers into one at its end (they order only later encoders)
changed nothing (14.9, 15.0, 15.0 against 14.8, 15.0, 15.0). The busy time KosmicKrisp's local
timing reports sums command buffers' start-to-end spans, which overlap; it counts waits.

`tools/metal-probes/encoder-cost.m` measures what encoders cost the GPU on the M4. A compute
encoder costs about 16 to 18 µs however little it holds (from the slope between 300 and 3,000
encoders, one tiny dispatch each), and work shorter than that hides inside it; a separate
command buffer about 21 µs; an empty render encoder 40 to 50 µs, whatever its size or load and
store actions. A barrier inside one encoder costs about 1.3 µs. The same layout through the
legacy API costs 1 µs per encoder, but only because nothing orders those encoders: with a fence
between them it costs 23 to 31 µs. Metal 4 encoders appear to be ordered even without barriers,
so the cost is that of an ordered encoder boundary, not of Metal 4. (Reviewed by a second
agent, which found the first legacy comparison unfair; the fenced mode is its correction.)

Per-encoder GPU timestamps at Low (a local build) put 14 of the frame's 40 ms of encoder time
in about 164 compute encoders a frame labelled "Query_Resets": for each command list with
queries, vkd3d-proton records a separate command buffer holding only its `vkCmdResetQueryPool`
calls, and KosmicKrisp runs each reset as a compute dispatch between a queue-wide consumer
barrier and a producer barrier. About 70 more a frame hold only the `write_u32` dispatch a
timestamp outside a render pass needs. A switch that skips timestamp-pool resets and writes a
timestamp with no encoder open on the command buffer (measurement only: neither is correct,
a reset query must read unavailable and a command-buffer timestamp waits only for its own
command buffer) gained about 6% (15.0 to 15.7, 14.9 to 15.9, 15.0 to 15.9, then 14.9 to 15.9
and 15.0 to 15.7); skipping the resets alone gained 3%, the timestamps alone nothing.
Open: a correct way to order query resets and timestamps without an encoder each. Metal 4's
command-buffer `resolveCounterHeap` writes memory in GPU order without an encoder, and
invalidated counter entries resolve to 0, but how such writes order against earlier encoders
needs probing first.

## Each command buffer's timestamp resolves cost Subnautica 2 a quarter of its frame rate (fixed in part, #117, issue #61)

Subnautica 2 pinned at 25% resolution (`r.ScreenPercentage` with `r.DynamicRes.Min/MaxScreenPercentage`
at 25 in Engine.ini; the device profile's dynamic resolution overrides the percentage alone) ran at
18.4 fps against 14.6 at full size, so most of its frame does not shrink with resolution. A local
build that labelled every Metal command buffer with vkd3d-proton's debug name and its contents found
about 48 command lists a frame with no copy, clear, barrier or pipeline in them, each about 137 µs
of GPU time (median), with the GPU running one command buffer at a time most of the frame. They
hold timestamps. A switch that skips timestamp writes while the game runs (the queries then read 0:
measurement only) raised it from 18.4 to 24.9 and 18.5 to 24.6 fps in one session. #114 found no
gain from skipping timestamps in the menu at Low; the game itself writes many more.

What a timestamp costs depends on how it is written (`tools/metal-probes/timestamp-cost.m`,
`resolve-cost.m`, M4, macOS 27.2.1). A precise timestamp in a compute encoder costs the GPU
nothing measurable; one on the command buffer after an encoder 7 to 20 µs; a `resolveCounterHeap`
about 75 µs per call when work follows it, whether it resolves one entry or 256, and almost
nothing in a command buffer after all the work. KosmicKrisp ended every command buffer that
wrote a timestamp with its resolves. Resolves in a later command buffer read every earlier
command buffer's timestamps: no zeros in 1,200 checks, with API validation on.

**Fix (Mesa 0098).** Command buffers leave their resolves to the queue, which collects a
submission's and resolves them in one command buffer after it, before the submission's signals.
A command buffer that copies or resets timestamp queries whose resolves are still pending from an
earlier command buffer of the submission gets them resolved first; one that copies or resets its
own resolves them in place, as before. `tests/mac/vk-timestamp-resolve-order.c` writes timestamps
in one command buffer and copies, resets and rewrites them in later ones of the same submission:
it passes 200 iterations; with the early resolve removed, the copies read 0 in all 200. The 19,333
query pool, pipeline timestamp and command buffer cases of the CTS give the same results with and
without the patch (18,446 pass, 887 skip).

Subnautica 2 with it: 21.0 fps at 25% (18.4 before) and 16.6 at full size (14.6), about 14%,
with about 5,800 Metal commits a second against 4,800. Resolving only once a frame, at the
present (a local experiment, not correct for reads from the CPU in between), gave 21.4 against
21.2: the rest of the 25 fps is not in the resolves.

**Where the rest went.** Switches in one session (each alone or with the others, two rounds, about
21.2 fps with none): skipping the barrier that ended every encoder with a timestamp (all stages to
the blit stage, with the `ResourceAlias` cache flush) gave about 0.7 fps, skipping the
command-buffer timestamp after a render encoder about 0.5, skipping the precise timestamp in a
compute encoder about 1.4 more on top of both. That last one costs nothing in the probe: in the game
it does.

The precise compute timestamps were also wrong. `resolve-cost.m` writes one after a dispatch in each
of 200 command buffers committed together and resolves them after: 3 to 5 read earlier than the one
before, and 57 to 59 when the barrier after them only orders execution (`MTL4VisibilityOptionNone`).
A precise timestamp waits only for the work of its own encoder, while Vulkan takes a bottom-of-pipe
timestamp after all earlier commands; the CTS has no case that overlaps command buffers like this.
Timestamps written with the command buffer's `writeTimestampIntoHeap` after each encoder never
decreased.

**Fix (Mesa 0099).** A timestamp written while a compute encoder is open now goes the way of one
written in a render encoder (0092): all of an encoder's timestamps resolve from one entry, written
on the command buffer after the encoder ends. One written with no encoder open is taken on the
command buffer at once. The dispatch before each compute timestamp and the barrier after the
encoder go. Subnautica 2 at 25%: 21.6 and 21.6 fps against 21.2 and 21.2 with 0098 alone,
alternating sessions; at full size 16.9 and 16.9 against 16.7. The query CTS gives the same results.
The command-buffer timestamps cost the rest: about 3 fps at 25%. Taking all of a command buffer's
timestamps at its end would remove most of them, but every pair in one command list would then
measure 0, and Unreal's dynamic resolution and GPU profiler time passes within one.

## Retina mode at 192 DPI, and a fullscreen game's pixels 1:1 (#85, issue #210)

Since #45 a program sees a Retina display at its backing pixels (3024×1964 for a 14" MacBook Pro's
panel), but Wine still answered 96 DPI. Windows gives such a panel 200%: a DPI-aware program reads
192 DPI and sizes its interface for it, and one that isn't is drawn at 96 DPI and enlarged 2× by the
system. At 96 DPI on real pixels, a program that sizes itself in pixels (Geode's installer, a
launcher, Wine's own `notepad`) came out at half its size, and a windowed game that isn't DPI aware
too.

Wine has all of Windows' machinery: per-monitor DPI, DPI virtualization of window rects, mouse and
surfaces, scaled window surfaces for GDI, and for Vulkan a swapchain at the program's size stretched
by the driver (`VK_EXT_swapchain_maintenance1`, which KosmicKrisp has). Its DPI is `LogPixels`,
Wine's version of Windows' Scale setting; with none set in the prefix it fell back to 96.

Wine patch 0055 takes 192 in Retina mode when the prefix sets no `LogPixels`, reading the Mac
driver's `RetinaMode` the way the driver does, for the whole prefix. `LogPixels` set by the user
still wins and `RetinaMode=n` keeps 96. A prefix keeps `LogPixels` in two other places, neither the
user's setting: `HKCU\Software\Wine\Fonts` (the DPI Wine's font cache was built at; it is rebuilt
when the DPI changes) and the machine-wide fallback 96 from `wine.inf`, which 0055 reads after
Retina mode. Steam game prefixes made by 0.4.1 have no `Control Panel\Desktop\LogPixels`, so they
get 192 too.

`tests/win/dpi-surface.c` sets the process's awareness, opens a captioned 800×500 window or a
borderless one covering the monitor, fills it every frame through GDI, Direct3D 9 (Wine's), Direct3D
11 (DXMT) or OpenGL (Zink), and prints what the program is told. Built-in display, Retina mode, no
`LogPixels`, with 0055 and 0056:

| Awareness | DPI (system, window) | Screen | Captioned 800×500 on the Mac | Borderless draws at |
|---|---|---|---|---|
| unaware | 96, 96 | 1512×982 | 784×522 points (2×) | 1512×982 (GDI, D3D9, D3D11, GL) |
| system aware | 192, 192 | 3024×1964 | 392×276 points | 3024×1964 |
| per-monitor aware | 192, 192 | 3024×1964 | 392×276 points | 3024×1964 (D3D9, D3D11, GL) |

Before 0055 every row was the third one at 96 DPI. The display mode list is not scaled for any of
them (`EnumDisplaySettings`: current and largest mode 3024×1964), as on Windows (SDL issue 16063
reports a DPI-unaware process on Windows reading the monitor at 96 DPI and the desktop mode at full
size).

**A program that holds a mode it set.** A fullscreen game sets a display mode, and its Direct3D
layer sizes the window to it. At 192 DPI that broke for a program that isn't DPI aware, because the
monitor is reported at 96/192 of its size to it (`tests/win/d3d9fs.c`, `d3d11fs.c`, 32-bit D3D9 and
64-bit D3D11, unaware):

| Mode | Wine's D3D9 | DXMT | mtld3d |
|---|---|---|---|
| 1920×1080 | window 1920×1080, monitor 960×540 | window shrunk to 960×540 under a 1920×1080 picture | window 1920×1080, monitor 960×540 |
| 3024×1964 | window 3024×1964, monitor 1512×982 | window 1512×982 under 3024×1964 | window 1512×982 under 3024×1964 |

A window twice the monitor, or a picture twice the window: the game lays its menu out in a part of
the frame and the mouse reaches half of it. mtld3d upstream found the same on any Wine prefix not at
96 DPI and warns about it (athei/mtld3d#906, "Warn when Wine scales a DPI-unaware fullscreen game
window"), naming the `HIGHDPIAWARE` compatibility layer as the remedy.

Windows is reported to scale a monitor at 100% at a resolution other than its own (a comment in
SDL's Windows backend, commit e72b3d8); what it does for an unaware program in fullscreen at the
native resolution is not documented, and Microsoft's own high-DPI page calls virtualization
insufficiently documented. Wine patch 0056 gives a program the mode's pixels 1:1 in both cases while
it holds a mode it set with `CDS_FULLSCREEN`: the source records it (`Fullscreen` in its registry
key) until the mode is given back, its monitor reports 96 DPI and carries `MONITOR_FLAG_UNSCALED`,
and a window on it keeps its own DPI there (wineserver gives it its awareness's DPI and the scale to
match) and maps to the mode's pixels unscaled (win32u), whatever its awareness: a system-aware
program at 192 DPI is 1:1 as well. wineserver gives every top-level window its monitor's DPI again
when the monitors change, not only when the window moves. The native-resolution case is our reading,
not documented Windows behaviour.

mtld3d left the display alone when the requested mode was already current, so Wine never learned
that a game in fullscreen at 3024×1964 held it. mtld3d patch 0004 sets the mode once as a temporary
change even then, remembers it, and gives it back on restore even when its size is the registry's;
a later `Reset` or re-activation at the same mode still changes nothing. DXMT and Wine's D3D9 always
set it.

With 0055, 0056 and mtld3d 0004, every case above comes out with window, monitor and picture alike:
1920×1080 and 3024×1964, for D3D9 (Wine's and mtld3d) and DXMT, unaware and system aware (the
`~ HIGHDPIAWARE` layer). After the game leaves fullscreen the monitor is 1512×982 to the unaware
program again.

Games from Steam on a runtime packaged from this branch, built-in display, BenQ RD280UG connected
(2×, 3840×2560), each probed while running with `tests/win/window-report.c` (run in the game's
prefix with the same Wine; it reports every top-level window's awareness, DPI and rectangles in
real pixels, and each monitor's mode):

| Game | Awareness | Its setting | Given |
|---|---|---|---|
| Geometry Dash (cocos2d, GLFW) | per-monitor | borderless at desktop size | 192 DPI, window 3024×1964 |
| Teardown | per-monitor | fullscreen 1512×982 | mode held, monitor and window 1512×982, 96 DPI (unscaled) |
| Portal 2 (mtld3d) | unaware | borderless 1512×982 | 96 DPI, window 1512×982 enlarged to 3024×1964 |
| Five Nights at Freddy's | unaware | fullscreen 1280×720 | mode held, monitor and window 1280×720 |

Subnautica did not start in that round (Steam's launch-option dialog, as before). The pictures, the
menus' size and the mouse were not checked on screen.

Open:

- **Windows' exact behaviour** for an unaware program in fullscreen: measured since, in #86. Direct3D
  fullscreen makes the program DPI aware and Windows remembers it; a plain mode change stays
  virtualized. 0056's rule is to be replaced.
- **Every display is 2×.** winemac's Retina mode doubles every display's points, so a monitor macOS
  shows at one pixel per point gets twice its pixels and 192 DPI, and a scaled mode its backing
  size rather than its panel's (issue #223). Each display at its panel's pixels and its own scale
  (96 × panel pixels / points) needs winemac's single ×2 conversion made per display.
- **A window that covers the screen** is 1482×962 points at 6,5 or 15,10 on the 1512×982 built-in
  display (`tests/mac/window-id.swift`), with or without these patches; not yet looked into.
- The pictures were not checked on screen: this session had no Screen Recording permission for
  `screencapture -l`.

## What Windows does with DPI in fullscreen, measured (#86, issue #210)

#85 had no Windows machine and marked two of its rules as readings. A Windows 11 VM now answers
them: Windows 11 Pro 26H2 (build 26300.9457) under KubeVirt, a virtio GPU (`viogpudo`, 46 modes up
to 5120×2160) at 3840×2160, which at 200% gives an unaware program 1920×1080, the shape of the
MacBook's case. Programs run in the logged-in desktop session through a scheduled task. Outputs are
in `tests/win/reference/`.

Windows has two ways to set the scale. **Custom scaling** (`LogPixels` with `Win8DpiScaling` = 1)
gives every display and every mode one DPI; it is the model Wine has. The **per-display scale** in
Settings (`DisplayConfigSetDeviceInfo`; `HKCU\Control Panel\Desktop\PerMonitorSettings\<monitor>`
`DpiValue`, steps above the recommended scale) is what users have. `tests/win/display-scale.c` reads
and sets it. Both were measured at 200% (system DPI 192).

**A borderless or windowed program** behaves as #85 has it, under both settings
(`tests/win/dpi-surface.c`): unaware, 96 DPI and 1920×1080, its window enlarged 2×; system or
per-monitor aware, 192 DPI and 3840×2160; the current and largest mode unscaled for all of them.
Windowed D3D9, D3D11 and OpenGL change nothing.

**Exclusive fullscreen makes an unaware program DPI aware** (`tests/win/fs-awareness.c`, each case on
a fresh copy of the program, compatibility entries cleared first):

| Unaware program does | During the run | Saved |
|---|---|---|
| D3D9 `CreateDevice` with `Windowed = FALSE`, any size, the native one too | process, thread and existing windows turn per-monitor aware at the call; 192 DPI; stays aware after the device is released | `HKCU\Software\Microsoft\Windows NT\CurrentVersion\AppCompatFlags\Layers`: `<exe path> = HIGHDPIAWARE` |
| DXGI `SetFullscreenState(TRUE)` (creating the swapchain changes nothing) | the same, at that call | the same |
| D3D8 `CreateDevice` with `Windowed = FALSE` (32-bit; `d3d8.dll` has no 64-bit build) | the same as D3D9 | the same |
| DirectDraw `SetCooperativeLevel(DDSCL_EXCLUSIVE \| DDSCL_FULLSCREEN)` and `SetDisplayMode` | stays unaware; the mode is virtualized | nothing |
| `ChangeDisplaySettings`, with or without `CDS_FULLSCREEN` | stays unaware; the mode is virtualized | nothing |

Only a program that never set an awareness is switched, and to per-monitor aware version 1 (not v2).
One that set unaware, GDI-scaled unaware or system aware itself stays virtualized in fullscreen (an
explicitly unaware one sees 1097×617 in a 1920×1080 mode, a system-aware one 2194×1234), but
Windows writes the entry for it too. The entry, written by Windows or by hand, gives per-monitor
aware v1 at startup, before the program runs, and the program's own `SetProcessDpiAwarenessContext`
then fails: every later launch is per-monitor aware whatever it asks for.

Every later launch of that executable starts per-monitor aware from its first instruction, so its
windowed and borderless modes then get the real pixels too. A game in exclusive fullscreen therefore
gets the mode's pixels 1:1, as 0056 gives it, but by becoming DPI aware, and it stays aware after
leaving fullscreen and on every later run. 0056's rule (1:1 while a mode set with `CDS_FULLSCREEN`
is held, whatever made the change, scaled again afterwards) is not Windows' behaviour.

**A plain mode change stays virtualized**, at a scale that depends on the setting:

| Unaware, mode set by `ChangeDisplaySettings` | Custom scaling 200% | Per-display 200% |
|---|---|---|
| 3840×2160 (native) | 1920×1080 (200%) | 1920×1080 (200%) |
| 1920×1080 | 960×540 (200%) | 1097×617 (175%) |
| 1280×720 | not measured | 1280×720 (100%) |

With the per-display scale, Windows gives each mode its own scale: the largest of the steps 100, 125,
150, 175 and 200% up to the user's that leaves the screen at least 600 lines high. All 23 modes the
display offers fit that rule (`win11-26300-permonitor200-mode-scale.txt`): 1920×1080 gets 175% (617
lines), 1440×900 and 1280×1024 150% (600 and 683; width does not count), 1024×768 125%, 1280×720 and
800×600 100%, 1600×1200 and up 200%. A D3D11 window in a 1920×1080 mode reported DPI 168 there.
The display reports no physical size, so its recommended scale is 100% in every mode; on a panel
whose recommended scale differs per mode, the user's setting is steps above that, which this VM
cannot show. SDL's "100% at non-native resolutions" holds for small modes only.

**Window frames differ** from Wine's (an 800×500 client area through `AdjustWindowRect` and
`CreateWindow`): Windows 11's frame is 8 px left, right and bottom and 31 px top at 96 DPI, Wine's 4
and 30, as Wine's default `PaddedBorderWidth` is 0 and Windows 10 and 11 use 4 px. `AdjustWindowRect`
and the frame drawn agree in Wine, so the client area comes out right. At 200% a system-aware
program asking for its client area at 100,100 gets it at 100,130 on Hadron: `AdjustWindowRect` is
right (window top at 44), but macOS moves a titled window whose title bar would be under the menu bar,
and the program sees the move. Asked for at 100,400 it lands there.

Wine patches 0056 to 0059 and mtld3d and DXMT patches follow this, replacing #85's 0056 and mtld3d's
0004: win32u gives each mode its own DPI when the user has not set `LogPixels` (with `LogPixels`,
Windows' custom scaling, every mode keeps it), looks the `Layers` entry up by full path before the
file name and makes `HIGHDPIAWARE` per-monitor aware, and a new `user32.__wine_enter_exclusive_fullscreen`
does what Windows does on entering exclusive fullscreen: it writes the entry and, for a program that
never set an awareness, makes the process per-monitor aware and gives its existing windows that
context (a new wineserver request, `set_window_dpi_context`), with their rectangles' numbers as
before. Wine's D3D9 and D3D8 (device created or reset fullscreen) and DXGI (`SetFullscreenState`, a swapchain
created fullscreen), mtld3d (`fullscreen::enter`) and DXMT (`EnterFullscreenMode`) call it before
they change the mode or the window. The same cases on Hadron, built-in display at 3024×1964, no
`LogPixels`:

| Unaware program does | Windows 11 | Hadron |
|---|---|---|
| D3D9 fullscreen 1920×1080 (Wine's D3D9, mtld3d) | per-monitor aware, mode 1:1, entry saved, next launch aware | the same |
| D3D9 fullscreen at the native size (mtld3d) | the same | the same |
| DXGI `SetFullscreenState` (DXMT) | the same | the same, but the mode stays the desktop's |
| D3D9 fullscreen, unaware set explicitly | stays unaware, 1097×617, entry saved | the same |
| plain mode change to 1920×1080, 1280×720 | 1097×617 (175%), 1280×720 (100%) | the same |

The windowed and borderless matrix is unchanged.

**A window's DPI follows its monitor's lazily on Windows** (`fs-awareness.c` with the monitor's
DPI, a new window's and every `WM_DPICHANGED`; `win11-26300-permonitor200-fullscreen-window-dpi.txt`).
A mode change sets the monitor's DPI at once (168 in 1920×1080, which a new window gets), but an
existing per-monitor window keeps its DPI until it is next moved or sized, and then gets
`WM_DPICHANGED` with the new one. A program already aware that sets 1920×1080 with
`ChangeDisplaySettings` keeps 192 until it moves its window, then is told 168. D3D9 sizes its
window before the mode changes, so its window keeps 192 throughout and is told nothing (64- and
32-bit, five runs); DXGI tells its window 168 on entering and 192 on leaving. Direct3D 8 makes a
program DPI aware and saves `HIGHDPIAWARE` as D3D9 does; DirectDraw's exclusive mode does neither.

Wine sent no `WM_DPICHANGED` and gave every window its monitor's DPI at once. 0060 keeps the
monitor DPI a window's coordinates are in as it was and adds the DPI its program was last given:
wineserver sets it at creation, when the process becomes DPI aware and when a top-level window is
moved or sized, `GetDpiForWindow` returns it, and win32u sends `WM_DPICHANGED` when a move changed
it. mtld3d 0005 sizes the device window for the mode before setting it, as Windows' D3D9 does. That
was not enough on a Mac: Cocoa pushed the window, at the top of the screen, below the menu bar
(to 33 points), and the move after the mode change gave it 168. 0061 leaves a window that reaches
only into the menu bar where the program put it, as Windows does, and hides the menu bar (and the
Dock with it, as Cocoa requires) while such a window shows and the app is active; the menu bar
comes back when the pointer reaches the top edge. With the three, Hadron gives the same answers as
Windows for D3D9, the mode change and DirectDraw
(`hadron-retina192-fullscreen-window-dpi.txt` has the run before them).

The first 0061 decided on each window's Cocoa frame, and counted empty windows. WiX's installers
(every Visual C++ redistributable a game's install script runs) keep a visible 0×0
`WixBurnMessageWindow` at the top-left, which winemac shows as an empty-shaped 1×1 window in the top
row. That hid the menu bar; Cocoa re-placed the window for the new layout (to y = 447 on the BenQ),
which brought the menu bar back; Wine put the window back (`REASSERT_WINDOW_POSITION`, 26,000 times
in 15 s), and so on. The window's thread never got out of handling those events to its posted
`WM_CLOSE`, and Burn waits 15 s for it at shutdown, in each of its two processes: Among Us's first
launch on the test build took 75 s, 65 of them in the x86 and x64 redistributables, each finished
after 2 s. `tests/win/close-message-window.c` does what Burn does: 15 s and still running with the
first 0061, 55 to 81 ms with the fixed one, 78 ms on Windows (win11 VM), 77 ms without 0061. 0061 now
decides on where Wine put the window (`wineFrame`) and leaves out windows without visible content
(`presentsVisibleContent`); a 600×400 window at y = 0 still stays there with the menu bar hidden.

Open:

- A DXGI swapchain made fullscreen without `DXGI_SWAP_CHAIN_FLAG_ALLOW_MODE_SWITCH` changed the mode
  on Windows (to 1920×1080, even for a 3840×2160 buffer); DXMT keeps the desktop mode. Not DPI;
  not yet understood.
- A D3D8 window in a 1920×1080 mode ends at 168 on Windows and stays there after the release,
  without `WM_DPICHANGED`, where D3D9's keeps 192: not understood. Hadron's (wined3d) keeps 192.
- When the mode is restored, Windows sizes a window that covered the screen to the restored screen
  (and tells it 192); Hadron leaves it at the mode's size.
- DirectDraw and Direct3D 8 measured on Windows (above); Wine's `d3d8` calls the new export (0059),
  `ddraw` rightly does not. Neither has been run on Hadron yet.
- Wine reads the `Layers` entry (win32u `sysparams.c`) but makes `HIGHDPIAWARE` system aware; on
  Windows 11 the same entry, written by Windows or by hand, with or without `~`, starts the program
  per-monitor aware v1. Not yet compared on an older Windows.

## A written copy-on-write page stayed PAGE_WRITECOPY, which stops Chromium's renderers (#87, issue #232)

**Symptom.** Every renderer of the Battle.net launcher (CEF, Chrome 108, 32-bit) stopped on a
breakpoint right after start. The reporter disassembled it: V8 freezes its flags with
`VirtualProtect(page, 4096, PAGE_READONLY, &old)` on a page of `libcef.dll`'s `.data` it wrote, and
breaks unless `old` is `PAGE_READWRITE`.

**Measured** (`tests/win/writecopy-image.c`, `writecopy-file.c`; `win11-26300-writecopy.txt`):
Windows reports a `PAGE_WRITECOPY` page, in an image's writable section or a `FILE_MAP_COPY` view,
as `PAGE_READWRITE` once it has been written (`PAGE_EXECUTE_WRITECOPY` as `PAGE_EXECUTE_READWRITE`),
in `VirtualQuery` and as `VirtualProtect`'s old protection; unwritten pages stay `PAGE_WRITECOPY`,
page by page. A `ReadFile` into an unwritten page counts as a write. Hadron, and upstream Wine on
every platform, reported `PAGE_WRITECOPY` for all of them: Wine maps copy-on-write pages writable
and never sees the first write. Wine's kernel32 tests mark this `todo_wine`. It is not the 16 KiB
host page the reporter suspected. Proton has no general fix either, only a switch that reports
any copy-on-write page as written once `VirtualProtect` is called on it, and a GTA V special case.

**Fix** (wine 0064): copy-on-write pages are mapped read-only, and the fault handler makes the
faulting page writable and reports it as written from then on, as write watches already work; the
kernel's writes into them (`read()`, `recvmsg()`) copy the pages first, and 0062 and 0063 cover the
kernel writes that did not (below).
Tracking starts once the signal handlers are installed (Wine writes into its own `ntdll.dll`'s
data before that), and relocations write an image while it is temporarily writable instead of
taking a fault per page. Hadron's output is now identical to Windows' (`hadron-writecopy.txt`).

**Subnautica's water** (found on the mini after the first version): the title screen's sea came out
as spiky mountains with 0062's first version, and correct without the tracking. Bisected with local
switches (never committed): not the faults, not executable pages, not the pages reported as
`PAGE_READWRITE`; only cryptbase's pages. cryptbase fills its random pool, a static buffer in its
`.bss`, through `NtQuerySystemInformation(SystemInterruptInformation)`, and ntdll's `get_random()`
had `read()` from `/dev/urandom` write straight into it (macOS has no `getrandom()`). The kernel
does not fault on a read-only page: `read()` failed with `EFAULT`, the error was ignored, and
`RtlGenRandom` returned zeros for the pool's first fill (`tests/win/writecopy-random.c`: 242 of 1024
bytes zero, Windows 4 to 9). The game's water noise was built from them. Wine 0062 has the kernel
write into a stack buffer and copies from it.

The same class, found by an audit of ntdll's Unix side and fixed by wine 0063: a server reply is
`read()` into the caller's buffer, and `EFAULT` there ends the thread (`GetTokenInformation` into an
unwritten static buffer killed the probe `writecopy-replies.c` with "wine client error: read: Bad address");
`getsockopt()` and scatter reads wrote straight into the caller's buffer too. 0063 writes to each
page of such a buffer first, atomically and without changing it, so the page faults and is copied
before the kernel writes. Write-watched pages had the same problems in upstream Wine.

And a race in the first version: two threads making their first write to the same page both
faulted; the second found the page already copied and got an access violation (`writecopy-race.c`: about
2,200 per run, Windows 0). The second fault is now retried.

**Limits.** With host pages larger than Wine's, the first write to a host page would count for
all its pages, as write watches do. A write by another process (`WriteProcessMemory`) leaves the
page reported `PAGE_WRITECOPY`. Every first write to a copy-on-write page now costs a fault, as
on Windows: about 1,700 in Subnautica's start, not measured as time.

**Open.** Point 2 of #232 (the GPU process presenting into another process's window) and point 3
(Warcraft II: Remastered's `ClientSdk.dll` execute fault) are separate; point 3 is #134.

## Retina mode doubled a 1x display: games drew four times its pixels (fixed, #118)

The library round on the mac-mini (2026-12-13), whose display is 1920×1080 at one pixel per point,
found Unity games GPU-bound at a 3840×2160 drawable (Metal HUD): Subnautica: Below Zero 34-37 fps
at 34-39 ms of GPU time, Colony Survival 30-34 fps, TerraTech 27 fps at 64 ms for a grass field,
Besiege, Species. TerraTech's own launcher chose "3840 x 2160", and Universe Sandbox's Player.log
says "Applying resolution: 3840 × 2160". Set to a 1920×1080 window, Universe Sandbox covered about
960×540 points of the screen and its GPU time fell from 78-94 ms to 21 ms.

Wine's Retina mode counts two pixels to a point everywhere: it doubles the size of a display's
original mode (`create_mode_dict`, `find_best_display_mode`) and sets every layer's
`contentsScale` to 2. It was written for Retina displays, and upstream leaves it off; Wine patch
0031 (#45) turned it on by default, on any display. The guide listed the case of a 1x external
monitor as a limit; on a Mac whose main display is 1x (a Mac mini or Studio with a 1080p or 1440p
monitor) every game that takes the desktop's size drew four times the display's pixels, and
win32u's 192 DPI (#85) followed.

Wine patch 0062 turns Retina mode on by default only when the main display has more pixels than
points. Every process of a prefix has to agree on it, so both winemac and win32u (for its default
DPI) read the main display's mode recorded for the Wine session (`Initial Display Mode`, written by
winemac before it changes a mode), or its current mode when none is recorded yet. `RetinaMode` in
the registry still decides when set. Checked: the test of the mode (`CGDisplayModeGetPixelWidth`
greater than `CGDisplayModeGetWidth`) gives 3024 > 1512 on a MacBook Pro's panel and 1920 = 1920 on
the mini's display. Open: Retina mode is still one setting for all displays (a 1x monitor beside a
MacBook, or a MacBook's panel beside a 1x main display); a scale per display, as Windows has, is
the general fix.

## A fullscreen D3D9 game that loses the focus is minimised and its device lost (#95, issue #178)

Issue #178: in fullscreen, clicking another window left Five Nights at Freddy's as a small window
in the corner of the screen. `tests/win/d3d9-focus-loss.c` makes a fullscreen device at 1280×720,
presents, and logs its window and the device while the focus goes elsewhere and comes back.

On Windows 11 the window is minimised once the focus is gone, the desktop's mode is back, and
`TestCooperativeLevel` answers `D3DERR_DEVICELOST`. Wine's d3d9 tests check the same, and that a
plain device then answers `D3DERR_DEVICENOTRESET` until the program calls `Reset`, which sets the
mode again. mtld3d put the desktop's mode back but left the window in place and never lost the
device, a choice its conformance notes recorded. The window kept the rect of the game's mode: a
1280×720 corner of the desktop.

Two fixes, both needed:

- **mtld3d patch 0007** loses the device and minimises the window on `WM_ACTIVATEAPP FALSE`,
  unless the device was created with `D3DCREATE_NOWINDOWCHANGES`. Until the program's `Reset`,
  `Present` answers `D3DERR_DEVICELOST` and sends what the frame recorded without showing it, so
  uploads recorded in it aren't lost. An extended (D3D9Ex) device isn't lost: its presents answer
  `S_PRESENT_OCCLUDED`, and its mode comes back on activation, as before.
- **Wine patch 0062.** Minimising alone made FNaF come back black. Restored from the Dock, the
  window came back at 3840×2160: winemac took the Cocoa frame as the restored rect, and that frame
  had been set while the game's 1280×720 mode was mapped onto the whole screen. FNaF's last
  `WM_SIZE` was then 3840×2160, and it drew its frame at (1280, 720), off its back buffer
  (mtld3d logged the rejected `StretchRect`). A `Reset` doesn't correct that: like native D3D9,
  mtld3d keeps its own window moves from the program. AppKit restores a window to the frame it
  had, so the frame only says something new when AppKit moved it. winemac now keeps win32u's
  restore rect unless it did, and the restore sends `WM_SIZE` 1280×720, as Windows does.

Wine's d3d9 tests (`device`, `d3d9ex`, i686 under Hadron's Wine, mtld3d enabled), before and
after: `test_wndproc` 4253, 4294, 4298, 4416, 4420 and 4483, `test_lost_device` 12140–12195 and
d3d9ex `test_wndproc` 3107 pass, and no other site moves. On the mini, FNaF goes to the Dock
when another app takes the focus, and comes back fullscreen and drawing when restored from it.
The white strip at the notch that #178 also describes came when the small window was clicked
again; that path is gone, but it wasn't checked on a Mac with a notch.

## WiX installers spun on the test build, and `scripts/stop` left some of them running (#116)

Teardown's first launch on the mini's test build (0.4.1-dev.932d0f8, 2026-12-13) never started the
game: Steam's install script ran `VC_redist.x86.exe` (Visual C++ 2022), whose two Burn processes
(its `.cr` and `.be` copies) used about 90% of a core each for over 7 minutes. `sample` showed the
main thread in winemac, in `-[NSApplication _setPresentationOptions:...]`, called from a
`-[NSWindow _setFrameCommon:display:fromServer:]` notification, inside AppKit's
`-[NSWindow _displayChangedSoAdjustWindows:]`, inside another `_setPresentationOptions`.

That is the loop of the first version of 0061, the menu bar hiding of #86 (PR #230). Burn keeps
visible 0×0 windows at (0,0), which winemac shows as 1×1 windows in the top row. The first 0061
counted them, on their Cocoa frame: hiding the menu bar made AppKit re-place them, which brought the
menu bar back, Wine put them back (`REASSERT_WINDOW_POSITION`, about 9,900 times per window in 22 s
for three such windows of the `.be` process, `WINEDEBUG=+macdrv,+event`), and so on. 9606729 on
`retina-dpi` (4 December) fixed it: 0061 decides on `wineFrame` and leaves out windows without
visible content. The test build never got that fix: `test-latest` took 0061 from
`writecopy-tracking`, which branched from `retina-dpi` before it. Release builds have no 0061.

The 2022 x86 redistributable in a fresh prefix through `scripts/play` on the mini, with winemac built
from the test build's source and with the same source and the fixed 0061:

| Case | First 0061 | Fixed 0061 |
|---|---|---|
| `/install /quiet /norestart` | 41 s | 9 s |
| the same over the 2019 one (an upgrade: Burn removes the older bundle with that bundle's Burn) | 74 to 75 s (3 runs) | 8 s (3 runs) |
| `/install /passive /norestart` (Burn shows its progress window) | still spinning after 240 s | 9 s |
| the 2019 x86 one alone | 40 to 44 s (18 runs) | 9 to 12 s |
| `tests/win/close-message-window.c` (Burn's shutdown) | 15 s, then Burn gives up | 48 ms |

With `/quiet`, the first 0061 cost two 15 s timeouts per bundle (#86's Among Us numbers); with a
window shown, it did not end.

### `scripts/stop` and the watchdog did not see every Wine process

A `msiexec /qn ... REMOVE=ALL` of Teardown's run sat idle for 47 minutes after `scripts/stop`, its
parent gone. `scripts/stop`, the watchdog's memory count and `runtime_in_use` (whether a runtime
copy may be deleted) took for Wine processes only those whose command line has `C:\windows`,
`C:\Program Files`, `Z:\` or `wine` in it, and lsof decided among those. A Wine process shows its
Windows command line, which need have none of them: Burn's elevated copy runs as
`C:\users\<user>\AppData\Local\Temp\{...}\.be\VC_redist.x86.exe -q -burn.elevated ...`, the
older bundle it removes as `C:\ProgramData\Package Cache\{...}\VC_redist.x86.exe`, and a program
can start `msiexec /qn ...` by its bare name. With the redistributable spinning, the test build's
`scripts/stop` killed everything but the `.be` process and said "remaining Hadron processes: 0".

Every Wine process is accounted (`ps -o ucomm`) under the name of the file it ran, which Wine does
not change: `wine`, and `wineserver` for the server. The scripts now take processes by that name,
skipping zombies, which keep only their name (the laptop had five `wine` zombies, which
`runtime_in_use` would have counted as live processes it could not look at). The same run with
the changed `scripts/stop` leaves nothing; `tests/mac/test-runtime-versions.sh` passes.

Open: with the fixed 0061 and `WINEDEBUG=-all`, 3 of 38 runs of the 2019 redistributable never
ended, all three within one half hour (none of the last 24): Burn's log ends `Exit code: 0x0`, but
the bundle's first process stayed, idle, until killed. In one upgrade the older bundle's `.cr`,
started by the 2022 one to remove it, spun in translated x86 code until killed. Neither happened in
18 runs with the first 0061, whose 15 s waits change the timing, nor in 8 runs with `+process`. A
race until shown otherwise; not caught live yet.

## Steam's beta moved the tool name, and NotProton read it anyway (fixed, #115, issue #265)

Steam 1796769581 crashed before sign-in for a reporter with Hadron set up; without Hadron it
started. Upstream NotProton had the same report on beta 1795048523 (its issue #309, fixed in
[`cfad0ba`](https://github.com/NotProtonNot/NotProton/commit/cfad0baaabd8cc447cc6362009c29e7013015e72)).
That client grew the compatibility tool entry twice: the fields from the install path on moved by
16, which the existing probe reads, and the fields from the gate flags to the display name moved
by 8, which nothing read. NotProton read the tool name at the fixed 0x40, which on that client is
another field, and `strcmp` on it in `np_compat_registered_tool` (reached from the
`BIsCompatibilityToolEnabled` hook at client start) crashed Steam.

The deeper fault was that a failed layout probe changed nothing: `hooks.c` ignored the probes'
results, so the hooks installed on the baseline offsets and `np_compat_force_enable` wrote a byte at
a guessed place in the manager on every compat query. Signatures resolving says only that the
functions were found, not that the structures they touch kept their shape.

NotProton patch 0010 ports `cfad0ba`: the head's shift comes from where `YldRegisterTool` loads the
name, every head field goes through `np_compat_tool_off`, and a tool list is walked only after each
name pointer reads (through `vm_read_overwrite`) as a short printable string. Patch 0011 installs
the compat and webui hooks only when the tool layout, the name and the enabled flag all probe;
otherwise the log says `hooks: Steam build N: the X probe failed ... Steam Play integration stays
off`, and Steam runs as it would without Hadron. The log also names the running build (from the
newest `package/steam_client_*.manifest`) next to the signature database it picked.

On stable 1794536281 the probes, run against the installed `steamclient.dylib`, read a tail shift
of +8, a head shift of 0 and the enabled flag at 0x810, so nothing changes there. The beta cases
are upstream's instruction words from 1795048523 in `dylib/tests/compatcheck.c`; no beta client
was run. `core/loader.c` still deletes Steam's `.crash` marker at every start (NotProton has done so
since its first release, so that a leftover marker does not make Steam reinstall itself and drop
the inserted library); it also hides a crash loop from Steam's own recovery.

**Steam 1797451042, now Valve's stable client.** coodos reported the first crash on this build and
tested the head-shift fix on it (PR #280). With 0010 and 0011 the probes pass there (tail +16, head
+8, enabled flag at 0x810) and all 8 hooks install, but two problems remained.

The first was a startup race. The loader thread polls for `steamclient.dylib` and spends about a
second resolving signatures. In that second this client loads its app manifests and runs its first
compat pass, so it saw Steam Play off. `content_log.txt` shows `Loaded 15 apps` at 11:46:07 and
`hooks: 8/8 installed` at 11:46:08. It then removed the Windows depots from the configuration of
every installed Windows game: Subnautica, FNaF, Geometry Dash, Undertale, Mandagon, Among Us,
Half-Life and Portal (`config changed : removed depots`). It marked them Update Required with
delayed updates, and the Steamworks Shared commit deleted 171 files. Among Us then failed with
AppError_29 "Invalid platform". This happened on both starts of 1797451042 and never on 1794536281,
where the hooks happened to finish first.

The flag had a second, separate problem on this client. Its `CCompatManager::Init` signature
resolves to a method of another object. The log now says `hook_CCompatManager_Init: called on
something other than the manager`, so `np_compat_force_enable` had been writing a byte at 0x810 of
that object.

Patch 0012 installs the steamclient hooks from a dlopen hook as the library is returned, before the
client calls into it. It is upstream's loader change from `cfad0ba`, which 0010 had left out. Patch
0013 ports upstream's `a3b107b` with the guard from `f130005`. Post-logon, Steam reads the flag once
through the manager's first virtual (`LDRB w0,[x0,#flag]; RET`) and skips the compat pass on a 0.
That vtable slot now forces the flag and answers 1. It is replaced only when it is that exact
getter, at the probed offset, and only when all of 0011's probes passed. With a failed probe Steam
Play stays off and the flag is never forced, which is the point of 0011. The Init hook forces the
flag only on an object that carries the manager's vtable.

Upstream's `f130005` also switched the getter from a vtable write to a code redirect through its
new `island.c`, for users with AMFI validation disabled. That part was not ported.

Tested on the mini with Steam 1797451042 over three starts. Each start logged `installing the
steamclient.dylib hooks from dlopen` and then `first enabled query, the flag was 1`, and no start
logged a `removed depots` line. On the first start Steam undid the earlier damage: Portal dropped
the Mac depot 403 that the bad start had added (48 files). The other seven games' delayed updates,
started from the Downloads page, each committed `0 updated, 0 deleted` against their Windows
depots, since the files had never been removed. Steamworks Shared downloaded 161 MB and committed
171 files. Among Us reached its menu on two starts, and Portal reached its menu.

The second problem was the per-game compatibility page. This client builds it with template
literals and calls helpers by name (`gt()`, ``A(`#…`)``), so the selecttool gates 0, 1, 2 and 5
matched nothing and the page stayed unpatched. Patch 0014 adds the page as a third shape, selected
by the backtick form of the probe. Its anchors follow upstream's `g_gates_selecttool_ui`, checked
against the client's chunks (`chunk~5ad53110ba.js`). The graphics options need Steam's dialog
section, checkbox and dropdown, which now come from a shared chunk (`chunk~1fa4b8f2ff.js`) under
names that change with each build. Three fixes register them as `globalThis.MSCXUI` where that chunk
defines them, as upstream does. On the mini a game's Properties showed Compatibility, with the tool
picker offering Default and Hadron, and the Graphics panel under it.

Upstream's newer signature database (1790904859.json) is not needed: the pinned 1789086785.json
resolves 15/15 on 1797451042. Upstream's `b47693e` fixes a 1797451042 change in its multiple
controller input fix, which this queue does not carry.

**The review of 0010 to 0014.** Four points from an independent review, each fixed in the queue:

- 0013 finds the manager's vtable through the RTTI pass, which took a type name only when it
  occurred once in `__TEXT` with a NUL before it, and matched a typeinfo's name pointer exactly. On
  Apple platforms a typeinfo whose name is not unique across images carries bit 63 in that pointer,
  and a name in `__TEXT,__const` need not follow a NUL. Either would have left the enabled query to
  the client, and with it the depot race. Patch 0015 ports upstream's `c7551df`, which collects up
  to 64 copies of the name and lets the vtable shape choose; its cases run as `make rtticheck`
  (four of the nine fail on the old resolver). A missing manager vtable is now logged as an error.
- 0010 checked each tool name with one 64-byte `vm_read_overwrite`. A read that runs into an
  unmapped page fails as a whole, so a short name near the end of a page failed, as did any name of
  64 characters or more, and the first failure turned off the tool list until Steam restarted.
  Patch 0016 reads to the page end and then on into the next page, up to 256 bytes. It gives up on
  the layout only when no entry the client built reads; a wrong offset reads the wrong field of every
  entry. A single entry that does not read is skipped, and no name is read through its pointer.
  NotProton's own entry carries the name at the offset NotProton chose, so it does not count as
  proof. The compatcheck cases for this fail three times on the old reader.
- 0012 installed the steamclient hooks from the dlopen, but the steamui hooks (the page patches
  among them) only from the loader thread, after its 60-second wait for `steamclient.dylib`. When
  the library loaded after that, nothing installed them. Patch 0017 has a dlopen after the loader
  thread's wait start a thread that installs them.
- A failed probe (0011) leaves Steam Play off, and Steam then drops the Windows depots exactly as
  in the race. `scripts/steam-status` now reports `unsupported` when the library's log from Steam's
  last start says a probe failed or the signatures are out of date. Hadron.app then says "Hadron
  needs an update", and the guide's Update Required section covers it.

Tested on the mini with Steam 1797911173, which Steam had updated itself to since the entry above.
The test used a copy of the 0.4.1-dev.622a5fb runtime with the new library and `steam-status`.
Steam signed in. The probes passed (tail +16, head +8, flag at 0x810) and the getter was bound
(`enabled query answered here`, `first enabled query, the flag was 1`). All 8 steamclient hooks and
2 steamui hooks installed, and the compat page was patched (`[selecttool] 6 gates`). No tool name
failed to read, and `content_log.txt` had no `removed depots` line. `steam-status` said `installed`
on the real log, `unsupported` on logs ending in a failed probe or out-of-date signatures, and
`installed` again once a later start followed.

## vkd3d-proton named the copy stage after vkCmdUpdateBuffer; with precise barriers its query shader hung the GPU (fixed, #109)

After the Mesa update of #103, a full run of vkd3d-proton's suite (585 tests, stress tests left out)
found nine tests that pass on 0.4.1's driver but hang or fail on the new one:
`test_query_occlusion`, `test_virtual_queries`, the three `test_render_pass_suspend_resume_opts_*`,
the line and quad tessellation tests, and `test_write_buffer_immediate`. The test process sat in
`kk_timeline_wait` on a Metal shared event that the GPU never signalled.

**Found by narrowing the barriers.** A local KosmicKrisp build that widened every application
barrier made the hangs go away. Widening only what a barrier waits for did too, and so did adding
the compute stage alone (`MTL_STAGE_DISPATCH`); vertex, fragment and blit did not. Logging the
application barriers that lacked the compute stage turned up one: source `COPY`, destination
`COMPUTE_SHADER`, which KosmicKrisp maps to "after blit".

vkd3d-proton records it after uploading a query list with `vkCmdUpdateBuffer`, before the compute
shader that gathers query results from that list. The Vulkan specification puts `vkCmdUpdateBuffer`
in the Clear Commands chapter, and `VK_PIPELINE_STAGE_2_CLEAR_BIT` is the stage of clear commands;
`VK_PIPELINE_STAGE_2_COPY_BIT` covers copy commands. The barrier therefore does not order the
upload. KosmicKrisp runs `vkCmdUpdateBuffer` as a compute dispatch and maps `CLEAR` to blit,
fragment and dispatch, but `COPY` to blit only. Before its barrier rework every encoder ended in a
full barrier, which hid the error; now the gather shader can read the list before the upload lands.
Drivers whose copy and clear stages are the same hardware stage never show it.

**The fix (vkd3d-proton 0005).** The query-list barrier names `CLEAR`. `WriteBufferImmediate`,
which also writes with `vkCmdUpdateBuffer` and is tracked as a copy write, adds `CLEAR` to the
tracked transfer stages and to the deferred `COPY_DEST` -> resource barrier, only when such a
write is pending. With it, on the new driver: the hangs are gone, `test_write_buffer_immediate`
passes, and the other tests give 0.4.1's results (`test_virtual_queries` and the quad tessellation
tests keep the few failures they have on 0.4.1). No KosmicKrisp change.

`test_unused_attachments_mix_and_match` fails a different number of checks on every run (1,978 to
2,145 of 5,227, with either driver and either vkd3d-proton build): a race, open.

The rest of the run, 52 tests that fail the same way on 0.4.1's driver, is the list to work through
next; the one closed so far is #108.

## Calls from x64 code into Wine spent most of their time switching FEX's floating-point mode (fixed, #107)

FEX runs translated x86 code with FPCR.AH and FPCR.NEP set (Arm's alternate floating-point
behaviour, FEAT_AFP, which matches SSE's NaN and flush rules) and clears them for native code. It
wrote FPCR on every exit to ARM64EC code, on every entry back, and around every x87 softfloat call.
On the M4 a write that changes FPCR costs about 8 ns, a write of the same value 2.5-3 ns and a
read 0.2 ns (`fpcrcost` probe, 2026-12-07). Measured with `tests/win/fex-crossings-bench.c` on the
mini, an x64 call into a Wine DLL took 27 ns against 0.9 ns native, and 5.2 ns with
`FEX_HOSTFEATURES=disableafp`: most of it was the two writes.

Patch 0013 sets the mode only where translated code needs it. Each entry point of a multiblock with
an op that may emit a floating-point instruction or touch FPCR reads FPCR and writes it only when the
mode is not yet set; branches inside the multiblock skip the check, so loops pay nothing. The exit to
native code clears the mode only when it is set. The x87 fallback handlers are integer softfloat, so
their calls leave FPCR alone. The bits written are the old ones, and native code sees what it saw
before. Disk caches from older builds expect the mode on entry, so `DownstreamVersion` goes to 2.

Rejected: setting the mode only when MXCSR asks for DAZ or FTZ (AH also decides which NaN an SSE
operation returns and how min and max treat NaN and signed zero, so results would differ), and
keeping the mode set across native calls (the procedure call standard requires NEP clear there, and
native code would compute differently).

Results on the mini, ns per operation, before and after (two runs each): last error 27 to 5.4, thread
id and TLS 26 to 5, critical section 62 to 16, SRW lock 75 to 28, malloc 85 to 28, HeapAlloc 81 to
26, QueryPerformanceCounter 58-71 to 43-45, x87 arithmetic 125 to 46, x87 transcendentals 537 to
411. Plain translated code (integer, SSE loops) is unchanged. A first version that checked the mode
at every IR block made a tight SSE loop 76% slower; checking at entry points does not.

Checked:

- `tests/win/fex-mxcsr.c`, 224 checks with values from the Intel SDM (rounding modes, DAZ, FTZ with
  tininess after rounding, NaN propagation, min and max with NaN and signed zero, scalar ops keeping
  the upper lanes, x87 precision and rounding, SSE after native calls), passes before and after.
- `tests/win/fex-fpmix.c` built for SSE2, SSE4.2 and AVX2 with FMA gives bit-identical checksums.
- A probe build (not committed) scanned the code emitted for every op that runs without the mode
  for floating-point instructions: none in about 13,000 ops over these programs; with the check
  forced off it found 28-255 per program and the MXCSR test failed 33 checks.
- An independent review traced every way into and out of translated code and every emitter for ops
  not on the list, and found nothing that runs in the wrong mode. Its remaining notes: the op list
  matches op names, so a future op could be missed; and the 32-bit build's x87 handlers were checked
  from source, not disassembled.
- Games on the mini: Factorio's own benchmark on a generated map runs and gives the same tick time
  (0.1 ms per tick, too light to show a difference). Half-Life (32-bit, WoW64 FEX) reaches its menu;
  `lsof` showed the patched DLLs mapped.

Open: the first Half-Life launch with the patched build logged two critical-section waits that timed
out (the process heap, "blocked by 0000", and the loader lock) and then went on to its menu. Ten
more launches, five per build alternating and two per build with FEX's disk cache off, logged none,
and the four earlier Half-Life logs on the mini have none. The cause is not known; that launch was
also the one that wrote the new disk cache.

## A moment of critical memory pressure stopped Subnautica 2 while it loaded its menu (fixed, #106)

With KosmicKrisp's shader cache warm, Subnautica 2 on the 16 GB mini stays at 2.5 GB for two minutes
and then grows to 11.3 GB within 7 seconds as it loads the menu. macOS reported critical memory
pressure (`kern.memorystatus_vm_pressure_level` 4) for the one sample that caught the jump, and the
watchdog, which stopped the game at the first critical sample, stopped it twice in a row on
2026-12-07 (`~/Library/Logs/Hadron/1962700-20261207-202001.mem.log` and `-203023.mem.log` on the
mini). Installed runtimes have the same rule, so a player on a 16 GB Mac could see the same.

Memory running away keeps the pressure critical; a load does not. The watchdog now stops the game
only once critical pressure has lasted 3 seconds (`critical_grace_s` in
`scripts/watchdog-policy.sh`), which still catches a runaway within a few seconds of the first
critical sample. The other limits (swap growth and footprint in a checkout, free disk) are
unchanged. `tests/mac/test-watchdog-policy.sh` replays the recorded sequence: critical for 3
samples continues, for 4 stops, and any lower sample in between starts the count again.

## A program's own TLS callbacks are told about process exit (#94, issue #133)

Issue #133 is Portal 2 sometimes showing Source's "Illegal termination of worker thread" assert when
quitting. The check is in `CThread`'s destructor, which runs in tier0.dll's `DLL_PROCESS_DETACH` and
asks `GetExitCodeThread` whether the thread is `STILL_ACTIVE`. The issue guessed that Wine ends
the other threads at exit later than Windows does. It doesn't.

`tests/win/exit-thread-state.c` starts six threads (two sleep in a loop, two wait on an event that
is never set, two spin), then calls `ExitProcess`. A DLL's `DllMain` and the program's own TLS
callback both record each thread's exit code at `DLL_PROCESS_DETACH`. The DLL is loaded with
`LoadLibrary` or, built with `-DSTATIC_IMPORT`, imported.

| | Windows 11 (VM) | Hadron (mini) |
|---|---|---|
| Runs with threads still `STILL_ACTIVE` at DLL detach | 45 of 60, up to all six threads | 0 of 110 |
| Program's TLS callback called at exit | 70 of 70 runs, after every DLL | never (with 0055: 50 of 50) |

On Windows the threads are often still running, and their handles unsignaled, while DLLs detach:
`NtTerminateProcess( 0, … )` doesn't wait for them. Wine waits, so a program sees less of this race
under Hadron than on Windows. Portal 2 quit cleanly six times out of six on the test build, so #133
stays open but unexplained, and isn't a thread exit bug.

The test did find another difference. Wine calls the main program's TLS callbacks at
`DLL_PROCESS_ATTACH` and for every thread, but never at `DLL_PROCESS_DETACH`, so a program that
flushes or frees something there never did (upstream Wine 12.0-rc1 does the same). Wine patch 0055
calls them in `LdrShutdownProcess`, after `process_detach` has told every DLL, which is the order
Windows uses. With it the test logs the DLL's detach and then the program's in all 50 runs, 32- and
64-bit, with the DLL loaded or imported, as on Windows. Portal 2 starts and quits with it.

## Wine's 16-bit OpenGL pixel formats could not be drawn to (fixed, #93)

Half-Life's log showed `color_format_from_pfd Unsupported format type 8235 bits 5/6/5/0` and
`create_framebuffer glCheckFramebufferStatus returned 0x8cd6` twice at every start. Wine lists 18
window pixel formats of 5/6/5 bits, made from the host's OpenGL configurations, but its framebuffer
surfaces (win32u's `create_framebuffer`) had no colour format for them: the colour attachment was
made with `GL_NONE`, the framebuffer stayed incomplete, and every clear, draw and read on such a
window failed with `GL_INVALID_FRAMEBUFFER_OPERATION`. Upstream Wine (checked 2026-12-04) has the
same gap.

Wine patch 0055 gives 5/6/5 `GL_RGB565` and 5/5/5/1 `GL_RGB5_A1`, both formats every GL 4 driver
must render to; Vulkan requires 5/6/5 as a colour attachment, so Zink has it. No format Hadron lists
is 5/5/5/1, so that line is untested here.

`tests/win/gl16.c` makes a context on every 16-bit window format, clears to magenta and reads the
buffer back (the back buffer, or the front one for single-buffered formats). On the mac-mini with
the 0.4.1 test build (932d0f8), started in its desktop session (from an ssh login winemac can't
reach the window server and Wine runs without a display driver), 32- and 64-bit alike: 0 of 18 formats right before (read 0,0,0,
error 0x506), 18 of 18 with this patch's `win32u.so`. Half-Life sets a 5/6/5 format only on two
windows it makes while starting; its game window uses 8/8/8/8 with or without the patch, and the
two errors are gone with it.

Open: Windows lists no such formats. A Windows 11 VM with a GTX 1060 (NVIDIA driver, 32-bit
desktop) lists 220 pixel formats and no 16-bit window format; a VM without a GPU lists 36 software
formats, none 16-bit either. So a game that asks `ChoosePixelFormat` for 16 bits gets a 32-bit
format there and can get 5/6/5 under Wine, and would then draw in 16-bit colour. Half-Life doesn't
(above). Whether Wine should list them is a question for its format list, not for this patch.

## Every launch waited 35 s for the Mac's own name over multicast DNS (fixed, #92, issue #238)

On the mac-mini a game took about 47 s from Play to its process starting (Subnautica: window at
85 s, title at 104 s). A `+timestamp,+service` trace of `wine cmd /c exit` against the game's
prefix showed two gaps in wineboot: 35 s before `ProcessRunKeys RunServicesOnce`, and 10 s for the
NDIS service, which wineboot gave up on ("receiving command result timed out", error 1053).
`sample` of wineboot in the first gap: dnsapi → `getaddrinfo` → `mdns_addrinfo` →
`_mdns_search_ex`, waiting in `kevent`.

macOS names the computer `name.local`. wineboot's `create_computer_name_keys` resolves that name
(`getaddrinfo` with `AI_CANONNAME | AI_DNS_ONLY`, which ws2_32 hands to dnsapi), and dnsapi's
`get_hostinfo` resolved it again with the host's `getaddrinfo`. A `.local` name is resolved by
multicast DNS, and macOS holds a program's multicast queries until the user answers the "find
devices on local networks" prompt; the query waited out its 35 s timeout. The same lookup from
Python on the mini took 0.01 s: Python has the permission, `wine` had not been asked. The NDIS
timeout was the same wait in winedevice, which loads dnsapi; it went away with the fix.

On Windows (the win11 VM, `hostprobe.exe`) `getaddrinfo` of the computer's own name answers in
0 ms with its interfaces' addresses (link-local IPv6, then IPv4), and so do `getaddrinfo("")`,
`DnsQuery` A and AAAA, and `gethostbyname`. Windows asks no server about its own name.

**Change** (wine 0055, 0056): for a name in the `local` domain, dnsapi takes the addresses the
default routes leave from (a connected UDP socket's source address; nothing is sent), and ws2_32's
`getaddrinfo` lists the interfaces' addresses for the computer's own name, with or without
`.local`, IPv6 first, each passed through `getaddrinfo` as a numeric host so service and hints
apply as before. Other `.local` names still go to multicast DNS, as they should.

**Measured** on the mini (scratch runtime, Subnautica from Steam): `wine cmd /c exit` 46 s → 3 s;
`Subnautica.exe` started 2.4 s after Play (was 47 s), its window at 5.8 s (was 85 s), the title
screen at about 13 s (was 104 s). `hostprobe.exe`: every own-name query 35 009 ms → 0 to 4 ms.

**Review fixes** (Codex, three points, all confirmed):
- **`AI_NUMERICHOST`.** The own name was answered even under this flag, which Windows fails with
  `WSAHOST_NOT_FOUND` (Microsoft's `getaddrinfo` documentation; the host's `getaddrinfo` fails it
  too, without asking the network). ws2_32 now leaves such a request to the host.
- **Loopback fallback.** With no interface but loopback up, `AF_UNSPEC` got `::1` alone: the
  loop's condition ended it after the IPv6 loopback pass. Both loopback passes now run.
- **Link-local IPv6 in dnsapi.** With no IPv6 route and no global IPv6 address, dnsapi answered
  AAAA with nothing, where Windows answers with a link-local address (the win11 VM's own
  addresses are link-local IPv6). It now falls back to the first link-local address.

`tests/win/own-host-name.c` checks `getaddrinfo` of the own name (as `gethostname` gives it, its
first label and `""`) and of `localhost` for `AF_UNSPEC`, `AF_INET` and `AF_INET6`, with
`AI_NUMERICHOST` and `AI_CANONNAME`, and `DnsQuery_A` A and AAAA, against Windows' answers: the
hostprobe results above, and for `localhost` and `AI_NUMERICHOST` Windows' documented behaviour.
The win11 VM was not running, so the test itself has not been run on Windows. On the mini (scratch
copy of the test-0.4.2 runtime, Wine's `ws2_32.so` and `dnsapi.so` swapped): the PR's first
version fails the three `AI_NUMERICHOST` checks, the fixed one passes all 32, every lookup in 0 to
6 ms. The mini has a global IPv6 address and every interface up, so the two fallbacks were checked
by compiling the changed functions natively against a fake interface list: loopback only gives
`::1, 127.0.0.1` for `AF_UNSPEC` (was `::1`), and IPv4 plus `fe80::1234` without routes gives
AAAA `fe80::1234` (was `::`).

**Open:** the local-network prompt itself still appears once a game touches the network (it
showed over Subnautica's title). That one is the user's to answer and is what Windows' firewall
prompt corresponds to. Measuring the remaining launch stages against Windows is next.

## Trackpad scrolling in fractions of a notch by default (#91; reverted by #139)

Subnautica's lists scrolled in jerks with a trackpad. winemac added a trackpad's movement up into
whole notches of WHEEL_DELTA (120), sending a full notch as soon as any movement came and then
nothing until it was paid back, so a smooth swipe reached the game as uneven steps. A Windows
precision touchpad sends fractions of WHEEL_DELTA ("high-resolution scrolling"), and Unity adds
them up. With `HADRON_PRECISE_SCROLLING=1` the same swipe was smooth (checked by the user,
2026-12-04).

**Change** (wine 0055): fractions are the default. A clicky wheel still sends one notch per
detent. `UsePreciseScrolling=N` or `HADRON_PRECISE_SCROLLING=0` sends whole notches again, for a
game that moves a fixed step per message.

**Open:** the scale. A trackpad's pixels become notches at 3 of macOS's lines (30 px) per notch,
so a Windows program scrolls as far as a Mac app would if it scrolls 3 lines per notch.
Subnautica moves further per notch and feels fast. What a Windows touchpad sends for a given
swipe is not measured: the Windows VM has no touchpad, and Windows cannot inject touchpad input.
A measurement on a Windows laptop (a slow two-finger swipe of known length, logged by a probe)
would settle it.

## Mouse moves: a window-server query per move, and AppKit merged them (#90, issue #218)

DevSeldron's diagnosis: `handleMouseMove:` asked the window server which window is under the
cursor (`windowNumberAtPoint:`, synchronous) for every plain mouse move, while a drag took the
event's window; and AppKit merges mouse-moved events but never dragged ones. A game doing
mouselook from the cursor stuttered unless a button was held.

**Fix** (wine 0055): while the cursor is clipped inside a window (as games, and GLFW's disabled
cursor, clip it), take that window from the event, as for a drag; turn AppKit's merging of
mouse-moved events off. Windows gives raw input every report and merges only queued
`WM_MOUSEMOVE`, which wineserver also does.

**Measured** (`tests/win/mouse-rate.c` with the cursor clipped, `tests/win/move-mouse.swift`
posting about 780 moves a second for 5 s, three runs each, idle window server, 120 Hz display):

| | WM_MOUSEMOVE | raw input | gap p99 | gap max |
|---|---|---|---|---|
| before, move | 517-598 | 516-598 | 9.9-12.8 ms | 13-26 ms |
| before, drag | 599 | 598-600 | 8.8-10.9 ms | 15-23 ms |
| after, move | 784-797 | 1080-1115 | 9.5-9.8 ms | 17-18 ms |
| after, drag | 727-808 | 1148-1305 | 9.0-9.9 ms | 12-17 ms |

Plain moves now arrive like drags. `windowNumberAtPoint:` itself measured mean 41 us, p99 90 us,
max 4.2 ms idle; its cost under a game's presentation load, which the report is about, was not
measured here.

## Alpha cursors and Dock icons were drawn darker at their soft edges (#89, issue #55)

winemac turns a Windows cursor or icon frame into a `CGImage` by drawing it with `DrawIconEx`
onto a cleared 32-bit buffer (`create_cgimage_from_icon_bitmaps`, `image.c`). For a frame with
alpha, `DrawIconEx` alpha-blends the icon's premultiplied bitmap onto the buffer, which leaves the
colours premultiplied, but the buffer went to Core Graphics as straight alpha
(`kCGImageAlphaFirst`). Every partly transparent pixel came out darker.

**Measured** (`tests/win/alpha-cursor.c`: a 32x32 cursor, left half white at alpha 128, right
half opaque red; the cursor macOS shows read back with `NSCursor.currentSystem`): before,
(128, 128, 128, 128) for the white half; with wine 0055, (255, 255, 255, 128). Red unchanged.
Subnautica's cursor, read back the same way over its menu: an edge pixel at alpha 193 went from
(69, 139, 145) to (91, 184, 192), the arrow's own cyan; over a light background its edges had a
dark fringe, now gone. Whether this is what #55 reported ("artifacts") still needs a look by eye.

**Fix** (wine 0055): declare the buffer premultiplied. Upstream winemac has the same code. The
same function makes Dock and status-item icons from a program's icon, so those get the fix too.

## Opening installers, batch files and shortcuts like a double-click (#88, issue #209)

Hadron opened only `.exe` files. Windows opens an `.msi` with Windows Installer, a `.bat` or `.cmd`
with `cmd` and a `.lnk` by starting its target, all through `ShellExecuteEx` and the file
associations. `scripts/play` now hands any file other than an `.exe` or `.com` to Wine's
`start /wait /unix`, which does the same in the prefix, and the app opens and registers those
types. `/unix` takes the next word as the file and ends the options, so `/wait` goes first.

**Shortcuts: a Wine bug, fixed (wine 0055).** On Windows, `ShellExecuteEx` with
`SEE_MASK_NOCLOSEPROCESS` on a `.lnk` returns the target's process, so `start /wait` waits for it
and returns its exit code (`tests/win/shellexecute-wait.c`, `mklnk.c`,
`reference/shellexecute-shortcut.txt`). Wine opened a shortcut through the link's
`IContextMenu::InvokeCommand`, which can't return a process: no handle, `start /wait` back at
once with 0. Wine now opens a shortcut with the open verb through the link object with the
caller's `SHELLEXECUTEINFO`. A shortcut's own arguments are now passed to the target when
`InvokeCommand` is called with a plain `CMINVOKECOMMANDINFO` too; before they were dropped.

**Measured:** a batch file's `exit /b 7` comes back as 7; Wine Mono's support `.msi` installs and
registers with Windows Installer; a bad `.msi` returns msiexec's 1627 cut to 8 bits (91), as every
Windows exit code over 255 is in a Mac process status.

**Not yet run end to end through `program-run`**: the watchdog stopped every test launch because
free disk had fallen under 5 GB (my scratch prefixes); `play` alone returned the right codes.

## A window tool's tile left a maximized window maximized (fixed, #85)

A Mac window tool that tiles a maximized window, such as Rectangle, left it maximized as far as the
program knew: it kept its restore button, and restoring it, from a double-click on its title bar
or the program's own button, sent it back to its old rect, wherever the tool had put it.

winemac already restores a maximized window, keeping its frame, when the user starts to resize it
live or drags it by its title bar (`windowWillStartLiveResize`, `WINDOW_RESTORE_REQUESTED` with
`keep_frame`). Wine patch 0055 does the same for any frame change from the Mac side, at the first
change: no timer, no judging of where the window ended up. Excluded:

- Wine's own frame changes: the handler finds nothing changed.
- Frames macOS adjusts from what Wine set: they come with `skip_size_move_loop` (when a window is
  shown, after `setFrame`). So now does the move Cocoa makes when a window's style changes. A
  window that loses its title bar as it is maximized (`own-frame nccalc`) was moved down by the
  title bar's height and reported as the user's move. With the rule alone, maximizing it with a
  double-click un-maximized it again.
- A frame AppKit sets after constraining the frame the window already has, as it does to keep a
  title bar below the menu bar (`constrainFrameRect:` called with the current frame). A captioned
  window maximized over the whole monitor, as games do for borderless (`own-frame standard check
  monitor-minmax`), was moved below the menu bar by AppKit after Wine's frame, without the flag,
  and restored (reported in review, on a 3024×1964 display with Wine 11.23). A frame a window tool
  asks for is constrained from a new frame, not the current one, and still restores the window:
  AppKit pushes a tool's 0,0 864×1100 down to 0,33 864×1024, and the window is restored there.
- Fullscreen, a live resize and a drag, which have their own paths.

A window tool sets a frame in steps (Rectangle: the size, the position, then the size again). A
restore posted at the first step came after the others and set the Cocoa frame back to the first
step's. The restore is therefore sent while the frame event is handled, when win32u doesn't set
the Cocoa frame back. A program that keeps the window maximized takes the frame, as before.

The restore comes between `WM_ENTERSIZEMOVE` and `WM_EXITSIZEMOVE`, as on Windows when a maximized
window is dragged or snapped, so a program that saves its placement or commits a resized surface at
the end of a move or size still hears it. `own-frame hold` prints the pair: with the tool's left
half at 192 DPI, both arrive around the restore (before: neither), and the frames are unchanged.

One rule for every window, as Windows' own window tools have it: FancyZones sets a window's
placement (`SetWindowPlacement`, `ShowWindow`), not the title bar's `SC_RESTORE`. The new frame
becomes the window's normal one, and it is shown normal without activating it
(`SW_SHOWNOACTIVATE`), so a window a tool arranges in the background (a tool sets every window's
frame without activating the app) is restored and stays in the background. A program's own
`SC_RESTORE` handler isn't asked, as with FancyZones. `own-frame hold-maximized second` opens a
plain window in front of the maximized one: with the tool's left half, the window behind is
restored to the half, and neither window is activated or deactivated (on 0.3.3 it stayed
maximized). The single-window case is unchanged.

Also run once, at 192 DPI, against 0.3.3 and this patch:

- A program changes the display mode while its window is maximized (`own-frame standard
  hold-maximized mode`: 640×480 and back, emulated, as Hadron does every mode change). The window
  stays maximized on both, and Wine doesn't move it for the mode on either.
- A window started maximized on the other display (`own-frame standard hold-maximized
  elsewhere`): maximized over that display's work area on both, and it stays maximized.
- macOS's own fullscreen (the green button, through Accessibility), then `win-info maximize`. On
  0.3.3, on the previous version of this patch and on this one, the program usually stops while
  its window is in fullscreen (its thread waits in `sync_window_min_max_info`), so the maximize
  never arrives: 4 runs of 4 on 0.3.3, 3 of 4 with this patch. In the run that got through, the
  window was maximized and macOS left fullscreen; AppKit runs that as a live resize, and
  `windowWillStartLiveResize` asked for the existing restore (`SC_RESTORE`, keeping the frame)
  before any frame reached this patch, which then found the window not maximized. This patch
  changes neither; the stop is a separate bug.
- A program that maximizes its window when a move or size starts (`own-frame nccalc
  default-minmax hold enter-maximize`, then the left half): it stays maximized, as on 0.3.3. The
  patch acts on a window that was maximized when its frame changed, not on one the app maximized
  on `WM_ENTERSIZEMOVE`; the first version of this patch restored it.
- Not run: changing the Mac's display resolution while a maximized window is in front, which
  would have reconfigured the displays of the Mac the tests ran on. `_displayChanged` posts
  `REASSERT_WINDOW_POSITION` before Cocoa moves the window, and the reassert sets Wine's own frame
  again and drops the frame events queued meanwhile. But the back end takes frame events with
  posted input and the reassert only with sent messages, so a frame event could be handled
  first; the frames Cocoa sets during `_displayChanged` now come as Cocoa's adjustment
  (`skip_size_move_loop`), which this patch leaves alone.

Measured with `tests/win/own-frame.c standard hold-maximized` (a window started maximized), with
`tests/mac/ax-window.swift --frame` setting a frame as Rectangle does, and then `tests/win/win-info.c
restore`, a title-bar double-click. A display of 1728×1117 points (usable 0,33 1728×1024) with a
2560×1440 one at its right. Hadron 0.3.3's runtime, and the same runtime with this patch:

| Window tool's frame | 0.3.3 | Patched |
|---|---|---|
| left half, 0,33 864×1024, at 192 and 96 DPI | on the half, still maximized; restores to its old rect | on the half, not maximized |
| the other display's left half, 1728,0 1280×1440 | 1728,30 1280×1087, still maximized; restores to the first display | the same frame, not maximized |
| the whole other display | 1728,30 2560×1087, still maximized | the same frame, not maximized |
| moved, 100,100 1728×1024 | moved, still maximized | moved, not maximized |

Unchanged, and still maximized: `standard hold-maximized` (started maximized: 0,33 1728×1024),
`standard hold` and `nccalc default-minmax hold` maximized with `win-info maximize` (as a
double-click), on the main display and after moving it to the other one, and `popup default-minmax
hold` maximized over the whole display. The heights of 1087 on the other display are macOS
holding a frame a tool sets to the height of the display the window is leaving, with and without
this patch.

Again on Wine 11.23 (Hadron 0.4.1's runtime with trunk's Wine, the same displays), trunk against
this patch, at 192 DPI: the left half of each kind (`standard`, `nccalc default-minmax`, `nccalc`,
`popup`, `border`) stays maximized on trunk and is restored to the half with the patch; the window
behind (`second`) is restored without being activated; `enter-maximize` and a maximize after the
window is shown stay maximized. The other display's rows weren't run again. The monitor-sized
maximize the review found stays maximized here with and without the menu-bar exclusion: on this Mac,
AppKit constrains the frame inside Wine's own `setFrame`, which is flagged already, and never
constrains the window's current frame afterwards, so the exclusion is untested here. With it,
every case above is unchanged.

A self-framed window (`nccalc`) couldn't be resized by a window tool on 0.3.3 (#83 since): the
tool's size was refused and only the move applied, so without #83 such a window restores at its
full size where the tool moved it.

## A maximized window's hidden border showed past the screen's edges (fixed, #86)

Windows maximizes a window with a sizing border so that the border hangs past the edges of the area
it maximizes over: off the monitor, or under the taskbar, where the user never sees it. winemac
showed it. A maximized window that draws its own frame but leaves `WM_GETMINMAXINFO` to Windows
(Enterprise Architect's frame, `tests/win/own-frame.c nccalc default-minmax`) hung 2 to 3 points
past both sides of the display, and, started maximized, 5 points into the Dock. A popup without a
caption, which Windows maximizes over the whole monitor, hung past every edge.

Wine patch 0056 (win32u) clips the visible rect of a maximized top-level window to that area, but
only for a window that sits where the default maximize puts it: within the area, and past it by
no more than the border `get_min_max_info` gives it. The area comes from `get_maximized_rect`'s
rule, which the two now share: the work area for a window with a caption and a maximize box, the
whole monitor for any other. A window the program placed itself is left as it is, such as a game
that strips its caption and maximizes for borderless fullscreen, or one whose `WM_GETMINMAXINFO`
puts it over the whole monitor. What the program reads (`GetWindowRect`, `GetClientRect`,
`WM_NCCALCSIZE`, `GetWindowPlacement`) doesn't change.

Patch 0057 keeps winemac in step. The driver took a window whose visible rect is its whole window
rect for one that draws its own frame; a clipped one isn't, and would get a Mac title bar. It now
asks what win32u asks, with no monitor queries: the window is all client area, it's shaped, or its
style has no frame Wine draws. A frame the Mac side then gives such a window (a window tool) is the
whole window; it isn't at the default maximize's place any more, so win32u shows all of it. So it
is where winemac's `ShowWindow` takes a window's rect from its Cocoa frame, during a frame change
from the Mac side: with #182 (#85), which restores a maximized window a window tool tiles, a
maximized `own-frame nccalc default-minmax` (Enterprise Architect's frame) tiled to the left half
at 192 DPI restored to 1738×2058 px at -5,61, larger than the tile by the hidden border; it now
restores to the tile, 1728×2048 at 0,66. The other kinds (`standard`, `nccalc`, `popup`, `border`)
restored to the tile before and after.

`own-frame check` expects the area Windows maximizes a window over: the work area, or the whole
monitor for a window without a caption or a maximize box (`strip`, `popup default-minmax`) and for
`monitor-minmax`, with the sizing border hanging past it where Windows' own maximize hangs it.

On a second display, Windows shows the hanging border on the neighbouring display, where it
bleeds over. This hides it there too.

0056 and 0057 build on #83 (patches 0052 and 0053) and #85 (0055).

Measured with `tests/win/own-frame.c` and `tests/mac/ax-window.swift`, on a display of 1728×1117
points (usable 0,33 1728×1024). Each window was started maximized (`hold-maximized`) or maximized as
a title-bar double-click does it (`hold`, then `tests/win/win-info.c own-frame maximize`). Hadron
0.3.3's runtime; the first version of these patches (#173, which clipped every maximized window);
this one:

| Frame | How | DPI | 0.3.3 | First version | Patched |
|---|---|---|---|---|---|
| `nccalc default-minmax` | started maximized | 192 | -3,33 1733×1029 | 0,33 1728×1024 | 0,33 1728×1024, the usable area |
| `nccalc default-minmax` | started maximized | 96 | -2,33 1732×1028 | | 0,33 1728×1024 |
| `nccalc default-minmax` | double-click | 192 | -3,65 1733×992 | 0,65 1728×992 | 0,65 1728×992 |
| `nccalc default-minmax` | double-click | 96 | -2,65 1732×992 | | 0,65 1728×992 |
| `popup default-minmax` | double-click | 192 | -2,-2 1732×1121 | 0,0 1728×1117 | 0,0 1728×1117, the whole display |
| `standard strip` (a game's borderless fullscreen) | started maximized | 192 | 0,0 1728×1117 | 0,33 1728×1024, cropped | 0,0 1728×1117 |
| `nccalc monitor-minmax` | started maximized | 192 | 0,0 1728×1117 | 0,33 1728×1024, cropped | 0,0 1728×1117 |
| `standard monitor-minmax` | started maximized | 192 | 2,33 1723×1024, Mac title bar | | the same |

No frame gained or lost a Mac title bar. The window rect the program reads, started maximized at
192 DPI, keeps its border past the work area: -5,61 3466×2058 pixels (0.3.3: -6,66 3466×2058). A
window tool's left half of the maximized `nccalc default-minmax` window gives 0,33 864×1024 with
window rect 0,66 1728×2048 pixels, the whole frame. It stays maximized, as Hadron keeps such windows
(#85 changes that).

**Still open:** a window maximized after it was shown, as with the double-click here, comes out
32 points short at the top at 96 and 192 DPI, with and without these patches. The `nccalc` window
still has a Mac title bar when it is maximized, so Cocoa keeps the frame Wine sets below the menu
bar and moves the window down by the bar's height when it loses it. Its window rect's top then is
130 pixels, not 61. That move is Cocoa's adjustment of the frame Wine set, so the window rect keeps
its hidden border once Cocoa reports it as such (`skip_size_move_loop`), which #182 makes it do as
a window's title bar goes: -5,125 3466×1994 pixels at 192 DPI, -4,126 3464×1992 at 96 (0.3.3:
-6,130 3466×1984). With these patches alone it comes as a move from the Mac side, and the window
rect loses its hidden border: 0,130 3456×1984.

With Wine's `Decorated=N` option, win32u draws no window's frame, so every window draws its own.
winemac reads the option as win32u does (the `X11 Driver` key, and the app's own under
`AppDefaults`), so a clipped maximized window with a caption is still taken as drawing its own
frame. Measured with `standard hold-maximized` at 192 DPI and `Decorated=N`: 0,33 1728×1024 with
no Mac title bar (0.3.3: -3,33 1733×1029, no Mac title bar).

A window restored from the Dock converts its frame with the rects it had before it was minimized
(#82, Wine 0051). 0057 does the same for whether it draws its own frame (`normal_own_frame` beside
`normal_rects`, as the review combined the two). Measured on Wine 11.23 with `own-frame` minimized
through Accessibility and restored with a reopen event (a click on its Dock icon), twice:
`standard`, `nccalc` and `border` in a window, and `nccalc default-minmax`, `border` and `standard`
started maximized, all keep their window rect through both cycles, on trunk and with 0056 and 0057.
A build that judged the frame with the window's current `own_frame` kept them too: 0057 judges by
the style and the client area, which minimizing doesn't change, so no case here depends on
`normal_own_frame`.

Again on Wine 11.23 (Hadron 0.4.1's runtime with trunk's Wine, the same display), trunk against
0055 to 0057, `own-frame check` at 192 and 96 DPI: `popup default-minmax`, `standard strip`,
`popup monitor-minmax` and `popup` pass on both. `nccalc default-minmax` comes within 1 px of the
work area's sides and bottom (trunk: 3 px short at the bottom); its top is the 32 points still
open above. Maximized after it is shown, `nccalc default-minmax` reads -4,126 3464×1992 pixels
(trunk: -4,130 3464×1984) and shows at 0,65 1728×992 points (trunk: -2,65 1732×992, past both
edges of the display).

**Also still open, `border`:** maximized after it is shown, or started maximized, its window rect
loses its hidden border: 0,130 3456×1984 pixels (trunk: -4,130 3464×1984), so `check` finds its
sides 3 px inside where Windows hangs them (trunk: 1 px outside). AppKit moves the clipped window
below the menu bar, and 0057 maps the move keeping the border: -4,126. But that window's top is no
longer where the default maximize puts it, so 0056 stops clipping it, while the Mac frame stays
where AppKit put it; AppKit's second frame event for the same move then maps the frame with the
unclipped rects. Letting 0056 clip a window whose top is lower kept the border (-4,126 3464×1992,
within 1 px) but gave the maximized window a Mac title bar over its own caption, so it isn't in
these patches. What shows on the Mac is right: 0,65 1728×992, nothing past the display's edges.

## FEX's 80-bit x87 made 32-bit programs' floating point up to 125 times slower (#119)

Terraria (XNA on Wine Mono, a 32-bit .NET program) used 140% CPU at 60 fps on the mac-mini, took 66 s
to make a small world and over a minute to reach its menu. 32-bit Mono does floating point with x87
instructions, and FEX emulates x87's 80-bit registers in software unless `X87ReducedPrecision` is
set, which computes them as doubles. FEX's own Steam tool sets it by default
(`Source/Steam/ConfigTemplate.json`); Hadron did not.

`tests/win/clrbench.cs` (built with Wine Mono's `mcs` for x86, x64 and AnyCPU) times small .NET loops
on the mini, best of three (ms):

| Loop | 64-bit | 32-bit, 80-bit x87 | 32-bit, double x87 |
|---|---|---|---|
| double arithmetic and `Math.Sqrt` | 1785 | 10960 | 87 |
| `Vector2`-style float structs | 228 | 6954 | 368 |
| `Math.Sin`/`Math.Cos` on floats | 1995 | 15751 | 1741 |
| integer, arrays, virtual calls, `Dictionary`, `List` | same | same | same |

Every loop's result was the same to the last digit in both modes. Terraria on the 0.4.2 test build
(15f8f31), a fresh small world each run, as is, with `X87ReducedPrecision=1`, and as is again: 138-145%
CPU, 62-65%, 138-145%; world generation 67 s, 30 s, 66 s; menu after 80 s and 37 s; 60 fps (vsync) in
all three, and nothing visibly different in two minutes of play.

Windows and Wine start a 32-bit thread with the x87 precision control at 53 bits (control word
0x27f, `signal_arm64.c`), so its sums, products, quotients and square roots round as doubles do.
`tests/win/x87-precision.c` checks that: at 53 bits both FEX modes give Windows' result in every
case, FEX's 80-bit mode honouring the precision control, only at the cost of computing in software.
They differ for a program running at 64 bits, after `_controlfp(_PC_64)` or as built with mingw-w64,
whose startup code resets the FPU to 0x37f: there the double mode loses the extra 11 bits
(`1 + 2^-60 - 1` gives 0, not 2^-60). The exponent range of intermediate results is also a double's.
The precision control does not apply to the transcendental instructions (FSIN, FCOS, FSINCOS, FPTAN,
FPATAN, F2XM1, FYL2X, FYL2XP1): on Windows they give a 64-bit result whatever the control word says,
which rounds correctly to a double when stored. In the double mode FEX computes them as doubles, which
can be one ulp off: `fsin(0.5)` stored as a double gave 0x3fdeaee8744b05ef (0.47942553860420295) where
Windows gives 0x3fdeaee8744b05f0 (0.479425538604203); `tests/win/x87-after-exception.c` (#121) checks
that value and fails under the default for this reason. 32-bit Mono's `Math.Sin` and `Math.Cos` do
reach x87 (the benchmark's sin/cos loop got 9 times faster in the double mode), so their results can
differ from Windows by an ulp; the benchmark's sums agreed to the digits it prints, which does not rule
that out. 64-bit programs do their maths in SSE and are not affected.

`scripts/play` now sets `FEX_X87REDUCEDPRECISION=1`, and `FEX_X87REDUCEDPRECISION=0` gives 80 bits
again. Open: the exact fix is a double-precision fast path taken only while the precision control is
at 53 bits (or 24), 80 bits otherwise; FEX decides the mode when it translates, not from the control
word, so that is a change to its x87 translation.

Seen on the way: with hardware TSO (`HADRON_HARDWARE_TSO=1`) the 32-bit array, `List` and
`Dictionary` loops ran 1.7-3.6 times faster, and the float loops 10-15% slower (the 64-bit `Vector2`
loop 2.4 times slower). Not followed up yet.

Checked against Windows 11 (build 26300, a Haswell CPU under KVM) on 2026-12-23. `math-sweep`'s
results were compared bit for bit with those under Hadron, in both modes. In double precision the mode
differs from Windows in more than transcendental rounding:

- FSIN, FCOS, FPTAN and FPATAN are 1 to 4 ulps off in about half of the in-range inputs (fcos: 3,701
  at 1 ulp and 1,296 at 2-4 ulps, of 7,876).
- FIST and FISTTP of a value out of the integer's range saturate (0x7fffffff) or wrap (16 bits),
  where x86 stores the integer indefinite (0x80000000, 0x8000): 2,776 cases. A program that converts
  an overflowing value, or a NaN, to an integer with x87 gets a different number than on Windows.
- FYL2X(1) is not 0, FXTRACT is wrong for some denormals, and at precision control 64 FSQRT is 1 ulp
  off in 31 cases.

SSE arithmetic is identical in both modes. With `FEX_X87REDUCEDPRECISION=0` the differences above go
away. The ones that stay in both modes (C2 handling for operands of 2^63 and more, FPREM in one step,
F2XM1 and FYL2XP1 of tiny arguments, the hardware's 66-bit pi, and the sign of the default NaN in the
CRT) are FEX's or Wine's in either mode, and not changed by this setting. The mode stays on by default,
as FEX's own Steam tool ships it, with `=0` as the setting for a game whose numbers come out wrong.

## mtld3d lacked three fixed-function texture operations, and Pathologic refused to start (fixed, #120)

Pathologic Classic HD (384110, D3D9, 32-bit) quit at start with "Device doesn't support texture
operations. Code: 0xFEFFFF" in its `engine.log`. 0xFEFFFF is mtld3d's `TextureOpCaps`: every
`D3DTOP_*` but `D3DTOP_PREMODULATE` (17), `D3DTOP_MULTIPLYADD` (25) and `D3DTOP_LERP` (26), which its
fixed-function pixel emitter had no arm for. mtld3d reported them missing, correctly; the game
requires them. Windows' D3D9 drivers report all 26.

mtld3d patch 0004 (0008 in the test build) implements the three and advertises them (`TextureOpCaps` 0x3FFFFFF):

- `D3DTOP_MULTIPLYADD` is `saturate(arg1 * arg2 + arg0)` and `D3DTOP_LERP` is `arg0 * arg1 + (1 -
  arg0) * arg2` per channel, as in wined3d and DXVK. Their third argument, `D3DTSS_COLORARG0` /
  `D3DTSS_ALPHAARG0` (default `D3DTA_CURRENT`), takes the same modifiers and unbound-texture rule
  as the other two. It joins the pixel-shader key only under these two operations, so every other
  key keeps its hash (no schema change; how a cache from before the patch is handled is below).
- `D3DTOP_PREMODULATE` gives its first argument, and the next stage's `D3DTA_CURRENT` reads it
  multiplied by that stage's texture, colour and alpha each by their own operation. On the last
  stage, or before a stage without a texture, it is its first argument alone.

`tests/win/d3d9-texop.c` draws a quad per case into a 64×64 render target and reads its centre
back. The MODULATE, MULTIPLYADD and LERP colour rows are Wine's `texop_test` (d3d9 `visual.c`),
whose values come from Windows; the alpha, complemented-arg-0 and PREMODULATE rows follow the
operations' definitions. On the mac-mini, through `scripts/program-run` in the GUI session, 2026-12-14:

| Case | test-0.4.2 runtime (mtld3d 0.15.5 + 0001–0007) | the same with this patch |
|---|---|---|
| `TextureOpCaps` | 0xFEFFFF | 0x3FFFFFF |
| MULTIPLYADD, Wine row | 0x00ff00 (arg 1), FAIL | 0xff3300 |
| LERP, Wine row | 0x00ff00, FAIL | 0x003333 |
| MULTIPLYADD / LERP alpha | 0x99 / 0xdd, FAIL | 0xda / 0xa7 |
| LERP, complemented arg 0 | 0x00ff00, FAIL | 0x33ff00 |
| PREMODULATE colour and alpha / colour only | 0x55ff0000 both, FAIL | 0x2b400000 / 0x55400000 |
| PREMODULATE last, and before an untextured stage | 0x55ff0000 | 0x55ff0000 |

mtld3d's host unit tests (2,253) and clippy pass. The new tests check each operation's expression,
arg 0's modifiers and texture rule, premodulation per channel, the unread-local sweep, that every
advertised operation renders differently from `D3DTOP_SELECTARG1`, that the key builder keys arg 0
only where it is read, and that the emitted Metal compiles.

**A warm shader cache from before the patch** (review question, 2026-12-22). A PREMODULATE stage's
key does keep its hash, so the on-disk cache of a build without the patch holds, under the same key,
the MSL of the old SELECTARG1 fallback. It is not served: every cache record carries
`SHADER_EMITTER_VERSION`, a hash `windows/core/build.rs` takes of the emitter's sources (everything
under `src/dxso/`, `ff.rs` among it, `dxso.rs`, `vs_draw.rs`, `ps_draw.rs`, and the unix side's
`mtl.rs` and `shader_create.rs`), and when the cache is read a fixed-function record from another
emitter is dropped ("discarded stale MSL without retained DXSO"; programmable records are translated
again from the DXSO they keep). The patch changes `src/dxso/ff.rs`, so the fingerprint changes. On
the mini, through a copy of the test-0.4.2 runtime with mtld3d built from the pinned revision and
0001–0003, then 0001–0004: the build without the patch, cold, 7 failures, and its
`mtld3d_shaders.bin` kept; the patched build on that cache logs the discard and passes all ten
cases; run again on its own cache it pre-warms 10 render pipelines and passes. No schema or format
bump is needed, and one would throw away every game's programmable records and pipeline recipes as
well.

With the patch, through a copy of the test-0.4.2 runtime, Pathologic logs "Renderer: All caps are
ok", plays its intro videos, reaches the main menu and starts a new game into the theatre prologue,
which renders and animates. Portal (400) still reaches its menu.

Open: Pathologic's `engine.log` has 14 "Pixel shader error(...): E5005: Entry point "main" is not
defined" lines, for its post-processing shaders (`blur`, `dof`, `ssao`, `fxaa`, `skybloom`,
`skymask`, `depthprep`, `debug`). The game compiles its HLSL at run time; E5005 is
vkd3d-shader's HLSL compiler (Wine's d3dcompiler), not mtld3d. Those effects are probably missing.
The next step is to see which compiler the game loads and what source it hands it.

## Kerbal Space Program never left "Loading...": exceptions left x87 at single precision (fixed, #121)

Starting a new Sandbox game in Kerbal Space Program 1.12.5 (64-bit Unity 2019, Mono, D3D11 through
DXMT) on the mini stopped at "Loading..." for good, with `KSP.log` repeating `IndexOutOfRangeException`
in `MapSO.GreyFloat`, from `PQSMod_VertexHeightMap.OnVertexBuildHeight`. The first one already
came at the main menu, from `PQSCity2.Orientate`. Not every launch: of the stock launches to the
main menu, 7 of 11 had it.

**Math first, ruled out.** `tests/win/math-sweep.c` prints the exact results of ucrtbase's and
msvcrt's math functions (loaded with `GetProcAddress`) and of the SSE, SSE4.1 and x87 conversion,
rounding and transcendental instructions over about 2400 inputs per function, in all four rounding
modes; `tests/win/math-sweep-check.c` checks them on the Mac against its libm and the SDM's
semantics. The Windows reference VM was stopped, so the reference is that. Under Hadron every CRT
function and every SSE instruction agreed (to 4 ulps for transcendental functions, exactly for the
rest). The x87 differences are all FEX's, and none is in this path: FSIN and FCOS of a finite
argument of 2^63 or more give 0 with C2 clear, where the hardware leaves the operand with C2 set; FSIN,
FPATAN, F2XM1 and FYL2XP1 lose the sign of -0; FPATAN(-0, x < 0) gives +pi; F2XM1 and FYL2XP1 turn a NaN
into a number; FYL2X(0) gives -16384 and FYL2X(inf) 16384; F2XM1 and FYL2XP1 flush denormals to 0.
Unity's Mono and UnityPlayer link the MSVC runtime statically, so their `Math.Asin` and the like
run as x86 code; a probe plugin (below) compared those in the game, and they agreed too.

**What it was.** KSP's maps were whole (a probe plugin read every height map's size and data, and
200,000 random directions per body went through `GetPixelFloat` without an exception). A small
native DLL called from the plugin each frame reported the main thread's x87 control word: on every
launch that failed it had gone from 0x27f to 0 during loading, on every launch that passed it stayed
0x27f (12 launches). With it at 0, `Math.Sqrt(1.7)` gave `0x3ff4dc87e0000000` instead of
`0x3ff4dc87d61451da`: Unity's Mono computes `Math.Sqrt` with FSQRT, and a control word of 0 sets the
x87 precision to 24 bits (and unmasks every x87 exception). In one launch the change came 100 ms
before the first exception. KSP's `PQS.BuildVertexMapCoords` divides by vector lengths and takes
`Math.Asin` of the quotient without clamping it; at single precision the quotient passes 1, the
longitude is NaN, and `(int)Math.Floor(NaN)` indexes the map.

The 0 comes from Wine. Under ARM64EC an x64 thread's context goes through an arm64 one, which has
no x87 control, status or tag word, and `context_arm_to_x64()` (`dlls/ntdll/unwind.h`) clears the
whole x64 context and never sets them. The context an exception handler gets is made there, and so
is the one FEX resumes from (`dispatch_emulation()`; FEX loads `FltSave.ControlWord` into its state).
`tests/win/x87-after-exception.c` takes an access violation that a vectored handler resumes, as
Mono does for a null reference: the control word comes back as 0 and FSQRT(2) as
1.4142135381698608. The 32-bit (WoW64) build keeps it. Upstream Wine has the same code.

Wine 0055 (0079 in the 0.4.2 build) sets the control word to 0x27f there, the value Windows starts a thread with and the one
`capture_context()` already gives `RtlCaptureContext()`. A program that set a different control word
and then takes an exception gets 0x27f back; that needs the emulator to carry the word, as below.
With 0055 (built from the 0.4.2 test build's Wine, `ntdll.dll` swapped into a copy of that runtime):
`x87-after-exception` passes, 64- and 32-bit; KSP reached the main menu with the control word at 0x27f
and no exception on 11 launches of 11, and a new Sandbox game reached the Space Center.

Open, for FEX (its ARM64EC module, not patched here: FEX takes no AI-written code):

- The x87 stack does not survive the round trip either. `StoreStateToPackedECContext()` packs
  `State.mm` in physical register order and loses TOP and the tag word, and
  `LoadStateFromECContext()` copies `FltSave.FloatRegisters`, which are in stack order, straight
  back into `State.mm`. `x87-after-exception stack`, with 1 and pi loaded when the fault comes, reads
  back 0 and 0 (TOP 6 becomes 0). Linux FEX rotates by TOP (`GuestFramesManagement.cpp`); the ARM64EC
  module would need to pack in stack order, as FXSAVE does. x64 code rarely faults with values on the
  x87 stack, but a thread suspended there would lose them too.
- While checking that, a test thread looping over x87 code (`fld`, `fcos`, `fmulp`... with an
  `InterlockedIncrement`) and suspended once with `SuspendThread()` never answered
  `GetThreadContext()` (60 s); not followed up, and not compared with Windows yet.

`tests/win/x87-xmm-registers.c` checks that the x87 fallbacks keep all of XMM0-15, MXCSR and the rest
of the x87 stack; it passes (64- and 32-bit), which ruled that out on the way.

**Against Windows (2026-12-22).** The sweep, run on the ghostty-win11 VM (Windows 11 build 26300,
Haswell under KVM), compared bit for bit with Hadron 0.4.2's release candidate on the mini:

- **SSE and SSE4.1:** every result is identical, with either FEX x87 setting.
- **CRT:** the only differences are the sign of NaN, where Windows returns the negative default NaN
  (`0xfff8...`) and Hadron the positive one, and a few results 1 ulp apart.
- **x87, both settings:**
  - FSIN, FCOS, FPTAN, FSINCOS and FPREM of 2^63 or more are as above;
  - FPREM does the whole reduction in one step, with C2 clear;
  - F2XM1 and FYL2XP1 give 0 for arguments below about 1e-16, and FYL2XP1(1e-10) is about 2 million
    ulps off.
- **Near multiples of pi:** the hardware's sines and tangents carry its 66-bit pi (FSIN(pi) gives
  `0x3ca1a60000000000`), and FEX's exact ones differ from them.
- **x87 with FEX_X87REDUCEDPRECISION=1, the 0.4.2 default:**
  - FSIN, FCOS, FPTAN and FPATAN are 1 to 4 ulps off in about half the cases;
  - FIST of a value out of range saturates (`0x7fffffff`) or wraps (16 bits), where Windows stores
    the integer indefinite (`0x80000000`, `0x8000`);
  - FYL2X(1) is not 0;
  - FXTRACT of some denormals is wrong.

  `x87-after-exception` then fails, because FSIN(0.5) comes back 1 ulp below Windows' result.

The Windows run corrected two tests:

- **`x87-xmm-registers`** failed on Windows. FPTAN and FSINCOS of 1e300 set C2 and push nothing,
  so the test's next pop took the value below. The test now pushes 1.0 itself when C2 is set. It
  passed under Hadron only because FEX always pushes.
- **`math-sweep-check`**, built with clang -O1, had folded its directed-rounding references to round
  to nearest. It flagged about 50,000 of Windows' own results (`floor(-tiny)` gives -1) until it got
  `#pragma STDC FENV_ACCESS ON`. What it still flags on Windows is the x87 trigonometry above, and
  a few CRT edge cases.

## Pathologic's post-processing failed to start: vkd3d-shader refused a `sampler` for a `sampler2D` parameter (fixed, #122)

Pathologic Classic HD (384110, D3D9, 32-bit) logged 14 "Pixel shader error(...): E5005: Entry point
"main" is not defined" lines in its `engine.log`, for `blur`, `dof`, `ssao`, `fxaa`, `skybloom`,
`skymask`, `depthprep` and `debug`, then "PostFX initialization failed" and "Failed to initialize
post processing effects": no depth of field, SSAO, bloom, FXAA or motion blur, though all five are
on in its settings.

The game compiles each effect at run time with d3dx9_35's `D3DXCompileShader` (ps_3_0, flags
0x8000), twice: first from a `.hlsl` file, then from a copy built into `D3D.dll`.
`WINEDEBUG=+d3dx` and `VKD3D_SHADER_DUMP_PATH` show that each first attempt passes an empty source
(`length 0`: the file isn't there, and the dump's checksum is the MD5 of nothing), and each builtin
compiles, except two:

- `debug.hlsl`'s builtin is empty too.
- `fxaa.hlsl`'s builtin, NVIDIA's FXAA 3.11 with a `main` that passes a `sampler` declared without
  a dimension to `FxaaPixelShader()`, whose parameters are `sampler2D`. vkd3d-shader found "No
  compatible 16 parameter declaration", and the game gave up on all of its post-processing.

Microsoft's own d3dx9_35 (AUG2007_d3dx9_35_x86.cab from the DirectX redistributable that Steam
installs) fails an empty source as well ("X3501: 'main': entrypoint not found"), so the 13 errors
for empty sources are the game's, and Windows logs them too. It compiles the FXAA case.
`tests/win/d3dx9-sampler-args.c` compiles small shaders of its own through `D3DXCompileShader`, by
Microsoft's DLL (copied to another name) and by Wine's, in a scratch prefix on the mac-mini
(macOS 27.2.1, test-0.4.2 runtime), 2026-12-14:

| Case | Microsoft's d3dx9_35 | Wine (vkd3d-shader) before | with patch 0056 |
|---|---|---|---|
| `sampler` to a `sampler2D` / `sampler3D` / `samplerCUBE` parameter | compiles, constant table `sampler2D` / `sampler3D` / `samplerCUBE` | no compatible declaration | as Microsoft |
| three `sampler`s to `sampler2D` parameters in one call | compiles, `sampler2D` | no compatible declaration | as Microsoft |
| element of a `sampler` array to a `sampler2D` parameter | compiles, `sampler2D` | no compatible declaration | as Microsoft |
| `sampler2D` to a `sampler` parameter; to a `sampler3D` one | X3017, cannot convert | error | error |
| one `sampler` to a `sampler2D` and a `sampler3D` parameter | X4539, sampler used inconsistently | error | error (E5026) |
| overloads for `sampler` and `sampler2D`, given a `sampler` | picks `sampler` | picks `sampler` | picks `sampler` |
| overloads for `sampler2D` and `sampler3D`, given a `sampler` | X3067, ambiguous | error | error (ambiguous) |
| empty source | X3501 | E5005 | E5005 |

Wine patch 0056 (0080 in the 0.4.2 build) changes vkd3d-shader's HLSL front end (Wine's copy in `libs/vkd3d`, which wined3d
links): a sampler without a dimension converts implicitly to one with a dimension, other than a
comparison sampler, and is passed without a cast, so the parameter refers to the sampler itself
and how it's sampled gives its dimension in the constant table, as for a direct `tex2D(s, ...)`.
Overload ranking gave every non-numeric argument the same rank, so it now ranks an argument of
the parameter's own type first; without that, the overloads for `sampler` and `sampler2D` would
have become ambiguous. A first version added a cast node, which copy propagation can't follow to a
uniform, and it crashed (`copy_propagation_transform_object_load`). Upstream vkd3d has the same
code and no test for sampler arguments, so the change matters upstream too.

With the patch (wined3d and the d3dx9 and d3dcompiler DLLs built from the 0.4.2 Wine tree, put in a
copy of the test-0.4.2 runtime that also had mtld3d's patch 0004 (#120, 0008 in the test build), which the game needs to
start), Pathologic's `engine.log` keeps the 13 lines for empty sources and adds a 14th, for
`motionblur.hlsl`'s file: the game now gets that far. It then logs "PostFX initialization ok". A new
game's theatre prologue renders with the effects on; no comparison with Windows was made of how
they look.

## Help Wanted 2's menu: a shader Metal's compiler crashes on (worked around in DXMT, #123)

Five Nights at Freddy's: Help Wanted 2 (2287520, Unreal Engine, Direct3D 11 through DXMT) showed
black for about 2.5 minutes, then a blank menu, on the mini (M4, macOS 27.2.1). In the same minute
the log had five `Failed to create PSO ... XPC_ERROR_CONNECTION_INTERRUPTED`, and
MTLCompilerService left crash reports: SIGSEGV in `llvm::PHINode::removeIncomingValue`, called
from an unnamed pass in the GPU compiler's libLLVM while AGXCompilerCore compiled a fragment
program. That pass's strings are `llvm.agx2.tpp.visibility.pass`, `agx.early.fragment.tests`
and `tpp.entry`: by its name, the pass that splits off the part of a fragment program that
decides visibility (discard, sample mask).

DXMT keeps what it compiles in `$(getconf DARWIN_USER_CACHE_DIR)dxmt/<exe>/shaders_<n>.db`
(SQLite; the values are the metallibs), so the game's 102 shaders came out of the cache without
running it again. Each pairing of their 48 fragment and 34 vertex functions was built as a
pipeline from a small native program. Exactly one fragment shader takes the compiler down, every
time, and with any vertex shader: the crash comes before Metal checks that the stages link. With
`MTL_SHADER_VALIDATION=1` it compiles, since validation adds bounds checks and branches.

LLVM's verifier accepts the shader. A small tool built against DXMT's LLVM 15 and its metallib
writer turns a metallib into IR and back. With it the shader was cut down: by folding branches
and zeroing instructions, keeping each change that still crashed the compiler, then by hand. All
of these are needed:

- a branch whose arm calls `air.discard_fragment` and then falls through, and a phi after it
  that takes one value from that arm;
- that phi written to the `[[sample_mask]]` output (into colour it compiles);
- after it, a branch doing two device loads at addresses taken from a `flat` integer input (one
  load, or an index from a constant buffer, compiles).

DXMT's bounds-checked loads (`select` of the pointer and null) are not needed.

The same shape in plain MSL, compiled by Metal at run time, crashes the compiler the same way:
`tests/mac/metal-discard-sample-mask.m`. So does Apple's own front end's lowering of it, which is
the reduced IR: discard in an arm, then a phi. Neither the pipeline descriptor (one colour
attachment and no depth, or eight and depth-stencil) nor the compile options (safe math,
optimise for size) change this. A fresh agent was given the IR, the MSL and the crash report, not
this conclusion, and found nothing out of contract in any of them. It is a bug in Apple's
compiler. Nothing has been filed.

Fix: a pass at the end of airconv's pipeline (`DiscardPhiToSelectPass`, DXMT patch 0004)
rewrites a two-way phi as a select on the branch condition when an arm of the branch only
discards. The arms hold nothing else, so the program means the same. In the menu shader the mask
becomes `select i1 %74, i32 0, i32 15`. It changes 2 of the game's 102 shaders. All 48 fragment
shaders now compile, against 47 before, and so do the select and no-mask controls in the test.
The DXMT shader cache's version gains a Hadron revision (`AIRCONV_VERSION * 100 + 1`), so a cache
holding the crashing shader is not read back.

In the game the menu draws. The test ran on the mini, from Steam in flat mode, on a copy of the
combined test runtime test-0.4.2-ca8b849 with only `winemetal.so` replaced. That library was built
from the main checkout's DXMT objects plus the two changed airconv files, and `lsof` showed the
game loading it. The DXMT shader cache was empty. The EULA showed about a minute after Play, and
the menu, fully drawn, 15 seconds after accepting it, against 2.5 minutes of black and then an
empty menu before. The session log had no `Failed to create PSO`, and MTLCompilerService left no
crash report.

Open: in the menu shader every path discards. Both arms of the branch call
`air.discard_fragment`, one writing mask 0 and the other 15. That is valid, but check it against
the game's DXBC to make sure DXMT translated the two `discard`s' conditions correctly. The DXBC
wasn't found: of the 20,144 `DXBC` headers in the game's pak, none hashes to any of the 102
shaders in DXMT's cache, so the game's shader library is probably stored compressed.

## SpaceEngine's first start grew to 22 GB: Zink's shader queue kept the NIR of every waiting shader (fixed, #124)

SpaceEngine (OpenGL, so Zink on KosmicKrisp) builds a cache of its shader programs the first time
it starts, or after the driver's version string changes: 1,823 programs, compiled and linked on
eight worker threads, each with its own context sharing objects with the main one. On the mac-mini
(M4, 16 GB), with the test build 0.4.2-15f8f31, that start grew by about 2 GB every 16 seconds,
to 22 GB with 1.4 GB of swap and memory pressure 2; the next start, which loads the programs from the game's own cache with
`glProgramBinary`, stays at 7.8 to 8.5 GB.

**Where the memory was.** `footprint` put all of the growth in `Malloc Small`: native `malloc`, not
Metal (`IOAccelerator` stayed at 37 MB until the menu), not the emulated game's heap (`Untagged`,
flat at 127 MB). Mesa's disk cache was not it: with `MESA_SHADER_CACHE_DISABLE=true` the growth was
the same. With `MallocStackLogging=lite` (a test copy of `scripts/play` passed it on) and Mesa built
with symbols, `heap` and `malloc_history` at 5.9 GB, 273 programs in: 5.3 GB of live allocations,
2% fragmentation, 3.8 GB of it NIR (`gc_alloc_size`) and 1.35 GB more NIR blocks (`rzalloc`), made
by `st_link_shader`. That is the linked program's NIR, which the state tracker hands to Zink's
`zink_create_gfx_shader_state()`. Zink queues the shader on `cache_get_thread` for
`zink_shader_init()` and frees the NIR when that job has run. `sample` showed the queue's four
threads busy in `zink_shader_init()` (NIR optimization) and the game's eight `glthread` threads
busy linking: eight threads made shaders, four finished them, and the queue, created with
`UTIL_QUEUE_INIT_RESIZE_IF_FULL`, kept every waiting shader's NIR, 10 to 20 MB each for these
shaders.

At the menu after a normal start (`PreloadShaders 2`, 345 programs) the queue had drained, but the
memory stayed with the process: 1.1 GB live, 1.8 GB free and 62% fragmented in malloc's small
regions, which macOS's allocator does not give back.

**Fix (Mesa 0100 in the 0.4.2 queue; 0080 on its own branch).** Zink counts the shaders queued for or running `zink_shader_init()`; once there
are as many as the queue has threads, the thread creating the next shader initializes it itself,
as `ZINK_DEBUG=nobgc` does for all of them. The waiting NIR is then bounded by the queue's thread
count, and the work spreads over the application's threads as well.

SpaceEngine, from a fresh prefix cache and Mesa cache, Mesa main (debugoptimized, no assertions)
with and without 0080, through `steam-run` and `scripts/play` with a 12 GB watchdog limit:

| Start | Without 0080 | With 0080 |
|---|---|---|
| All 1,823 programs (`PreloadShaders 1`, as a first start) | stopped by the watchdog at 12.4 GB after 585 programs | all compiled after 227 s, 12.1 GB peak at the menu, no swap growth |
| Footprint after about 580 programs | 12.4 GB (585) | 3.6 GB (576) |
| Normal start (`PreloadShaders 2`, 345 programs) | menu after 42 s, 9.2 GB peak, 3.4 GB of malloc | menu after 37 s, 7.2 GB peak, 1.5 GB of malloc |

The menu itself takes 3.9 GB of Metal memory and 1.5 GB of the game's heap.

**What is left.** At the menu after compiling all 1,823 programs with 0080, 5.7 GB is live malloc,
7% fragmented: 2.9 GB is the unlinked NIR that the GLSL compiler keeps for each shader object
(`_mesa_glsl_compile_shader` stores `gl_shader::nir` until the shader is deleted, and SpaceEngine
keeps its shaders), 0.9 GB the state tracker's two serialized copies of each program's NIR, 0.8 GB
Zink's serialized NIR per shader (a `struct blob` that keeps its spare capacity), 0.33 GB the
shader sources. Keeping the unlinked NIR serialized until a link needs it would save about 2 GB
here; it touches the GLSL linker, which reads `shader_list[i]->nir` in many places and can run on
several contexts at once for one shader, so it is a change of its own.

`tests/win/gl-link-threads.c` links programs as SpaceEngine does: eight threads with shared
contexts, large distinct fragment shaders, the programs kept. It shows the unlinked NIR above: 320
programs of 2,000 statements took the process to 5.1 GB with their shaders kept and 1.4 GB with them
deleted after linking. It does not reproduce the queue's backlog: with or without 0080 the
numbers are the same (1,428 and 1,450 MB), and its shaders are linked about as fast (12 a second
over eight threads) as the queue initializes them. SpaceEngine's shaders cost the queue more,
and only the game showed the difference.

The conformance suites on the mini, Mesa main with and without 0080, give the same results:
OpenGL ES 3.1 35,078 pass, OpenGL ES 3 42,494 pass and 5 warnings, both as in `gles31-r13` and
`gles3-r13`, and OpenGL 4.6 15,303 pass, 2 fail and 1 warning, the same tests in both builds
and the same as the full run on Mesa main in docs/conformance.md: the known
`limits.max_fragment_input_components` and `direct_state_access.buffers_errors`, a test that
predates Mesa's `GL_MESA_map_buffer_client_pointer`.

## A Vulkan CTS list restarted the GPU 840 times and the mini panicked; the GPU tripwire (#126)

On 2026-12-14 the conformance run of the 0.4.2 test build (`test-0.4.2-ecf1e1a`: Mesa `ce503fb`
with 0001-0100) reached `vk-default-memory-model` at 18:59 on the mini (M4, macOS 27.2.1), with
five test processes. The Mac stopped answering and rebooted at 19:13. The panic string:
`userspace watchdog timeout: no successful checkins from WindowServer (1 induced crashes) in 120
seconds`. What the kernel log showed, read the next day (it is gone from the log store now; WLAN
messages roll it over in about a day):

- **Hardware GPU restarts, not Metal's soft time limit.** 840 `IOGPUScheduler::hardware_error_interrupt
  ... GPURestartBegin type=1` and 38 `(AGXG16G) AGX: Channel error 14`. The first restart was at
  18:59:52.996, 24 s into the list; per minute 20, 246, 229, 118, then 35 to 70. None of the
  `MTL4CommandQueueErrorTimeout` aborts that open item 2 of [conformance.md](conformance.md) is
  about.
- **The kernel's own defence works per process.** `Deny submissions/ignore app[deqp-vk] with 2
  GPURestarts` (25 times): after two restarts a process may submit no more. deqp-runner starts a
  new test process after every crash (130 crashes and timeouts), which starts with a clean
  record, so the restarts went on for 13 minutes.
- **WindowServer lost its work at every restart.** It has `Immunity` and is never denied, but its
  command buffers kept failing (194 `Caused GPU Hang Error (00000003:kIOGPUCommandBufferCallbackErrorHang)`,
  264 innocent victim, 34 page faults) until it missed the watchdog's checkins for 120 s. Its
  first `Caused GPU Hang` came 13 ms after the first restart.
- **Most failures in the list were collateral.** A restart aborts every process's work: u32 and f32
  tests lost their devices too. From 12:00 to 18:59 the same driver and OS ran many other lists,
  `image-atomic-operations` with its 64-bit image locks among them, without a restart.
- **The driver's own reason is missing.** `vk_device_set_lost` logs its reason only in a Mesa
  built with `-Ddebug=true` (`MESA_VK_LOG`) or with an instance's debug logging on, and Hadron's
  KosmicKrisp is a release build, so a 64-bit atomic that gave up on its lock (0071) cannot be
  told from a Metal error. `MESA_DEBUG=silent`, which that run passed and which deqp-runner sets
  for every test anyway, does not change this: it only quiets `mesa_log_if_debug`. Telling the two
  apart takes a debug build of the driver.

The cause is not established. The list last passed on 2026-11-24, before both the mini's update to
27.2.1 (2026-12-04) and Mesa's move to `ce503fb` with its barrier rework (`2768560fc3f`), which
changes exactly the barrier-per-dispatch pattern the 0071 notes found the old lock sensitive to.
One mechanism in the driver is certain and is fixed separately (branch `kk-atomic64-abandon`): the
lock's spin limit bounds a lane, not a dispatch, so once the lock is stuck, every other lane of
the dispatch and every dispatch queued after it spins to the limit too.

The spin limit itself should come down, once Mesa 0101 (0080 on its own branch) is in. 2^25 tries took about 8 s on the
memory model tests (0071), 15 ms per 2^16. With 0101 a stuck lock costs about one limit period
per device instead of one per dispatch, so the limit is what one dispatch can cost, and it should
stay well under a second. 0071 raised it from 2^22 (about 1 s) because, with six test processes
on the GPU, a lane holding the lock was paused for longer than that and others gave up on a lock
that was not stuck. Those pauses come from processes sharing the GPU; the memory model list now
runs with one. Proposed: 2^20, about 250 ms, four times under a second and 32 times under today.
A holder paused longer than that loses the device (a game sharing the GPU with another heavy
one could see it), which is better than a GPU restart. Not changed yet: it wants a GPU test (one
64-bit read-modify-write compute test, one job, under the tripwire), with the user's OK.

What protects the Mac does not depend on the cause. Killing a test process does not free a GPU
queue that is already hung (the exiting deqp-vk processes sat in kernel waits); what took the Mac
down was 13 minutes of new submissions from new processes, and WindowServer survived the first ten.
So `scripts/gpu-tripwire` stops a job at the first sign:

- **Before a job starts** (`gpu-tripwire check`) it refuses if the tripwire has tripped or the
  log has a GPU restart or hang from the last 10 minutes.
- **While it runs** (`gpu-tripwire guard`) it follows `log stream` with the predicate below. At
  the first match it leaves a marker in `~/Library/Application Support/Hadron`, kills the job's
  process group (`scripts/cts.sh` runs deqp-runner and its test processes in one of their own,
  `set -m`) or ends a game's Wine session (`scripts/play`, `HADRON_GPU_TRIPWIRE=1`), and exits.
  It also reads the stored log from 2 s before it started, for a restart before its stream was up.
  A guard whose stream ends stops its job too: the job would run unguarded.
- **The marker stays** until a person runs `scripts/gpu-tripwire clear` at a terminal, so no runner
  starts anything on the GPU before someone has read why. Agents never clear it.

```
(process == "kernel" AND (eventMessage CONTAINS "GPURestartBegin" OR eventMessage CONTAINS
 "Deny submissions" OR eventMessage CONTAINS "AGX: Channel error"))
OR (process != "log" AND eventMessage CONTAINS "Caused GPU Hang")
```

The second half is for Metal's message in whatever process lost its work. `log` logs its own
arguments, words of the predicate included, so its lines are left out; without that, one guard's
`log show` would trip another.

`scripts/cts.sh` also leaves out the lists of `scripts/cts-skip.txt` (`vk-default/memory-model.txt`
until its cause is fixed; `--include-skipped` runs one, for that test), runs the memory model list
with one job (the only way it ever passed).
The probe scripts the run used (`~/hadron-probes/cts/*.sh` on the mini) are not in the repository
and have none of this.

Tests, without the GPU: `tests/mac/test-gpu-tripwire.sh` plays the panic's own log lines through a
fake `log` and checks that the guarded process group is killed and others are not, that the next
`check` refuses, that a guard will not take its own process group, and that log's own lines do
not count; 32 checks pass. `scripts/cts.sh vk-full` on a fake runner and a fake `log`: the
memory model list is skipped, the list that sees a restart is killed within a second, the runner
exits 75 and the lists after it do not run. On the mini with the real `/usr/bin/log`: `check`
takes 1.7 s; a guard on a `sleep 8` ends 0 with it and leaves no `log stream` behind; a `logger`
line containing `Caused GPU Hang` (a log message, nothing on the GPU) tripped a guard in under a
second, killed its `sleep 60` group, and the next `check` refused, from the marker and, without
it, from the stored log. The kernel half of the predicate has not matched a real restart: that
needs one.

## A program's first run in a new prefix got Wine's d3d9, on wined3d (fixed, #127)

`scripts/play` started with a `WINEPREFIX` that did not exist yet ran the program's first
Direct3D 9 on Wine's own d3d9, over wined3d, and every later run on mtld3d. mtld3d's `d3d9.dll` is
a native DLL that `play` copies into the prefix's `system32` and `syswow64` on every launch, but
only when `syswow64` exists. With no prefix there was nothing to copy into: Wine made the prefix
when the program started, after that step, and with the `d3d9=n,b` override it found only its own
builtin. The same check skipped DXVK's DXGI (`dxgi_dxvk.dll`), so that run would also have used
Wine's d3d12 in place of vkd3d-proton. DXMT (d3d11, d3d10core, dxgi) was right from the first run:
its DLLs are builtins in the runtime, which Wine's prefix creation copies like its own, and
`winemetal.dll` with them.

Steam games and Hadron.app's programs were not affected: `scripts/steam-run` makes a prefix itself
(`wineboot --init`, then `scripts/mtld3d-prefix enable`) before it runs `play`, as Proton's
`setup_prefix` makes and fills a prefix before the game starts. Only `play` run by hand or by a
test with a new prefix was. Now `play` makes a missing prefix the same way first (`wineboot
--init`, with mshtml off, and `wineserver -w`), under a lock in the prefix so that two first
launches make it once, and puts the DLLs in afterwards.

`tests/win/d3d-modules.c` loads `d3d9.dll`, `d3d11.dll`, `d3d10core.dll` and `dxgi.dll` and says,
for each, whether it is a Wine builtin, and whether `mtld3d.dll`, `winemetal.dll` and `wined3d.dll`
came with them; no device, no window. `tests/mac/test-prefix-first-run.sh` runs it, 64- and 32-bit,
in new prefixes: first run, second run, and two first runs at once. On the mini, with the
0.4.2 test runtime (`test-0.4.2-np-race`): its own `play` failed the four first runs (`d3d9.dll`
builtin, `wined3d.dll` loaded, no `mtld3d.dll`) and passed the second runs; the same runtime with
this change, and this branch's scripts on that runtime's `dist`, passed all six. A first launch
through `steam-run` (`HADRON_PROGRAM=1`, a new compat folder) had mtld3d before and after.

## FEX's disk cache mixed code built with and without hardware TSO (fixed, #128, issue #270)

With `HADRON_HARDWARE_TSO=1` a thread runs in Apple silicon's x86 memory ordering mode, and FEX
then translates x86 loads and stores without the ordering it otherwise emulates
(`TSOHandlerConfig` calls `SetHardwareTSOSupport(true)` once the Mach call succeeds). FEX's disk
cache does not know this. `DiskCache::Init` computes the cache's key in the Context's constructor,
from the host features and the serialized configuration, before the TSO handler is made, so both
modes read and write the same `RWCacheDB_*` file in the prefix's
`AppData/Local/fex-emu/DiskCache`. Reported in issue #270 with the code paths, at FEX's pin and
on FEX main of 2026-12-13.

That has two effects. A run with hardware TSO loads blocks a software run built, with their
ordered accesses, and loses the speed: White Knuckle ran at about 30 fps so in the report, at 80
with the cache off. And a run without hardware TSO loads blocks built for it, and runs x86 code
with no ordering at all. `tests/win/mp-litmus.c` shows that one: a writer thread stores
`data = i` then `flag = i`, a reader loads `flag` then `data`, and x86 never lets the reader see
`data < flag`.
Mac mini M4, macOS 27.2.1, a copy of the `test-0.4.2` runtime, x86-64 build, one fresh prefix:

| Run, in order | Reorderings |
|---|---|
| `HADRON_HARDWARE_TSO=1`, empty cache | 0 of 10.3 M reads |
| software TSO, the cache the run above wrote | **9.56 M of 36.8 M** |
| `HADRON_HARDWARE_TSO=1` again | 0 of 10.1 M |
| cache deleted; software TSO, twice | 0 of 19.3 M, 0 of 14.7 M |
| `HADRON_HARDWARE_TSO=1` on that software cache | 0 of 17.6 M |
| `FEX_DISKCACHE=0`, software and hardware TSO | 0 of 22.3 M, 0 of 10.3 M |

`scripts/play` now gives hardware TSO a cache of its own: with `HADRON_HARDWARE_TSO=1` it sets
FEX's `DISKCACHEPATH` to `C:\users\<USER>\AppData\Local\fex-emu\DiskCache-HardwareTSO\`, next to
FEX's own `DiskCache`, which keeps its software-TSO code. It cannot be a folder inside
`DiskCache`: `PruneStaleEntries` deletes every folder there that is not the current machine
hash. Wine names the profile after `USER` (`set_home_dir`, then wineboot's shell folders), which
is `steamuser` for every launch through `steam-run`. A `FEX_DISKCACHEPATH` the user sets is kept.
The FEX side, putting the TSO mode into the key (`ProcessFeaturesHash` has spare bits), is FEX's to
fix; it was not changed here.

With the change, alternating the two modes three times on a fresh prefix, x86-64 and i386: 0
reorderings in all 12 runs, and each mode's files are in its own folder. A run with
`USER=steamuser` writes under `users/steamuser`.

A prefix that ran with `HADRON_HARDWARE_TSO=1` under 0.4.1 has unordered blocks in its `DiskCache`,
and nothing records whether a prefix ever did. They are not loaded under 0.4.2, and no change to
`scripts/play` is needed for them. FEX's bucket is a hash of `FormatVersion`, Hadron's
`DownstreamVersion` (FEX 0012) and the host's features, and 0.4.2's FEX 0013 moves
`DownstreamVersion` from 1 to 2. The first 0.4.2 start in a prefix therefore misses 0.4.1's bucket,
and `PruneStaleEntries` deletes it. Checked on the mini, CPU only, with a copy of the
0.4.1-dev.622a5fb runtime (FEX 0013 in). Portal 2's 0.4.1 bucket `07df7f352ecb2d51` (70 MB) was the
only one in a scratch prefix's `DiskCache`. After one run of the i386 `cmd.exe` it was gone and
`fa9bcd60a8ad83d8` was there. The bucket names in the mini's prefixes agree: `07df…` until Dec 13,
`fa9b…` from the 0.4.2 builds on. Everyone pays that rebuild once with 0.4.2 anyway, so #128 adds
none. On that x86 workload (`cmd /c dir /s C:\windows`, i386) it did not show: 3.74 to 3.76 s
cold against 3.72 to 3.82 s warm. A game runs far more x86 code before its menu, and its first
start pays more; that was not measured here, because the mini's GPU was off limits. If FEX 0013
is ever dropped or reordered, `DownstreamVersion` must still go up past 0.4.1's 1, or 0.4.1's
caches come back. Deleting `drive_c/users/*/AppData/Local/fex-emu/DiskCache` by hand stays safe:
it holds only translated code.

Findings #11 made hardware TSO opt-in after Portal became "unplayably slow" with it, put down to
TSO applying to native code such as the graphics drivers. That was measured the evening the disk
cache was turned on (fc52eb2, 2522ab3, dd44555), so those runs likely loaded software-TSO blocks;
the native-code explanation was not measured. It needs a new measurement now that the caches are
apart.

## Code a JIT rewrote in place ran stale on 16K pages (fixed by 4K pages, #129, issue #278)

LuaJIT 1.1.4 in S.T.A.L.K.E.R.: Call of Pripyat (the renderer's shader scripts) reuses the address
of a collected function's machine code for the next one, and on Hadron 0.4.1 the new function ran
the old one's translation: `x - y` returned `x + y` (issue #278). FEX's default SMC detection
(`mtrack`) write-protects a 4K page once it has translated code from it, and invalidates that page
when a write faults (`InvalidationTracker::HandleRWXAccessViolation`). With 16K host pages Wine
cannot protect one 4K page of a host page apart from the others: `get_host_page_vprot` gives the
host page the union of its four pages' protections, so while any of them is still writable, a
write to the protected one goes through without a fault, and FEX never hears of it.
`FlushInstructionCache` (the reporter's experiment) and `FEX_SMCCHECKS=full` hide it.

`tests/win/smc-rewrite.c` rewrites `add` into `sub` in place in several ways. Mac mini M4, macOS
27.2.1, one scratch prefix per runtime, through `scripts/play` with `HADRON_PROGRAM=1`:

| Case | 0.4.1 (16K host pages) | `test-0.4.2` (4K) |
|---|---|---|
| RWX memory, rewritten in place | **24, stale** | 16 |
| the same, then `FlushInstructionCache` | 16 | 16 |
| a neighbouring 4K page written first | **stale** | 16 |
| code at the end of a 4K page | **stale** | 16 |
| `HEAP_CREATE_ENABLE_EXECUTE` heap, freed and allocated again | **stale** | 16 |
| freed and allocated again; decommitted and committed again; RW/RX through `VirtualProtect` | 16 | 16 |
| code has run in all four 4K pages of the 16K page first | 16 | 16 |

Three runs of each, the same every time; 0.4.1 with `FEX_SMCCHECKS=full` passes every case. The
last case is the control: once every 4K page of the host page is protected, the union is read-only,
the write faults and FEX invalidates. A whole-region `VirtualProtect`, a free or a decommit reach
FEX through Wine's notifications on either runtime.

Hadron's Wine has run with 4K pages since 11.23 (#81), which is in 0.4.2: there each 4K page has
its own protection and every case passes. Builds without the cross-architecture entitlement
(`--dev`, findings #81) still run with 16K pages and still have this. Making FEX protect whole host
pages would be FEX's change.

## KosmicKrisp's fragment shader keys left out alpha to coverage (fixed, #130)

The 0.4.2 conformance run on the mini failed
`dEQP-GLES31.functional.texture.multisample.samples_3.sample_mask_only` and `samples_4.sample_mask_only`
on Zink, after the run of 2026-12-14 had passed them. Rerun alone, ten times each, the release
candidate's driver failed both every time and `test-0.4.2-np-race`'s passed every time; Zink from
either build with the other's KosmicKrisp put the failure on KosmicKrisp. A KosmicKrisp built
from the same tree with one line of #264 undone passed, and so did an unchanged build of the same
tree, a control, passed too, which pointed at state rather than code. With the release candidate's own
driver, `MESA_SHADER_CACHE_DISABLE=true` or an empty `MESA_SHADER_CACHE_DIR` made both pass: the
cache in `~/.cache/mesa_shader_cache` held what failed. A new build has a new cache set (#102), which is why
the fresh builds passed.

`kk_lower_fs` lowers alpha to coverage and alpha to one into the fragment shader
(`msl_nir_lower_multisample_alpha`), but `kk_populate_fs_key` hashed neither, so a pipeline with
alpha to coverage and one without, the same shaders otherwise, got one cache key. From an empty cache, `samples_4.sample_mask_only`, then
`sample_mask_and_alpha_to_coverage`, then `sample_mask_only` again, one process each, gives pass,
pass, fail, twice in a row; with both flags in the key (Mesa 0102) it gives pass four times out of
four. Which of the two tests filled the cache first decided the result, which is why it looked
intermittent. By the code, one process has the same problem through the device's memory cache,
and so does an application's own `VkPipelineCache`; only the disk cache case was run.

The fix is upstream KosmicKrisp code; 0087 fixed the same kind of gap for vertex shaders.

## The 0.4.2 candidate's Vulkan run restarted the GPU in the sparse list: one sparse read test (open, #131)

`scripts/cts.sh vk-full --name rc042-vk-0102` on the mini (M4, macOS 27.2.1; rc-0.4.2 at 098762a,
five jobs, memory model list skipped) ran from 20:36 to 22:23 on 2026-12-22. About two minutes
into `vk-default-sparse-resources` the kernel logged `GPURestartBegin stampIdx=25 type=1`, the
tripwire stopped the run, and the lists after it did not run. The tripwire is left tripped.

Before the restart, 300 `sparse_resources.image_sparse_memory_aliasing` tests (`2d`, `2d_array`,
`cube`, `cube_array`; 8, 16 and 32-bit formats) had failed, each with only "Failed". All 300 passed in
`040-vk-full` (M2 Pro, 2026-11-24). The five tests begun last were finished or NotSupported in
their logs, so the log does not name the test that restarted the GPU. Not known yet: whether
`test-0.4.2-np-race` or 0.4.1 fail the same tests on the M4 (that is, a regression or a difference
between the M2 Pro and the M4), and which test hung the GPU. Games get sparse:
`scripts/play` sets `MESA_KK_EXPERIMENTAL=dgc,xfb,sparse`. Results are in
`build/cts-results/rc042-vk-0102` of the mini's rc042 checkout; the earlier lists of the run are there too.

The 83 lists before the sparse list finished: 535,133 pass, 140 fail, 6 crash, 6 warnings. Against
`040-vk-full`, 29 tests fail that passed there: 18 `pipeline.monolithic.extended_dynamic_state`
(`depth_clip_enable_true_to_false_*`, `depth_bounds_test_enable`), `dynamic_state.monolithic.ds_state.depth_bounds_1`
(no result in 040), and 10 `renderpasses.dynamic_rendering` (`local_read.*` and
`attachment_allocation.roll.86`/`.99`). The first 19 and the 6 `local_read` failures are
shader key gaps, fixed by reading as Mesa 0103 (#132); the 4 `roll` failures are not explained
yet.

**Read the next day (2026-12-22/23).** The aliasing failures are a regression from the move to
Mesa main, fixed as Mesa 0104 (#133); the `roll` failures are cache collisions, fixed by 0103
(#132). The tripwire was cleared once, with the user's OK, for the runs below.

What restarted the GPU is narrower now, not known. The restart left a report,
`/Library/Logs/DiagnosticReports/gpuEvent-deqp-vk-2026-12-22-222336.ips`: `restart_reason_desc`
"BIF0 page fault", a read (`is_read`), `guilty_dm` 3, in `deqp-vk` process 11642, one of the five
test processes that deqp-runner started together at 22:21:34; Metal logged `IOGPUMetalError` in the
same process 2 ms after the restart. A GPU page fault, then: the GPU read an address with nothing
mapped there, not a hang. All five processes were in `sparse_resources.shader_intrinsics` when it
happened (`2d_sparse_read.r64*`, `2d_sparse_read.r8*`, `2d_array_sparse_fetch.rg8ui.*`, `3d_sparse_fetch`;
the logs are written in 4 KB blocks, so the last few tests of each are missing from them). The
kernel's `IOGPUCommandDescriptor::prepare ... preparedBytes != requiredBytes` faults that came
just before it are not a sign: the same message comes thousands of times in runs without a restart,
2,000 a minute in other lists of this run and 988 in the aliasing runs below.

The aliasing tests themselves are not it: they ran 1,696 at a time, one process, on three drivers
below, without a restart. `shader_intrinsics` ran earlier in December, after the move, in #112's
115,921 sparse and robustness cases (0096) and in #113's check of 0097; neither entry names the Mac,
but test runs had moved to the mini by then, and neither saw what a restart leaves (failures in every
process at once). So the fault is either new since 0097 or comes only sometimes, with five processes
on the GPU: a race until shown otherwise.

**The test that faults, found on 2026-12-23.** The one `shader_intrinsics` test that failed in the run
before the restart was `2d_sparse_read.r16i.11_37_1_nontemporal` ("Residency comparison failed for
plane=0 mipmap=0"); it passed in `040-vk-full`. Run alone (one test, one process, the candidate's
driver with 0104, `--jobs 1`) it failed the same way, and as its process ended, at 00:25:24, the kernel
restarted the GPU: the same report as the first time (`gpuEvent-deqp-vk-2026-12-23-002524.ips`: "BIF0
page fault", a read, `guilty_dm` 3). The tripwire stopped the job within a second and is left
tripped; the mini was fine (one restart, nothing else lost). So the fault needs no other test process:
one 11x37 16-bit image read through `imageSparseRead` faulted in a process of its own.

What is known about it: an 11x37 image of a 16-bit format lies whole in the mip tail, which the test
binds whole (it leaves every other level unbound only before the tail, so at this size none), and it
reads residency and texels from a compute shader. A writable sparse image's residency is read through a read-only twin texture (0026), whose
tail is mapped separately (`kk_queue_map_tail_page`, mapping only as many of the twin's tail pages as
`kk_sparse_tail_pages` counts) and whose views 0097 made arrays. A read past what is mapped in a
twin's tail, or of a twin view whose layout does not match its texture, would be a GPU page fault
where an unbound tile of the texture itself reads zero. Not tried: the same test without
`_nontemporal`, other formats at 11x37, and the 0.4.1 driver on the M4 (whether it is a regression
from 0097 or the move, or the M4), each of which needs the GPU again.

**Read on 2026-12-23, without the GPU.** The cause is narrowed to three candidates. Telling them
apart needs the GPU. The lead above, a twin tail mapped short, is ruled out.

*What the test does* (`vktSparseResourcesShaderIntrinsicsBase.cpp`, `...Storage.cpp`). The image
is 11x37 `R16_SINT` with 6 levels, made for storage and transfer, with sparse residency. KosmicKrisp
reports `imageMipTailFirstLod` 0, so no level gets an image bind: the only bind is one opaque bind
of the tail (`imageMipTailSize` at `imageMipTailOffset`), and every texel should read as resident.
The rule that leaves every other level unbound applies only to levels before the tail, so at this
size nothing is unbound. The test copies data into every level. Then, per level, one compute
dispatch reads the image through a one-level view with `OpImageSparseRead`, writes the value to a
texel image, and writes resident or not resident (`OpImageSparseTexelsResident`) to a residency
image. The failure says level 0 read as not resident.

`_nontemporal` changes two things only: the SPIR-V version (1.6) and the `Nontemporal` image
operand, which `nir_to_msl` does not act on. The plain `11_37_1` test never ran in either run (it
sat further down other processes' case lists). So the fault is not shown to need `_nontemporal`:
this was simply the first writable 11x37 sparse read to run.

*The solo run, read again.* deqp-runner's first try (`r1`) ended normally in 2.0 s with the
residency failure. It lost no device, so its command buffers completed. The restart came about a
second later, while the retry (`r2`) of the same test was running; `r2` was killed with an empty
log. Both reports name the same access: a read, `requestor` 174, `sideband` 73, `level` 0, at
`0x10000AC4000` and `0x100012F4000` (16 KB aligned, just above 2^40). So the same test gave a wrong
residency once and a fault once. That fits a read through a bad address that is sometimes mapped.

*Mapping, ruled out.* The sparse bind code (`kk_queue.c`), the twin's creation
(`kk_image_sparse_init`) and `kk_sparse_tail_pages` are unchanged between 0.4.1 (Mesa `b7f7684`
with its queue, applied) and the candidate (diff of `src/kosmickrisp`). On the M4,
`tools/metal-probes/sparse-twin-tail.m` (CPU only: it creates textures and views and runs nothing)
gives, for both textures, an 11x37 R16 image whole in a one-page (64 KB) tail from level 0, and so
for R8, R32, RG16 and RGBA16. RGBA32 is the exception: the writable texture's tail is two pages, the
twin's one. The bind maps page 0 of both textures to the same heap page, so no twin page is left
unmapped. Every one-level view, 2D or 2D-array, reports tier 2 and the same tail for the twin.

*What changed on this path since 0.4.1:* only 0097. The twin view the residency is read from and
the writable texture's view the value is read from are 2D-array views now, and the MSL declares
`texture2d_array<..., access::read>` with layer 0 (`nir_opt_access` makes the never-written image
`access::read`). 0096 matters only with null descriptors, and `nir_to_msl` is otherwise unchanged.
The Mac changed too: `040-vk-full` ran on the M2 Pro (macOS 27.0), this run on the M4 (27.2.1).

*What passes on the M4 in the same run:*

- `2d_sparse_fetch` and `2d_array_sparse_fetch` at 11x37 in every format, plain and nontemporal.
  These are sparse reads of read-only (tier 2) textures that lie whole in the tail, through 2D-array
  views, with sample access and no twin.
- `2d_sparse_read.r16i.512_256_1`: the twin path, with the tails from levels 2 and 3, through
  2D-array views with `access::read`.

So 2D-array views of sparse textures do work for sparse reads. Two things are unique to the
failing case:

- the twin's `access::read` sparse read of a texture whose whole chain is in its tail;
- the plain read of a tier 1 texture whose whole chain is in its tail, through a 2D-array view.

The fault's signature matches `sparse-residency-fault.m` (M2 Pro): `sparse_read` on a tier 1
11x37 texture faults whether or not the tail is mapped.

*The candidates*, each needing the GPU to decide:

1. 0097's 2D-array view of the twin, read with `access::read`.
2. The M4 or macOS 27.2.1 for the twin's read, which would fail with 0.4.1's driver too.
3. The plain read of the tier 1 texture through its 2D-array view.

*To run once the tripwire is cleared*, smallest and safest first, three times each (the fault came
on the second try). Stop everything at the first trip.

`tools/metal-probes/sparse-twin-read.m` is built on the mini as `~/hadron-probes/sparse131/sparse131`.
`probe-run.sh` there runs it under `gpu.lock` and `scripts/gpu-tripwire guard` and exits 75 on a
trip:

```
cd ~/hadron-probes/sparse131
./probe-run.sh p1 VIEW=array ACCESS=sample MAINREAD=0   # the fetch tests' shape, passes in the CTS
./probe-run.sh p2 VIEW=2d    ACCESS=read   MAINREAD=0   # 0.4.1's twin read
./probe-run.sh p3 VIEW=array ACCESS=read   MAINREAD=0   # the candidate's twin read
./probe-run.sh p4 VIEW=2d    RES=none                   # 0.4.1's plain read of the tier 1 texture
./probe-run.sh p5 VIEW=array RES=none                   # the candidate's plain read
./probe-run.sh p6 VIEW=array ACCESS=read COPY=1         # the whole candidate shape
```

Every level should print all texels resident and "error: none". Then the CTS, one test process
(`~/hadron-probes/rc042/g/ctsjob.sh NAME BUILD CASELIST 1`, fresh shader cache; `d932` is
0.4.1-dev on Mesa `b7f7684`, `rc` the candidate), with case lists of:

- `2d_sparse_read.r16i.11_37_1`, then `r16i.11_37_1_nontemporal`, on `d932` and then on `rc`;
- the other formats at 11x37 (`r32i`, `r8i`, `rg16i`, `rgba16i`, `rgba32i`, `.11_37_1`) on `rc`.

How to read them:

- p3 bad and p1 good: the fix declares the twin's handle with sample access, the shape the fetch
  tests prove at this size. The twin's usage is read-only anyway.
- p3 bad and p2 good, p1 bad too: the twin's view goes back to 2D for a shader's plain 2D image.
  The 8 free bytes of each descriptor can hold a second residency view.
- p5 bad: the same choice, for the writable texture's plain read.
- p2 bad, or `d932` failing the CTS test: the M4 itself. Then writable images need residency from a
  map the driver keeps, as buffers already do (0018).

*Can Direct3D 12 games reach it?* vkd3d-proton (dxil-spirv) turns a typed UAV `Load` with a status
operand into `OpImageSparseRead`, and an SRV `Sample` or `Load` with a status operand into sparse
sampling or a sparse fetch; `CheckAccessFullyMapped` tests that status. Reserved textures created
with `ALLOW_UNORDERED_ACCESS` are writable sparse images, so any status read of one goes through
the twin. A shader reaches the faulting shape when it reads such a texture, or a level of it, that
lies whole in the mip tail: at most about one 64 KB tile at level 0, for example 256x128 at 16 bits.
That is a narrow case. Texture-streaming feedback in games mostly reads SRV-only reserved textures,
which have no twin and match the fetch tests that pass. Not known for a game. vkd3d-proton's own
`test_sparse_default_mapping` and `test_texture_feedback_instructions_*` do read status, at sizes
not checked here.

**Sparse off for games is not a way out.** vkd3d-proton reports feature level 12_0 only with Tiled
Resources Tier 2 (`d3d12_device_determine_max_feature_level`, `libs/vkd3d/device.c`), and its tier
comes from the driver's sparse support. Without `sparse` in `MESA_KK_EXPERIMENTAL`, every Direct3D 12
game that asks for 12_0, Teardown and Subnautica 2 among them, would fail to create its device.

**The probes, run on 2026-12-23** on the mini (M4, macOS 27.2.1), after the user cleared the
tripwire, in the order above, three times each, one process, under `gpu-tripwire guard`:

| Probe | Shape | Result |
|---|---|---|
| p1 | array views, twin with sample access, no plain read | 3 pass |
| p2 | 2D views, twin with `access::read`, no plain read | 3 pass |
| p3 | array views, twin with `access::read`, no plain read | 3 pass |
| p4 | 2D views, plain read of the tier 1 texture, no residency read | 3 pass |
| p5 | array views, plain read of the tier 1 texture, no residency read | 3 pass |
| p6 | array views, twin with `access::read` and the plain read, levels filled by blit first | **GPU restart on the first run** |

p6's first run restarted the GPU at 10:59:33 ("BIF0 page fault", a read, `requestor` 174,
`sideband` 73, `level` 0, `guilty_dm` 3, at `0x10000084000`, just above 2^40 like the CTS
test's two; `gpuEvent-sparse131-2026-12-23-105933.ips`). Its command buffer failed
(`MTL4CommandQueueErrorDomain` error 1) and no dispatch wrote anything. The tripwire stopped it
within a second and is left tripped; one restart, WindowServer and the rest of the Mac were fine.
Every passing level printed all texels resident and "error: none".

So the fault needs no KosmicKrisp: a Metal 4 program of its own, the shape of the CTS test, faults.
That does not make it a Metal bug (see "Evidence" in AGENTS.md): two textures of different usage,
one of them writable and made with `allowGPUOptimizedContents`, are mapped to the same heap page,
and whether Metal allows that for textures whose layouts may differ is not settled. It does put the
cause below the driver's own code: none of #131's three candidates on its own (p2, p3, p5 pass).
What p6 has that no passing probe has:

- the blit copy into the tier 1 texture's levels (all in its tail) before the dispatches;
- the residency read of the twin and the plain read of the tier 1 texture in one dispatch (p1 to
  p3 leave out the plain read, p4 and p5 the residency read).

The aliasing tests of #133 at 11x37 (1,696 runs without a restart) blit into such a texture and
write it from a shader, but read it back only by blit, never from a shader, and have no twin; and
`2d_sparse_read.r16i.512_256_1`, which passes, copies into a tier 1 texture whose first levels
are bound by image binds, not into one that lies whole in its tail. One candidate, not tested:
Apple's lossless compression. KosmicKrisp makes sparse images with `allowGPUOptimizedContents` when
their tiling is optimal (`kk_image_layout_can_optimize` does not look at the sparse flags), a blit
writes compressed data, and a compressed tail may need memory that the one mapped tail page does
not cover. Nothing has shown this yet; if it holds, the fix is a sparse image without optimized
contents, and its cost (bandwidth for sparse textures, which games stream) has to be measured.

Not run, since the trip: the CTS single tests (`d932` and `rc`, the other formats) and everything
after them. The probe takes `OPT=0` now (both textures without optimized contents), built on the
mini as `sparse131-opt`; `probe-run.sh` runs it with `BIN=./sparse131-opt`. The next lines, each
only after a person has cleared the tripwire, once each, stopping at the first trip:

```
cd ~/hadron-probes/sparse131
BIN=./sparse131-opt ./probe-run.sh p11 VIEW=array ACCESS=read COPY=1 OPT=0   # p6 without compression
BIN=./sparse131-opt ./probe-run.sh p10 VIEW=2d    ACCESS=read COPY=1         # p6 with 0.4.1's 2D views
BIN=./sparse131-opt ./probe-run.sh p7  VIEW=array RES=none COPY=1            # blit, then the plain read only
BIN=./sparse131-opt ./probe-run.sh p8  VIEW=array ACCESS=read MAINREAD=0 COPY=1   # blit, then the twin only
BIN=./sparse131-opt ./probe-run.sh p9  VIEW=array ACCESS=read                # both reads, no blit
```

p11 passing would point at compression. p10 faulting would mean that 0.4.1's driver has the same
fault and 0097 is not its cause, so it is not a 0.4.2 regression; the `d932` CTS run says the same
for the whole driver. p7 to p9 tell which part of p6 it needs.

## KosmicKrisp's shader keys left out depth clip, depth bounds and the attachment maps (fixed, #132)

Of the 29 Vulkan tests that #131's run failed and `040-vk-full` passed, 25 are explained by state
that KosmicKrisp compiles into its shaders but left out of the key that the pipeline caches look
them up by, the gap of 0087 and 0102 again. The cache that serves the wrong shader need not be
the disk cache: 0086 also gave the device a memory cache, which the CTS's tests share within one
process, and which `040-vk-full` did not have (0086 is from 2026-12-05).

Every input of the shader compile, against the key (`kk_hash_graphics_state`, which hashes the
vertex key, the fragment key, the view mask and the feature bits; the runtime adds the SPIR-V,
the specialization, robustness and the layouts):

| Input | Read by | In the key before |
|---|---|---|
| Vertex input state, assembled primitive | `kk_lower_vs_vbo`, point size, passthrough GS | yes |
| View mask | multiview lowering, render pipeline | yes |
| Depth clamp and clip, static values and dynamic bits | `kk_lower_hw_vs` (viewport Z emulation when both can be off), `kk_lower_fs` (depth clamp when both can be on) | no |
| Dynamic depth bounds enable bit; static enable when other depth/stencil state is dynamic | whether `kk_compile_shader` builds the depth bounds variant | no |
| Static depth/stencil state | forced depth write, render pipeline's depth/stencil state | yes, when none of it is dynamic, which is the only case they read it |
| Input attachment map (`ial`): color map and count | `msl_nir_lower_input_attachments` | no; only the depth and stencil indices |
| Color attachment map (`cal`) | input attachment lowering, blend, output signedness, MSL output component counts, the render pipeline's color formats | no |
| Color attachment count | the same loops | no (the formats array was) |
| Color formats, blend state, samples, sample mask, sample shading, alpha to coverage/one | fragment lowering, render pipeline | yes (alpha ones since 0102) |
| Depth/stencil attachment present | depth write removal, depth bounds | yes; the exact format is gathered but not used |
| Device: GPU family, macOS version, workarounds, debug flags | several | in the disk cache's identity (0086) |

0103 adds the decisions themselves (`kk_is_possible_both_depth_clip_clamp` for off and on,
`kk_fs_may_use_depth_bounds`), the whole `ial` and `cal` and the color attachment count, so
pipelines that compile the same way still share shaders. A CPU-only harness on the mini
(`~/hadron-probes/fskey/keytest.c`; it hashes pairs of states through a verbatim copy of the key
code) gives the same key for 10 of 12 such pairs before and for none after; equal states still
give equal keys.

The failures fit, and only the direction that needs the left-out lowering fails:

- `extended_dynamic_state.*.depth_clip_enable_true_to_false_*` (16) end with clip and clamp both
  off, which needs the vertex shader's viewport Z emulation; a shader compiled for a pipeline
  without the dynamic clip bit has none. `false_to_true` ends with clip on and passes: a shader
  that has the emulation only runs it when the draw asks.
- `extended_dynamic_state.*.depth_bounds_test_enable` (3) and `ds_state.depth_bounds_1` need the
  depth bounds variant, which a cached shader built without it lacks. `depth_bounds_1` collides
  within itself: its two pipelines share shaders and differ only in depth/stencil state, which was
  not keyed at all because the CTS's default dynamic states include the stencil masks; the second
  one, with the bounds test, got the first one's shaders.
- `local_read.max_input_attachments` read 540 where 1,296 is expected: with eight attachments
  holding 1, 4, ..., 64, the shader sums (i + 1) times input i, 1,296 through the identity map and
  540 exactly through the reversed one, which is the first read pipeline's map in
  `max_attachments_remapped_repeatedly`. That test's three read pipelines differ only in the map;
  all three read 540. `remap_single_attachment_monolithic` builds three pipelines from one
  fragment shader that differ only in the color attachment locations (`cal`), in one test too.

Not explained: `dynamic_rendering.primary_cmd_buff.*.attachment_allocation.roll.86` and `.99` (4
tests; 500 others of the group pass). They have no input attachments, each subpass's fragment
shader differs (the subpass index is in its expressions), the `dedicated_allocation` and
`suballocation` copies are the same test, and the render pass versions (`renderpass1`,
`renderpass2`) pass. A key gap would need two pipelines with the same shaders, so the cause is
likely elsewhere: the Mesa move of #103 (its barrier rework; the `renderpasses` list was not among
the groups compared there), secondary command buffers with attachment locations, or the M2 Pro
against the M4. The run with every cache off below tells a cache problem from the others.

To run once the GPU may be used again (each line from the checkout, with
`VK_DRIVER_FILES` set to the build under test, old and new; `C=$(mktemp -d)` for a fresh cache).
`MESA_SHADER_CACHE_DISABLE=true` turns off only the disk cache; `VK_ENABLE_PIPELINE_CACHE=false`
also turns off the memory cache, which is what makes a single test's own pipelines collide:

```
# a caselist file per line of tests below, run with --jobs 1 so that they share one process in order
scripts/cts.sh vk --jobs 1 --name k132-a --env MESA_SHADER_CACHE_DIR=$C --caselist <file>
scripts/cts.sh vk --jobs 1 --name k132-b --env MESA_SHADER_CACHE_DISABLE=true --caselist <file>
scripts/cts.sh vk --jobs 1 --name k132-c --env MESA_SHADER_CACHE_DISABLE=true --env VK_ENABLE_PIPELINE_CACHE=false --caselist <file>
```

- `local_read.max_attachments_remapped_repeatedly`, `remap_single_attachment_monolithic` and
  `ds_state.depth_bounds_1`, each alone: fail before 0103 in a and b, pass in c; pass with 0103
  in all three. Then `max_input_attachments` after it, in one process and,
  with the same `$C`, in a second run: fails before 0103 (540), passes with it; alone from an
  empty cache it passes either way.
- The whole `dEQP-VK.pipeline.monolithic.extended_dynamic_state.*` and
  `dEQP-VK.dynamic_state.monolithic.ds_state.*` groups from an empty `$C`, then the 19 failed
  tests again with the same `$C`, then the 19 in the opposite order: before 0103 some fail, with it
  all pass; with every cache off (c) they pass either way.
- `roll.86` and `roll.99` in c: if they still fail, the cause is not a cache.

**Run on 2026-12-22** on the mini (M4, macOS 27.2.1), each line with the candidate's driver before
0103 (Mesa 0102, `098762a`) and with it, one test process unless said:

| Tests | Before 0103: a, b, c | With 0103: a, b, c |
|---|---|---|
| `local_read.max_attachments_remapped_repeatedly` alone | fail, fail, pass | pass, pass, pass |
| `local_read.remap_single_attachment_monolithic` alone | fail, fail, pass | pass, pass, pass |
| `ds_state.depth_bounds_1` alone | fail, fail, pass | pass, pass, pass |
| `attachment_allocation.roll.86` and `.99`, both copies (4) | 4 fail (a), 4 pass (c) | 4 pass (a), 4 pass (c) |

- The two `extended_dynamic_state` and `ds_state` groups (4,037 tests, 2,702 not supported, four
  processes) from an empty cache: 16 fail before 0103, the `depth_clip_enable_true_to_false_*`
  ones; none with it. The 19 tests again with that cache, in order and reversed: 16 fail before,
  none with it; with every cache off (c), 19 pass with either driver.
- `max_attachments_remapped_repeatedly` then `max_input_attachments` in one process: the first
  fails before 0103 and the second passes, and the second passes again from the same cache in
  a second run; with 0103 both pass. So `max_input_attachments` did not pick up the other
  test's shader here, as it did in #131's run, where more tests shared its process.
- The `roll` tests are a cache collision too: they fail with the caches on and pass with every
  cache off, and pass with 0103 either way. Which of 0103's fields tells their pipelines apart
  was not worked out.

All 29 failures of #131's earlier lists are explained and fixed.

## Sparse images bound to the same memory read stale data after the barrier rework (fixed, #133)

The 0.4.2 release candidate's Vulkan run on the mini failed 300 of the 480
`dEQP-VK.sparse_resources.image_sparse_memory_aliasing` tests that run (`2d`, `2d_array`, `cube`,
`cube_array`; 8, 16 and 32-bit formats), each with only "Failed"; `040-vk-full` (M2 Pro, 2026-11-24)
passed all of them. Six of them, one process each, on the M4 (macOS 27.2.1):

| KosmicKrisp | Mesa | Result |
|---|---|---|
| 0.4.1-dev `932d0f8` (test build of 2026-12-04) | `b7f7684`, before the barrier rework | 6 pass |
| `test-0.4.2-np-race` | `ce503fb` (#103) | 3 fail |
| release candidate, with 0102 and 0103 | `ce503fb` | 3 fail |

So it is a regression from the move to Mesa main (#103), not a difference between the M2 Pro and
the M4. The tests that pass are the small sizes (`11_37`, `11_11`), whose levels all lie in the mip
tail, which the test binds separately for each image; only the larger ones alias anything.

What the test does: two sparse images with the same parameters, the residency of both bound to the
same memory; a copy fills the first, a compute dispatch writes every level of the second, and a copy
reads the first back and expects the dispatch's values where the memory is shared. The copy and the
dispatch are in one Metal compute encoder. Upstream's barrier rework (`2768560fc3f`) orders commands
within an encoder with `barrierAfterEncoderStages:` and `MTL4VisibilityOptionDevice`, where the code
before it used `MTL4VisibilityOptionResourceAlias`. The SDK says the device option "flushes caches to
the GPU (device) memory coherence point" and the alias option "flushes caches to ensure that aliased
virtual addresses are memory consistent", and `tools/metal-probes/alias-visibility.m` (#114) showed that
a write through one sparse resource read through another address of the same memory is stale with
`Device` and right with `ResourceAlias`. Two sparse images bound to the same memory are exactly that
case: two virtual addresses for one page.

The fix (Mesa 0104 in the release candidate, 0089 on the move's branch `mesa-upstream-bump`) uses the alias flush for that barrier too, as every other
barrier in the driver does. A build of the candidate with the option chosen by an environment variable
(a local experiment, not committed): the six tests fail with `Device` and pass with `ResourceAlias`; all
1,696 aliasing cases (the device group copies are not supported): 480 pass, against 288 failures and 4
flakes on `test-0.4.2-np-race`.

Cost: this restores what the barrier cost before the rework. #114 measured that turning every one of
the driver's alias flushes into device flushes gains Subnautica 2's menu about 5%; this one site is a
part of that, not measured alone. A cheaper rule has to be correct for command buffers recorded before
memory became aliased, which #114 found no way to tell. Upstream's main still has `Device` there
(checked 2026-12-23), so this is worth reporting to KosmicKrisp.

## Code in a view of a section that is not an image took an execute fault (fixed, #134, issue #232)

Warcraft II: Remastered (Battle.net, 32-bit) stopped at start with `"ClientSdk.dll" failed to
initialize`: an execute fault (`info[0]=8`) at `ClientSdk+0xD11D`, inside its own `.text` (issue
#232, point 3). The reporter traced it with `+virtual`: during its initialization the DLL unmaps
its image and maps a copy of itself at the same address from a `SEC_COMMIT` section with
`PAGE_EXECUTE_READ`, and runs on from that view.

FEX translates code only from ranges it knows to be executable (`InvalidationTracker::XIntervals`,
`QueryExecutableRange`), and raises an execute fault for the rest, as an x86 CPU with DEP does. It
learns of executable ranges from the image views it is told about (`BTCpuNotifyMapViewOfSection`,
`NotifyMapViewOfSection` on ARM64EC), allocations and changes of protection. Wine's WoW64 and
ARM64EC layers called the map notification for images only and nothing else for other views, so
any view mapped with execute access was not executable to FEX. FEX's map notification takes every
range it gets as an image, so the protection notification is the one that fits.

`tests/win/exec-section-view.c` (32 and 64 bits) runs code from such views. Windows 11 26300 on the
VM, both builds: every case passes. Mac mini M4, macOS 27.2.1, a copy of the 0.4.2 candidate's
runtime (`0.4.1-dev.d9d7b6a`), one scratch prefix per run:

| Case | Before | Wine 0081 |
|---|---|---|
| a second view of a pagefile section, read-execute | **execute fault** | 42 |
| a read-write-execute view, then rewritten in place | **execute fault** | 42, then 43 |
| an allocation freed and a read-execute view mapped at its address (`ClientSdk.dll`'s pattern) | **execute fault** | 43 |
| a view of a file (not an image), read-execute | **execute fault** | 42 |
| a read-only view at the address of an executable one | execute fault, as on Windows | the same |
| double mapping (read-write and read-execute views, as .NET 7's W^X does), rewritten and flushed | **execute fault** | 42, then 43 |

The same in 32 and 64 bits. Wine 0081 reports an executable view of a section that is not an image
to the emulator as a change of protection of its range. The section query this needs is now made for
views mapped with execute access as well as for images, so other views cost nothing more.
Unchanged with it: `smc-rewrite`, `smc-hook-race`, `is-ec-code`, `writecopy-image` and
`writecopy-file` (both architectures), `hello`.

A real JIT: a self-contained single-file .NET 10 console program (`dotnet publish -r win-x64
--self-contained -p:PublishSingleFile=true`) that compiles and runs 2,000 expression trees. Windows:
passes. The candidate's runtime: it hangs at start with every thread waiting, twice out of two (stopped
after 90 s); with 0081 it passes, twice out of two. A `+seh,+virtual` trace of the hang shows why:
.NET's single-file loader maps each section of a bundled assembly's ready-to-run image as a view
of the bundle file into a placeholder (`NtMapViewOfSectionEx`, `MEM_REPLACE_PLACEHOLDER`), its code
`PAGE_EXECUTE_READ`, and the first call into it took the execute fault, again and again. So every
64-bit self-contained single-file .NET program (launchers, tools, some games) met this, and .NET 7
and later double-map the code they generate too (W^X). The 32-bit build of the same program spins at 100% CPU on both runtimes after a burst of
`InitializeContext2` calls on its main thread: a separate problem, a copy-on-write page of a
file view that could not be copied (fixed by Wine 0082, #135).

**Limit, not fixed.** Code rewritten through another view of the same memory without
`FlushInstructionCache` runs stale under FEX (the test prints it, not counted): FEX finds writes to
code by the address written, and a write through the alias has another address. An x86 CPU sees it.
JITs that double-map call `FlushInstructionCache` after writing code, which FEX does handle. A fix
would be FEX's.

Not tested: Warcraft II itself (Battle.net needs an account, and the game is not owned). The
reporter's experiment that notified the same way made it start and play.

## A copy-on-write page of a shared file view could not be copied: 32-bit single-file .NET hung (fixed, #135)

Found while testing #134 with a self-contained single-file .NET 10 program (`jitprobe`, 2,000
expression trees compiled and run): its 32-bit build spun at 100% CPU at start on the 0.4.2
candidate, with and without Wine 0081 (Windows 11: passes). `sample` showed the main thread in a
signal loop in translated code, and a `+virtual` trace ended on
`NtProtectVirtualMemory(0x5f91000, 0xdfb000, PAGE_WRITECOPY)`: .NET's single-file loader maps
the code of a bundled ready-to-run image as a read-execute view of the bundle file and makes it
copy-on-write to apply the image's relocations, which only a 32-bit image needs here.

On Windows, a page of a file view that is made `PAGE_WRITECOPY` with `VirtualProtect` gets a private
copy on its first write: the view sees the write, the file and other views of it do not, and the
page is reported `PAGE_READWRITE` from then on. Wine on macOS maps the read-only pages of a file
view shared (`map_file_into_view`; only Linux promises that private read-only mappings see later
writes to the file), and a shared mapping cannot become a private copy: with the file opened for
writing the write reached the file, and with the file opened read-only (as .NET opens its bundle)
the mapping does not allow writing, so with Wine 0064's tracking the write faulted forever.

`tests/win/writecopy-file-view.c` (32 and 64 bits): for views of a file opened read-only and one
opened for writing, it makes the view copy-on-write, writes a byte, and checks the view, a second
view, the file and the reported protection. Windows 11 26300, both builds: every case passes.
Mac mini M4, macOS 27.2.1, a copy of the candidate's runtime:

| Case | Before | Wine 0082 |
|---|---|---|
| read-only file, read-execute view made `WRITECOPY` | **write never completes** | passes |
| the same, made `EXECUTE_WRITECOPY` | **never completes** | passes |
| read-only file, read-only view made `WRITECOPY` | **never completes** | passes |
| writable file, read-execute or read-only view made `WRITECOPY` | **the write reaches the file** (first run of the test) | passes |
| `FILE_MAP_COPY` view (control) | passes | passes |

Wine 0082 replaces such a host page with a private copy of itself before its first write, in one
step (`mach_vm_remap` over it), so that other threads read it all along. Images are mapped
copy-on-write already and are left alone, as is a host page that also holds pages mapped for
writing (only with host pages larger than Wine's). Cost: one page copy at the first write of
each such page, as copy-on-write costs anyway.

`jitprobe`, the same program as #134, 60 s limit per run:

| Runtime | 32-bit | 64-bit |
|---|---|---|
| the candidate | **spins** | **hangs** (#134's execute faults) |
| with 0082 only | passes | **hangs** |
| with 0081 (#134) and 0082 | passes | passes |
| Windows 11 | passes | passes |

The 32-bit program needs only 0082: it makes the code view executable again with `VirtualProtect`
after the relocations, which FEX hears of. Unchanged with 0082: `writecopy-image`,
`writecopy-file`, `writecopy-race`, `writecopy-random`, `writecopy-replies` (both architectures),
`writecopy-syscall`, `shared-section`, `smc-rewrite`, `smc-hook-race`, `is-ec-code`, `hello`.

## A scaled display gave games its backing size and macOS's "looks like" sizes as modes (open, #136, issue #223)

**Reported** from a video (0.3.2, 16-inch MacBook Pro): Deus Ex offered 2056×1329, Resident Evil 7
1776×1117, and The Witcher 3 chose 4112×2658. The panel is 3456×2234; macOS's "More Space" setting
is 2056×1329 points drawn at 4112×2658 and scaled down to the panel.

**Measured** on the mini with a HiDPI virtual display shaped like that panel (pixel modes 4112×2658,
3456×2234, 3024×1964, 2992×1934, 2560×1600, each also offered by macOS at half its size in points),
set to 2056×1329 points at 2×, rc d9d7b6a, `tests/win/display-report.exe list`:

```
\\.\DISPLAY1: monitor 4112x2658 at 0,0, current mode 4112x2658 @ 60 Hz, 135 modes up to 4112x2658
  sizes: 400x300 512x331 512x384 640x414 640x480 672x434 672x504 800x517 800x518 800x600 960x540
  1024x662 1024x768 1152x864 1280x720 1280x768 1280x800 1280x828 1280x960 1280x1024 1344x868
  1344x1008 1440x900 1440x960 1496x967 1512x982 1600x900 1600x1034 1600x1200 1680x1050 1728x1117
  1920x800 1920x1080 1920x1200 1920x1280 2560x1080 2560x1440 2560x1600 2880x1620 2992x1934
  3024x1964 3200x1800 3456x2234 3840x1600 4112x2658
primary screen 4112x2658, HORZRES 4112, system DPI 192
```

Two causes, both in winemac's Retina mode:

- **The current mode is the backing size.** Retina mode doubles the points of the display's mode as
  it was when the session started (`create_mode_dict`, `display_get_current_mode`): at a scaled
  setting that is macOS's backing store, larger than the panel (4112×2658 here, 2880×1800 on a 13-inch
  M1 MacBook Air's 2560×1600 panel at its default 1440×900). Windows reports the panel's own
  pixels and leaves the scale to DPI. A game that takes the desktop's size draws 1.4 times the
  panel's pixels and macOS scales them down. Fixing it means winemac converting between points and
  pixels at the panel's ratio (3456 / 2056 = 1.68 here) instead of 2: every `cgrect_*` conversion,
  the layers' `contentsScale`, the cursor clipping and the mode list, with window frames no longer
  whole numbers of points. That is the per-display scale #85 and #118 left open, and too wide a
  change for 0.4.2.
- **The mode list mixes units.** Every other mode is listed at its size in points: macOS's HiDPI
  modes (1728×1117, 1512×982, 1496×967, 1280×828, 512×331 and so on, the "looks like" sizes) come
  out as if they were pixel modes, beside the 1x modes and win32u's standard sizes (emulated
  modes, `get_screen_sizes`). Upstream Wine lists them in points because a real mode change to one
  of them turns Retina mode off (`check_retina_status`), so the units agree after the change; with
  Hadron's emulated mode changes no real change happens, and they do not. Listing HiDPI modes at
  their pixel sizes would fit emulated changes and break real ones (`EmulateModeset=n`), so it
  belongs with the first fix.

Choosing one of the odd sizes works: the game gets an emulated mode of that size, scaled to the
screen. The cost is the extra pixels of the first point. At the default setting of a 14- or
16-inch MacBook Pro (1512×982 and 1728×1117 points, exactly half the panel) both are right: the
current mode is the panel's size.

`tests/win/display-report.c` takes `list` to print the sizes of the mode list.

## A window minimized by macOS showed black in the Dock (fixed, #137, issue #228)

**Symptom.** A game minimized with Cmd-M or the yellow button showed a black thumbnail in the Dock,
with the small minimized caption bar in its corner, where a Mac app shows its last frame.

**Cause.** When macOS minimizes the window, winemac tells win32u, which gives the window the
rect Windows gives a minimized one: a 160×31 caption bar at -32000,-32000. The next flush of the
window's surface wrote that small bitmap into the Cocoa window's content, and the client view of a
Direct3D or Vulkan surface was moved to the new client rect. AppKit keeps the window at its full
size while it is in the Dock and draws its contents there, so the thumbnail was what was left:
black. A window that minimized itself (`ShowWindow(SW_MINIMIZE)`) kept its content in the same
test; why that path differs was not looked into.

Windows keeps the last frame of a minimized window for its taskbar thumbnail.

**Fix** (wine 0083): while a top-level window has `WS_MINIMIZE`, winemac leaves its content and
its client view as they were. The restored rects put them back.

**Test.** `tests/win/minimize-thumbnail.c` with `mac` (the program waits for macOS to minimize it,
then restores itself), checked in screenshots of the Dock on the mini. On the candidate, both GDI
and a windowed Direct3D 9 device gave a black thumbnail. With the fix, both thumbnails showed the
window's content, and the window came back with its content and at its rect (100,100-900,700) when
restored.

**A deadlock in the first version** (found 2026-12-23 in rc-0.4.2's second round, fixed in 0083
itself). The flush asked win32u for the style (`NtUserGetWindowLongW`, which takes win32u's user
lock), and win32u calls the flush with the surface's mutex held; `apply_window_pos` holds the user
lock and takes that mutex to set a layered window's shape. So a thread that flushes surfaces
(`flush_window_surfaces` from `PeekMessage`) and a thread that fades a layered window in deadlocked
each other: `tests/win/layered-splash-race.c` hung, and with it any Unreal Engine splash screen
(#141 has the stacks and the counts). Now the surface keeps a minimized flag that the flush reads
without a lock: winemac sets it when it makes or reuses a surface (win32u sets `WS_MINIMIZE` before
it moves the window to its minimized rect, so the style already says so then) and in
`WindowPosChanged`. The client surface's own check stays: it runs under win32u's client surface
lock, where upstream already calls win32u. After the fix minimize-thumbnail with `mac` showed the
content in the Dock for GDI and Direct3D 9 again, and the window came back at 100,100-900,700. A
review (given the code) found no lock cycle left, and three narrow cases where the thumbnail can still
be wrong, all from the first version: a shape change while a small window whose surface is reused
is minimized is not sent; a GL or Vulkan client surface made again while minimized hides the view
that holds the last frame; a game that keeps presenting while minimized may show its smaller frame.

## Portal's italic captions lost the bottom left of their letters: Wine's A and B widths for a simulated italic (fixed, #138)

Reported on 0.4.2's candidate (M2 Pro, Portal fullscreen at 3024×1964): "the caption font in portal
somehow has weird artifacts, like bottom of letters is cut off diagonally". Every line GLaDOS speaks
is an italic caption (`<I>` in `closecaption_english.txt`, 354 of them), in Tahoma. Tahoma has no
italic face, on Windows or in Wine (`tahoma.ttf`, `tahomabd.ttf`), so GDI simulates one: it slants the
upright glyph with a shear, which moves a descender's ink to the left of where the upright glyph
starts and an ascender's to the right of where it ends.

Source renders each glyph into a cell of its font page from the A and B widths
(`GetCharABCWidths`) and draws the cell. On Windows A and B are the slanted glyph's black box,
the same numbers `GetGlyphOutline` gives as origin and black box width. Wine's `compute_metrics`
measured the outline's side bearings carried along the baseline, where a shear moves nothing, so A
and B stayed the upright glyph's while the ink moved out of them. A cell cut at A and A + B then cuts
a slanted descender off along its own slant: the bottom left of g, j, p, q, y, and the top right of
f and T. `tests/win/gdi-italic-abc.c` draws f g j p q y F T W at 13 to 80 pixels and checks that the
ink lies in [A, A + B) and that A and B are the black box:

| | Tahoma italic, 45 cases |
|---|---|
| Windows 11 (build 26300, the ghostty-win11 VM) | all pass |
| Hadron 0.4.2 candidate (`d9d7b6a`) | all fail; at 52 px y is ABC 0 26 0 with ink at 3..32 |
| with Wine patch 0084 | all pass; y is ABC −3 36 −7, its black box |

In the game, on the mini with a 3024×1964 HiDPI virtual display and Portal fullscreen at 3024×1964
as the user runs it, chamber 00, `cc_emit portal.00_part1_entry-1` and `-5`: with the candidate
the slanted strokes of l, d, i, r and the ends of f and y are cut by a vertical edge, the cell's;
with only `win32u.so` from patch 0084 swapped into a copy of the same runtime, the same frame's
letters are whole. The text moves by up to a pixel, since Source places each cell at A.

Wine patch 0084 takes A and B from the transformed black box when the baseline stays horizontal and
there is no escapement. For an upright glyph, scaled or not, those are the values the old code gave;
only a slant changes them, and the advance (A + B + C) is unchanged, so text layout does not move.
Rotated text keeps the old measurement along the baseline. Upstream Wine's `compute_metrics` is the
same (checked 2026-12-23), so this is worth sending upstream.

The user's logs ruled out the first suspect, mtld3d's MetalFX upscale on present: their Portal runs
fullscreen at 3024×1964 into a 3024×1964 drawable (`present: guest 3024x1964, ... drawable
3024x1964` in `mtld3d-logs`), a 1:1 copy. MetalFX does change small text where it does run (a game
below the panel's resolution, or not DPI aware on a Retina display): its edge reconstruction gives
glyphs a dark rim and angles the ends of some strokes. That is a separate question, not this bug.

## Trackpad scrolling did nothing in Teardown, Portal and Terraria: fractions of a notch reach games that count notches (fixed, #139)

**Symptom.** On the 0.4.2 candidate (d9d7b6a), on a MacBook's trackpad: "scrolling just does
nothing, or I have to scroll a lot to move something, very inconsistent" (Teardown). A regression
from 0.4.1: wine 0074 (#91) made the trackpad send fractions of WHEEL_DELTA by default.

**What Windows does**, measured on a Windows 11 VM (build 26300) with `tests/win/wheel-log.c send` (SendInput,
the window's thread taking messages as they come) and from Microsoft's documentation (outputs: `tests/win/reference/win11-26300-wheel-send.txt`, `hadron-wheel-send.txt`):

- A wheel input is delivered as sent: a delta of 10 arrives as 10, in `WM_MOUSEWHEEL` and in raw
  input (`RI_MOUSE_WHEEL`, `usButtonData`), with no adding up into notches.
- Raw input gets every input on its own. `WM_MOUSEWHEEL` messages still queued are merged into
  one with the sum (16 inputs sent at once arrived as 70 and 290; Wine's server does the same,
  `merge_mousewheel`, and Hadron gave 360 for the same burst).
- `SPI_GETWHEELSCROLLLINES` is 3 on both.
- A precision touchpad sends "ultra-high precision" wheel messages by default, deltas down to 1
  ("Windows precision touchpad devices", Compatibility Cookbook). A program opts out in its
  manifest: `highResolutionScrollingAware` true gets multiples of 40, `ultraHighResolutionScrollingAware`
  false whole notches of 120. Microsoft notes that programs not written for it "may either
  over-scroll or not scroll correctly". Wine parses both settings (`ntdll/actctx.c`) and nothing
  uses them.

**What Teardown does.** It takes each message on its own, as whole notches: on the mini, in its
mod manager's list, with scripted trackpad swipes (macagent `tscroll`), the candidate's fractions
did not move the list for a 120-pixel swipe (20 messages of 24, 4 notches in all) or three
30-pixel swipes (10 messages of 12 each), and the list jumped to its end for a fast 600-pixel
swipe (10 messages of 240). With whole notches (`UsePreciseScrolling=n` in the prefix, which is
what wine 0085 makes the default) the same swipes moved it 8 lines, 6 lines and to the end.
`teardown.exe` declares neither manifest setting, so on a Windows laptop's precision touchpad it
would get fractions too; on a Mac the trackpad is the usual way to scroll.

**Two more engines behave the same way.** On the same candidate, with the same scripted swipes:

- Portal (Source, VGUI), in the Options > Keyboard key list: two 120-pixel swipes and one
  600-pixel swipe did nothing, while wheel notches scrolled it.
- Terraria (XNA), in the in-world hotbar: a 150-pixel swipe did nothing, while two notches moved
  the selection two slots.

The same `tscroll` scrolls Mac Steam's library list, so the synthetic events themselves are valid.
With whole notches (`UsePreciseScrolling=n` in each game's prefix):

- Portal: a 120-pixel swipe moved the key list from Movement to Miscellaneous, a 600-pixel swipe
  moved it further, and a swipe back returned it to the top.
- Terraria: a 30-pixel swipe moved the hotbar one slot (slot 1 to 2), and a 150-pixel swipe moved
  it five slots (2 to 7).

`wheel-log.exe` on the mini, the same scripted swipes, what a program counting per message gets:

| Swipe | Candidate (fractions) | Whole notches (0.4.1, wine 0085) |
|---|---|---|
| 30 px in 10 events | 10 × 12: 0 notches | 1 × 120 |
| 8 px in 4 events | 4 × 8: 0 | 1 × 120 |
| 120 px in 20 events | 20 × 24: 0 | 4 × 120 |
| 600 px in 10 events | 10 × 240: 20 | 10 × 240: 20 |
| 3 wheel clicks | 3 × 120 | 3 × 120 |

**Fix** (wine 0085): a trackpad's movement is added up into whole notches by default again, as
in 0.4.1 and as Windows sends them to a program that asks; `UsePreciseScrolling=y` or
`HADRON_PRECISE_SCROLLING=1` sends the fractions. A mouse wheel was never affected.

**Open.** This is not Windows' default: Windows sends fractions to every program that does not
opt out. Hadron chooses notches because games count them and a Mac's trackpad is what most players
scroll with. The manifest settings above are not read: a program that declares
`highResolutionScrollingAware` could get multiples of 40 with them. What a
precision touchpad sends for a given swipe (#91's open question) is still not measured.

**Scrolling down jumped up one step (fixed, wine 0094, 24 Dec).** On 912f420, in Subnautica, with a
trackpad: "when scrolling it sometimes goes up for a moment but then continues in the direction
down". The cause was winemac's whole-notch code, which is upstream Wine's.

- *What it did.* It rounded the movement it had added up *away* from zero (`ceil`), so any movement
  at all sent a whole notch at once. The rest was kept as a debt of the opposite sign. A trackpad
  often reports a small movement against the scroll while the fingers rest or lift. Wine's
  reversal rule then cleared the debt, added the small movement, and `ceil` made a whole notch of
  it in the wrong direction. The next movement in the scroll's direction counted as a reversal
  again, so the scroll went on.
- *What Windows does* (measured on a virtual precision touchpad, branch
  `trackpad-windows-measured`). For a program that asks for whole notches
  (`ultraHighResolutionScrollingAware` false), it sends a notch only once 120 of movement has
  built up, and drops what is left at the end of a swipe.
- *Fix.* Round toward zero: send `120 * trunc(sum / 120)`, and keep the remainder, which is under
  a notch, with the movement's sign. It is still cleared when the direction reverses or after 1 s
  without scrolling. A clicky wheel is unchanged: its detents arrive as exactly 120 each.
- *Measured* with `wheel-log.exe` on the mini, the same macagent sequence on the installed 912f420
  and on the 476d1d3 package's runtime (window at 1100,650). Up is positive and down negative, in
  macagent's `tscroll` pixels. The logs are in `rc042/wheel/base912b.txt` and `new476.txt`.

| Sequence | 912f420 (`ceil`) | 476d1d3 (round toward zero) |
|---|---|---|
| 3 wheel clicks down | 3 × -120 | 3 × -120 |
| -120 px in 20 events, +2 px, -120 px in 20 | 4 down, **1 up**, 4 down | 8 down |
| -8 px in 4 events | 1 × -120 | nothing |
| -30 px in 10 events | 1 × -120 | 1 × -120 |
| +120 px in 20, -1 px, +120 px in 20 | 4 up, **1 down**, 4 up | 8 up |
| -60 px in 10, +3, -60, +1, -60 | 2 down, **1 up**, 2 down, **1 up**, 2 down | 6 down |
| 3 wheel clicks up | 3 × 120 | 3 × 120 |

- *The cost.* A swipe of less than a notch's movement (30 of macOS's pixels, after its own
  acceleration) now sends nothing, as on Windows for such a program; before, it sent a notch. If
  real trackpads feel unresponsive at slow speed, the scale is the place to look (item 5 on the
  measurement branch), not the rounding.
- *Not changed.* A small movement against the scroll still clears the remainder (under a notch),
  so the next notch in the scroll's direction can come up to one notch's movement later.

## Ultimate Custom Night's tooltips had stray dots after r and f: Wine measured monochrome glyphs as grey ones (fixed, #140)

On the 0.4.2 candidate (`d9d7b6a`) the character tooltips of Ultimate Custom Night (Clickteam
Fusion, D3D9 through mtld3d) showed a dot or two after most r and next to most f: "your:light",
"however;,", "r.eset", "monitor:for:". The same with the bilinear and MetalFX presents, so in the
rendered frame. A `+font` trace of the game on the mini: the tooltip font is Arial at −16 (macOS's
`Arial.ttf`, version 5.01), drawn without antialiasing (its `gasp` table turns grey off at 16 ppem).
The game measures each line with `GetTextExtentExPoint` and draws every glyph alone, with
`ExtTextOut(ETO_GLYPH_INDEX)` of one glyph at 0,0 into a cache DC; Wine's only `GetGlyphOutline`
calls for that font were `GGO_METRICS`.

Two Wine bugs, both in `dlls/win32u/freetype.c`:

1. **Measured as grey, drawn as monochrome.** `get_load_flags` loads a glyph with
   `FT_LOAD_TARGET_MONO` for `GGO_BITMAP`, which is what GDI draws a non-antialiased font with, and
   with the default target for `GGO_METRICS`, which `GetCharABCWidths`, `GetCharWidth` and the text
   extents go through. FreeType hints the two differently (the v40 interpreter hints a grey glyph only
   vertically), so the black box, origin and A and B widths named other columns and rows than the
   bitmap drawn: Arial's r at 16 px is ABC 1 5 −1 measured, 4 pixels wide drawn. On Windows
   `GGO_METRICS`, `GGO_BITMAP`, `GGO_GRAY8_BITMAP` and `GetCharABCWidths` give one box, at every
   quality (default, non-antialiased, antialiased, ClearType).
2. **The control box, not the outline.** FreeType's metrics of a hinted glyph are its control box
   rounded out, and Wine used them as the black box. It holds off-curve points the outline does not
   reach (the hook of an f) and pixels whose centres the outline does not cover: Arial's f at 16 px
   was 5 wide with an empty last column and C = −1 (Windows: 4, C = 0). Windows' box agrees with the
   outline's own extent rounded to the nearest pixel edges, widened to every pixel the rasterizer sets.

`tests/win/gdi-mono-metrics.c` checks the first and counts the second; `GetGlyphOutline` probes
compared the boxes glyph by glyph with Windows (Arial and Tahoma at 10 to 20 px, printable ASCII,
1034 glyphs each, `NONANTIALIASED_QUALITY`):

| | measured otherwise than drawn (Arial / Tahoma) | black box as Windows' (Arial / Tahoma) | empty edge columns (Arial) |
|---|---|---|---|
| Windows 11 (build 26300, ghostty-win11) | 0 / 0 | — | 10 |
| Hadron 0.4.2 candidate | 900 / 908 | 922 / 1002 (`GGO_METRICS`: 126 / 141) | 108 |
| with Wine patch 0086 | 0 / 0 | 922 / 1002 | 108 |
| with 0086 and 0087 | 0 / 0 | 1025 / 1031 | 9 |

Times New Roman, Verdana and Courier New: 859, 848 and 786 mismatches on the candidate, 0 with
the patches. The remaining box differences are a pixel where Windows' outline (Windows 11 has Arial
7.00, macOS 5.01) or rounding differs, for V, w, ~ and a few others.

In the game, on the mini through Steam's launch path (`scripts/steam-run`, `HADRON_GPU_TRIPWIRE=1`),
a copy of the candidate's runtime with only `win32u.so` changed, hovering Old Man Consequences and
Nightmare BB on the main screen with Show Char Info on: the candidate draws the dots; with 0086 alone
the dots after r are gone and the f's keep theirs ("f.or", "fi.sh"); with 0086 and 0087 the tooltips
are clean. The lines also wrap a word earlier or later, since the widths changed.

Patch 0086 decides when a font is selected whether it is drawn as bitmaps (its quality, the smoothing
setting and its `gasp` table, before a device that can't antialias, such as an 8 bpp DIB, overrides
it) and measures such a font with `GGO_BITMAP`'s hinting. Fonts drawn in grey keep their measurements,
so their `GGO_BITMAP` boxes still differ from their metrics, as before. Patch 0087 still renders a
glyph in the control box and copies the black box out of it, so no glyph sets other pixels: text
drawn with `DrawText` in Arial and Tahoma at 9 to 24 px, monochrome and default quality, is
pixel-identical to the candidate's. It applies only to hinted, untransformed monochrome outlines;
rotated, scaled, emboldened and embedded-bitmap glyphs keep the old box. Wine's gdi32 font tests fail
the same 37 checks with and without both patches. Wine 11.23's `freetype.c`, which Hadron builds on, is the same in both
places (Hadron's patches don't touch them), so both are worth sending upstream.

## Unreal Engine games could hang on their splash screen: a lock-order inversion in winemac's surface flush (fixed, #141)

Brick Rigs (552100, Unreal Engine 4, DXMT) stayed on its splash screen in two launches out of three
on the 0.4.2 release candidate (Mac mini M4, macOS 27.2.1, 2026-12-23), the game process idle at
1-2% CPU; the third launch reached the menu and played at 110-120 fps. `sample` showed two threads
waiting on each other's mutex (function names from a build of the same source with symbols,
matched instruction by instruction):

- the main thread: `NtUserCreateWindowEx` → `apply_window_pos` → `macdrv_WindowPosChanged` (or
  `macdrv_WindowPosChanging` → `create_cocoa_window`), holding winemac's `win_data_mutex`, →
  `set_cocoa_window_properties` → `NtUserGetWindowLongW` → `user_lock`, waiting;
- the splash thread: `NtUserSetLayeredWindowAttributes` → `update_window_state` →
  `apply_window_pos`, holding win32u's user lock, → `update_surface_region` →
  `window_surface_set_shape` → `window_surface_flush` → `macdrv_surface_flush` → `get_win_data`,
  waiting.

The driver everywhere takes `win_data_mutex` first and then calls win32u, which takes the user
lock. Upstream's "winemac.drv: Hide client_view when flushing window surfaces." (`1a1d1f3f382`,
August 2026, for the Elite Dangerous launcher) made the surface flush take `win_data_mutex`, and
win32u flushes with its user lock held when it applies a window position, so the flush takes them
in the other order. Upstream's master still has it (checked 2026-12-23). An Unreal Engine splash
thread fades its layered window in while the main thread creates the game window, which is the
pattern that meets it.

`tests/win/layered-splash-race.c` does that in a loop: a thread sets a layered window's alpha and
repaints it, the main thread creates, restyles and destroys top-level windows, and a watcher
reports a hang when either stops for ten seconds. Through the release candidate's runtime it hung
in both runs, at once (`HANG splash_steps=0 main_steps=0`, then `splash_steps=8 main_steps=1`),
with the same two stacks as Brick Rigs; with the fix as committed, three runs of 40 s passed (12,400
to 14,600 splash steps and 1,800 to 2,100 windows each; four more passed with the first version), and
`tests/win/gltri.c` (a client surface, Zink) and `tests/win/d3d11tri.c` (DXMT's external view) drew
their triangles at 60 fps through the same runtime.

The fix (Wine 0088) takes the hide out from under the lock: the Cocoa window keeps (retains) the
client view it shows, set on the main thread after the request that shows it, and the flush queues a
main-thread block that hides that view, unless an external Metal layer presents into it, as before.
The flush counts its request in an atomic at once, not when the block runs; the window's data stores
the count it saw when it last showed a view and treats the view as hidden when the count has moved
(unless an external layer presents into it), which is what the flush's `client_view = NULL` did. So
a present or a DXMT lookup after the flush queues its show after the hide, and the last request wins,
as under the lock. A review of the first version (given the code, not the conclusion) found that it
counted the hide only when the block ran, so a DXMT device made right after a GDI paint could attach
to a view about to be hidden; it also found a missing check for a window surface without a Cocoa
window, and that a Cocoa window made again by `SetParent` never learned of the view. All three are
fixed in the version committed. The flush now takes no driver lock and doesn't wait. Cost: one queued
main-thread block per flush where there was a lock and a queued `setHidden:`; nothing on the present
path but an atomic load.

Not yet checked: Brick Rigs itself with the fix, which needs it in a runtime Steam starts (the
runtime link was not changed for this). The fix is general (any program with a layered window on one
thread and window creation on another), and worth sending upstream.

**A second inversion, from Wine 0083** (rc-0.4.2, 2026-12-23, second round). The release candidate
at `9f9a10e` still hung in layered-splash-race: one run of three in a row, and run in pairs at the
same time, 7 of 8 with hardware TSO (now the default) and 1 of 8 with `HADRON_HARDWARE_TSO=0`.
`114bc65`'s runtime hung 2 of 8 with TSO off, so it was there before; hardware TSO only changes the
timing, and the round's three serial passes had missed it. A sample of a hung process (symbols from
a build of the same source):

- the main thread: `NtUserPeekMessage` → `flush_window_surfaces` → `window_surface_flush`, holding
  the surface's mutex, → `macdrv_surface_flush` → `NtUserGetWindowLongW` → `user_lock`, waiting;
- the splash thread: `NtUserSetLayeredWindowAttributes` → `update_window_state` →
  `apply_window_pos`, holding the user lock, → `window_surface_set_shape` → the surface's mutex,
  waiting. wineserver was idle.

The call was 0083's minimized check (#137): a flush must not call into win32u at all, since win32u
can hold its user lock around one. 0083 now reads a flag on the surface. With it, 32 runs (8 pairs
with TSO on, 8 with it off) all passed.

## Steam DRM (CEG) games waited for a start handshake nobody answered (fixed, #142, issue #214)

Call of Duty: Black Ops (42700, 42710) exited by itself with status 173 about 30 s after starting,
before a window, with nothing in Wine's log (#214, from a HadronDB report). Black Ops uses Steam's
CEG DRM: Steam writes each user an executable of their own, and that executable asks the running
Steam to acknowledge its start. The request is a small protocol over named objects. The game makes
an event whose name begins with `STEAM_START_ACK_EVENT_`, releases a semaphore named
`STEAM_DIPC_CONSUME` and waits for the event; Steam sets the event and releases
`SREAM_DIPC_PRODUCE` (Steam's spelling) to take the next request. All of these names, with
`STEAM_DRM_IPC`, `.STEAMSTART` and `STEAM_TERM_EVENT_`, are strings in Valve's Windows
`steamclient.dll` (the copy Hadron fetches into `Hadron/valve/bridge`), and the client logs
"App %u is using legacy k_EDRM_IPC_Startup". On Windows the Steam process answers. Under Hadron
the game's Steam is the Mac client, which never sees Windows named objects, and
`hadron-steam.exe` did not answer, so the game waited and gave up.

Proton answers it in its `steam.exe` (steam_helper): "Create a thread to signal DIPC objects"
(`7d37e79`, November 2021, CW-Bug-Id #15930) makes the two semaphores, waits on the first, finds
the `STEAM_START_ACK_EVENT_` event by listing the session's named objects, sets it and releases the
second; `db9e6ff` (2026) opens the event with `EVENT_MODIFY_STATE`, without which setting it fails.
Proton's other changes for the same bug create `C:\Program Files (x86)\Steam\config`, which "is
checked by CEG", and return the game's exit status. Proton's Wine has no CEG patch.

`hadron-steam.exe` now does the same, in its own code: it makes the semaphores before it starts
the game, so a first request cannot come too early; a thread answers each request by setting
every `STEAM_START_ACK_EVENT_` event in the session's `BaseNamedObjects`, looked up afresh each
time (a game that starts another executable asks again with a new event), and logs
`hadron-steam: acknowledged a Steam DRM start request (<name>)`. It also creates Steam's `config`
directory. It already returned the game's exit status. Nothing is checked in Steam's place: the
answer says only that a Steam is running, which it is.

Tested on the mini (M4, macOS 27.2.1) with a scratch copy of the 0.4.2 candidate's runtime
(`d9d7b6a`) holding the new `hadron-steam.exe`:

- `tests/win/steam-drm-start.c`, a 32-bit program doing the game's side twice as Proton's helper
  expects it: exit 1 with the installed build (no semaphores), 0 with the new one, which logged
  `STEAM_START_ACK_EVENT_388_1` and `_2`.
- No owned game that fits on the mini makes the request. The library's apps with a
  `cegpublickey` in Steam's app info are Counter-Strike 2, Dota 2, Portal 2 (12.7 GB) and the
  Serious Sam HD dedicated server (41005, 10 MB plus 1.1 GB of the game's content). The server runs
  to its first level with either build and never asks; its log's "Executable signature
  verification failed" is there with both. Undertale has no CEG key. So the fix is not yet seen
  working on a real CEG game: Black Ops' reporter, or Portal 2 on a Mac with room, is the test.
- Games that do not ask are unchanged, each started with Steam's own environment for it through
  the new build: Five Nights at Freddy's to its menu, Portal to its menu with Steam showing it
  running (`steam_api` through lsteamclient), Among Us to its menu, and Teardown (SteamStub DRM,
  a `.bind` section) to its warning screen. None logged a request.

## 32-bit programs could hang when a thread suspended another inside a memory call: FEX's WoW64 lock (fixed, #143)

This bug was found while looking for the cause of Terraria's occasional stall at start, but it is
not that stall's cause (see Open below). Terraria (105600, XNA under Wine Mono, 32-bit) stopped at
start in about one launch in three on the 0.4.2 release candidate (`d9d7b6a`, Mac mini M4,
2026-12-23): no window, the process idle at 0% CPU, its log ending just after Wine Mono loaded
`Microsoft.Xna.Framework.Xact.dll`. The stalls were all in Steam launches where the game started its
own wineserver (3 of 7 such launches, 0 of 9 that joined the one Steam's install-script helper had
started). A 32-bit Mono program can hang the way described below, which is what this entry fixes.

FEX's WoW64 frontend (`Source/Windows/WOW64/Module.cpp`) takes its `ThreadCreationMutex` in the
"before" memory notifications that Wine's wow64 calls around `NtAllocateVirtualMemory`,
`NtProtectVirtualMemory`, `NtFreeVirtualMemory` and `NtUnmapViewOfSection`, and lets it go in the
"after" ones, so it holds it across the syscall; other callbacks (image maps, instruction cache
flushes, thread start and end) hold it while they run. None of that is translated code, so
`InSimulation` is 0, and Wine (`usr1_handler` in `signal_arm64.c`) suspends such a thread at once:
inside the syscall, or in the callback. A thread that suspends another and then allocates, as a
garbage collector stopping the world does (Mono's SGen calls `SuspendThread`, `GetThreadContext`,
and allocates), then waits for the mutex the suspended thread holds, and never resumes it. Every
other thread that touches memory, or makes FEX translate, waits behind it.

`tests/win/suspend-alloc-race.c` does that: two threads change the protection of their pages and
allocate and free, a third suspends one of them, reads its context, allocates, frees and resumes it.
`sample` of a hang shows the suspended worker in `NtFreeVirtualMemory` → `_sigtramp` → the wait for
the server's resume, and the suspender and the other worker in `NtWaitForAlertByThreadId` (FEX's
`std::mutex`). Results (12 s runs, a hang is 5 s without progress):

| Build | 32-bit (WoW64) | 64-bit (ARM64EC) |
|---|---|---|
| 0.4.1 release | 3 of 3 hang | |
| 0.4.2 RC (`d9d7b6a`) | 10 of 10 hang, within the first ten suspensions | 2 of 2 ok, ~200,000 suspensions |
| with FEX 0014 | 10 of 10 ok, 33,000-178,000 suspensions | |
| Windows 11 (x64 VM) | 2 of 2 ok, ~200,000 suspensions | |

A Mono program shows it through the collector itself: `tests/win/gc-suspend-stress.cs` (four
threads allocate managed garbage and call `VirtualAlloc`, `VirtualProtect` and `VirtualFree` through
P/Invoke, with `MONO_GC_PARAMS=nursery-size=64k` in the prefix's environment so that collections are
frequent) hung in 6 of 6 20-second runs on the installed candidate and 2 of 2 on 0.4.1, and ran in 6
of 6 with FEX 0014 (67,000-103,000 collections each). On Windows (.NET Framework, x86) it ran.

So 0.4.1 has the same bug; FEX did not change between the two (0013 is ARM64EC only).

The fix (FEX 0014) marks the thread as in a syscall callback (`InSyscallCallback`, a count kept in
the thread's frontend data) for as long as it holds the mutex outside translated code, as FEX's
ARM64EC callbacks already do. Wine then rings the doorbell instead of suspending the thread there,
and the thread suspends itself once it has let go: at once through `NtContinue` when the count
drops to zero, as Wine's `leave_syscall_callback` does for ARM64EC, since it may be on its way into
a syscall that waits. A review (given the code, not this conclusion) found that the first version
did not take the pending suspension when the count dropped, that `BTCpuThreadInit` was left
unmarked, and asked for the count to live outside the `BOOLEAN`; the version committed does all
three. Finding the thread's data through `ThreadState()` instead of the CPU area made every run
hang at start (BTCpuThreadTerm frees the thread state it leaves in the TEB); it is found from the
CPU area, which BTCpuThreadTerm clears.

Cost: two stores and a compare per memory notification. Risk: a thread can now be suspended a
little later than it was asked, after its memory call; `GetThreadContext` waits for that, as on
Windows for a thread in the kernel.

Open:
- **Terraria's stall at the Xact stage is a different bug**, fixed in #150: no thread is
  suspended there, so it is not this deadlock. Its main thread deadlocks on itself, in FEX's
  decoder, on a page that is only reserved.
- Before that sample, Terraria was not seen to stall in tests of this fix, before or after. In one
  launch with the fix and the 64k nursery (`gcf-1b`), Terraria stopped after `steamclient.dll` loaded,
  its main thread in a loop of timed `NtWaitForAlertByThreadId` and `NtSetEvent`; the same launch
  without the fix was not made, so it isn't known whether that is this change or the forced nursery.
- A Mono program sometimes doesn't exit (1 in 20 of `xactprobe`): after `NtTerminateProcess(0)`
  killed the other threads, the last one waits in FEX's `CompileBlock` for `CodeInvalidationMutex`,
  which a killed thread held. FEX's `BTCpuProcessTerm` is empty; it should stop the other threads
  where they hold no FEX lock, as `BTCpuThreadTerm` does for one.

## Events, semaphores and mutexes in memory shared with wineserver: msync (on by default since 0.4.2, #144, issue #148)

On macOS every wait on, and every signal of, an event, semaphore or mutex is a request to
wineserver: about 13 µs for a `SetEvent` and `ResetEvent` pair from x86-64 code under FEX on the
M4, 18 µs for one thread waking another and being woken back. Proton on Linux keeps these objects
in the kernel (ntsync), where Wine 11 has a framework for it: `dlls/ntdll/unix/sync.c` keeps a
cache of in-process objects per handle and calls `linux_*_obj` functions for them, and
`server/inproc_sync.c` creates them for the server's objects and signals them. macOS has no ntsync.

Wine patch 0090 puts ntsync's object model in memory that wineserver shares with every process of
the prefix (`WINEMSYNC=1`, `HADRON_MSYNC=1` in `scripts/play` and from Steam). It replaces the
framework's ntsync calls, so what is shared with upstream stays as it is:

- One POSIX shared-memory region per wineserver (`include/wine/msync.h`): 2^20 objects (type,
  generation, state) and 16,384 waiter slots, one per thread that waits. Objects are named by
  index and generation; the server sends that number where ntsync sends a file descriptor.
- One lock over all of it, taken with signals blocked. Its word holds the holder's pid; a waiter
  that finds it held for 100 ms checks that process (`proc_pidinfo`) and takes the lock over from
  a dead or zombie one, so a process killed inside the lock does not hang the prefix.
- A signal does the waits it satisfies at once, oldest first (each waiter has a sequence number),
  the way ntsync does: the waiter wakes with its objects already acquired and its result set.
  Waiters sleep in `os_sync_wait_on_address` (macOS 14.4) with the `SHARED` flag; the wake is
  sent before the signaller unblocks its signals.
- Mutexes keep their owner's thread id; when a thread ends, wineserver abandons the mutexes it
  owns and frees its waiter slot (`abandon_inproc_mutexes`), and frees the slots of a killed
  process. A mutex whose last handle is closed while a thread waits on it is kept until then, so
  that the waiter still sees it abandoned (kernel32's `sync.c` tests this).
- Alerts (APCs) use the thread's alert event as on Linux: a wait that ends on it goes to the
  server for the APCs.
- Objects are reused in FIFO order, so a stale number of a freed object is not soon valid again.

Wine's conformance tests in a scratch prefix, the patched runtime with `WINEMSYNC` 0 and 1, three
runs each of the latter: `ntdll:sync` (433 tests, 0 failures), `ntdll:om` (7,745 in 64-bit and
5,055 in 32-bit, 0 failures), `ntdll:thread`, and kernel32's `sync`, `thread` and `process` in
64 and 32-bit with the same failures in both modes. Those are the cross-process tests that fail
in this prefix with the server too (`test_apc_deadlock`, `CreateRemoteThread` with error 998), not
this patch's.
Again on a clean configure and build of the queue through 0090 (the first version left the new
header out of `include/Makefile.in`): `ntdll:sync` and `ntdll:om` in 64 and 32-bit pass in both
modes, and kernel32's `sync` fails only in `test_apc_deadlock`'s lines, in both.

A benchmark (x86-64 under FEX, µs per operation, the server's path against msync):

| Operation | Server | msync |
|---|---|---|
| `SetEvent` + `ResetEvent` | 13.07 | 0.65 |
| `ReleaseSemaphore` + `WaitForSingleObject(0)` | 14.24 | 0.65 |
| `WaitForMultipleObjects`, any of 64 | 8.68 | 0.63 |
| Ping-pong between two threads, one round | 17.98 | 7.14 |
| A frame of 8 jobs handed to worker threads | 90.80 | 24.19 |

A stress test of four processes with six threads each, sharing a mutex, a semaphore and events
for 60 s, one process killed while it held the mutex: 19.0 million operations against 4.2 million
through the server, no thread ever saw the mutex held by another, the kill seen as one abandoned
mutex. With five processes and four of them killed with SIGKILL during 90 s: five abandonments,
no hang. The lock takeover from a dead holder has not been seen to happen in a test.

Games on the mini, started the way Steam starts them, in the same menu scene each way, CPU time
over 30 s (100% is one core) and Metal HUD; msync's shared mapping checked in wineserver:

| Game (scene) | Game process, off / on | wineserver, off / on |
|---|---|---|
| Kerbal Space Program (main menu) | 90% / 72% | 16% / 1% |
| Subnautica (main menu) | 84% / 68% | 8% / 1% |
| Among Us (main menu) | 59% / 57% | 3% / 2% |

Subnautica's menu is GPU-bound at 24 to 25 ms a frame either way, and the frame rate did not
change in these menus; the saving is CPU time, which matters most where a game is CPU-bound.

Known limits, as with ntsync: a timeout given as an absolute time does not follow a change of the
wall clock; a wake scans all waiters (fine at the thread counts of games). A process killed while
it holds the lock can leave one object half updated.

Cost: nothing when off. When on, one 37 MB shared mapping per prefix (32 MB of it objects, touched only as they are made),
and the lock is shared by every thread of every process of the prefix.

**On by default (24 Dec).** The user decided that 0.4.2 ships with msync on. `scripts/play` and
`scripts/steam-run` set `WINEMSYNC=1` unless `HADRON_MSYNC` is something other than `1`, so
`HADRON_MSYNC=0` turns it off; `tests/mac/test-play-msync.sh` checks both scripts. Tested on the
candidate with msync on:
- the regression programs, 41 runs: `layered-splash-race` passed 16 of 16 in pairs, and
  `suspend-alloc-race` and `steam-drm-start` in 32 and 64-bit; wineserver mapped the region in
  every run;
- `ntdll:sync`, `om` and `thread`, 32 and 64-bit: 0 failures in both modes;
- the game round in the round-5 ledger.

Not tested: kernel32's tests again, games outside that round, and any Mac other than the M4 mini.

**A killed process's thread took a mutex after it was abandoned (fixed).**

*Symptom.* A new test, `tests/win/msync-abandoned.c`, kills a child that holds a named mutex.
- Parts 1 and 2, a wait during the kill and one after it, returned `WAIT_ABANDONED` as on Windows.
- Part 3 runs rounds of a child whose four threads take and release the mutex, and kills it at a
  random moment. It hung in its first round in 32 and 64-bit: the parent's wait never got the
  mutex.
- With the server's sync, part 3 passed: all but a few rounds were abandoned.

*Cause.* wineserver abandons a terminated thread's mutexes at once, but the unix thread runs on
until the SIGQUIT, or its process's SIGKILL, lands. With msync that thread could take the mutex
again in shared memory, without a request that the server would refuse. The mutex then stayed
owned by a dead thread id.

*Proof.* A scratch hook left the SIGQUIT out, so the killed threads ran on for about a second.
- With msync, part 3 then hung in 6 of 6 runs. No round was abandoned before the hang: the killed
  threads took the abandoned mutex and cleared its state.
- With the server's sync it passed, 195 of 200 rounds abandoned.

*Fix, in 0090.*
- wineserver marks the terminated thread's alert object under the lock before it abandons the
  thread's mutexes and drops its wait. The alert object is one per thread and already in the
  region.
- Every msync wait checks its own thread's mark under the lock before it takes anything or
  registers. A thread that finds the mark ends itself as the SIGQUIT would (`abort_thread`).
- A wait that wineserver took back ends the thread the same way, but only if the mark is set.
- The alert id is fetched when the thread starts, outside any lock, because a terminated thread's
  server call ends it.

*How it got there.* The first version checked only waits that took a mutex at once, and it still
hung in 6 of 6 runs with the hook: a killed thread could register a wait and then be handed the
mutex by the thread that released it. Four independent read-only reviews, one per version, gave
the rest:
- the check covers every wait, so a killed thread can't consume an event or a semaphore either;
- the alert fetch moved out of the wait;
- the fetch takes no lock;
- only the server's mark can end a thread.

*Results with the fix, 200 rounds a part.*
- With the hook, part 3 passed in every run, in 32 and 64-bit.
- Without the hook, parts 1 to 6 pass with msync on and off, in 32 and 64-bit:
  - part 4 is `ExitThread` with the mutex held: abandoned, as on Windows;
  - part 5 runs rounds of `TerminateThread` on four threads of the same process that take a mutex;
  - part 6 interrupts a live thread's mutex wait with a user APC (`WAIT_IO_COMPLETION`), a timed
    wait and 20 suspend and resume cycles. The thread then gets the mutex and exits normally,
    before the fix as after it, and with the server's sync.
- `ntdll:sync`, `om` and `thread` still pass in both modes.
- The benchmark is unchanged: 0.63 to 0.66 µs for the cases in the table above, and 0.64 µs for
  an uncontended mutex wait and release.

*Left as they are.*
- A killed thread can still signal an event or release a semaphore in that moment. Wine lets it
  write memory then too.
- Waiter slots are freed by unix pid when a process is killed, so a live thread of a new process
  with the same pid would see a spurious timeout, as before. It would not end.

## Hardware TSO on by default: equal or faster in every game measured (#145)

Findings #11 made hardware TSO (`HADRON_HARDWARE_TSO=1`, Apple silicon's x86 memory ordering for a
thread) opt-in after Portal became "unplayably slow" with it, and #128 found that those runs most
likely loaded code FEX's disk cache had built for software ordering. With a cache for each mode
(#128), the question was measured again: every game below was run in both modes through Steam on
the 0.4.2 candidate (`0.4.1-dev.d9d7b6a-1c0f36a9`), Mac mini M4, macOS 27.2.1, 1920x1080, with the
GPU tripwire on. Each mode had a warm cache of its own (a first start filled it, a second
measured), the scene was the same in both, CPU is `top`'s average over 15 to 20 s for the game's
process, and memory is the watchdog's peak footprint.

| Game | Scene | fps, software / TSO | CPU, software / TSO | Peak |
|---|---|---|---|---|
| Portal (D3D9, 32-bit) | menu and first room | 60 / 60 | 29% / 15% | 1.6 GB |
| Half-Life (OpenGL on Zink, 32-bit) | tram ride | 55-60 / 55-60 | 34-35% / 33% | 2.0-2.4 GB |
| Terraria (XNA on D3D9, 32-bit) | menu | 60 / 60 | 32% / 32% | 4.9 GB |
| Among Us (D3D11) | freeplay, the Skeld | 60 / 60 | 43-47% / 38% | 1.8-2.0 GB |
| Geometry Dash (OpenGL on Zink) | Stereo Madness | 60 / 60 | 103% / 103% | 1.5 GB |
| Kerbal Space Program (D3D11) | menu; Mun Orbit scenario | 60 / 60 | 66% / 65%; 121% / 115% | 5.0 GB |
| Subnautica (D3D11) | menu | 56 / 56 | 62% / 63% | 2.0 GB |
| SpaceEngine (OpenGL on Zink) | menu; Saturn | 60 / 60; 27 / 27 | 29% / 26%; 51% / 51% | 7.6 / 7.4 GB |
| Teardown (D3D12, vkd3d-proton) | menu; Lee Chemicals sandbox spawn | 34 / 34; 40 / 40 | 37% / 38%; 51% / 48% | 4.9 / 4.7 GB |

No game was slower with TSO and none drew or behaved differently. Where the game is GPU-bound
(Subnautica, SpaceEngine at Saturn, Teardown) or spins a core by design (Geometry Dash) the two are
the same; where the CPU limits, TSO saves CPU (Portal halves it). The native-code cost #11
suspected does not show in the games heaviest in native graphics code (SpaceEngine and Half-Life
through Zink, Teardown through vkd3d-proton, all on KosmicKrisp). Pathologic and White Knuckle were not
measured.

Correctness: `tests/win/mp-litmus.c`, x86-64 and i386 builds, one fresh prefix, alternating the
modes three times: 0 reorderings in all 12 runs (60 to 126 M reads each), each mode in its own
cache folder. The same with the new default (variable unset) against `HADRON_HARDWARE_TSO=0`: 0 in
12 runs, and the i386 build ran about twice as fast with TSO (0.27-0.32 s against 0.56 s).

Coverage: the Wine side (patch 0006) sets the mode in ntdll's unix side at process and thread
start, which 64-bit and WoW64 (32-bit) processes share, and FEX's TSO handler (FEX 0004) keeps FEX
from emitting ordering once the Mach call succeeds; both act only when the variable is exactly `1`.
So `scripts/play` now sets `HADRON_HARDWARE_TSO=1` unless the user set it, and passes it on as
before; `HADRON_HARDWARE_TSO=0` (or any value other than `1`) is the opt-out and keeps FEX's own
`DiskCache`. `tests/mac/test-play-hardware-tso.sh` checks the default, the opt-out, the return to
the default and a user's own `FEX_DISKCACHEPATH`.

Costs: a prefix run in both modes keeps two caches, each up to FEX's 4 GiB per file. Terraria
fills that in each mode, 8 GB in all; most games stay near 100 MB per mode (Among Us, KSP,
Subnautica), Teardown 57 and 27 MB. Every existing prefix starts the TSO cache empty, so each game's
first start after the update translates its code again. Terraria's occasional stall at start
(about one launch in three, after `Microsoft.Xna.Framework.Xact.dll` loads) happened in both modes
and is not TSO's.

## A crashed game stayed "running" in Steam behind Wine's crash dialog (fixed, #146)

**Symptom.** On the 0.4.2 candidate (`d9d7b6a`) on the mini, Half-Life 2: Deathmatch (320, the
64-bit `hl2mp_win64.exe`, D3D9 on mtld3d) quit from its menu after a map left Wine's "Program
Error" dialog ("A program on your system has crashed, but WineDbg was unable to attach to the
process to obtain a backtrace") and a "Wine Debugger" window saying `Can't attach process 0144:
error 998`. Until OK was clicked, winedbg and the prefix's wineserver ran on and Steam showed the
game as running.

**The crash.** Two quits out of two after a local server on dm_lockdown; a quit from the main menu
without a map exits cleanly. The engine unloads its own DLLs on the main thread (`serverbrowser`,
`GameUI`, `server`, `scenefilecache`, `soundemittersystem`, `client`, then `unicode`) and next
executes address 0: `Unhandled page fault on execute access to 0000000000000000`. Whose pointer
it is is open: winedbg could not attach to the x86-64 process (error 998), so there is no
backtrace, and the same quit has not been tried on Windows. Nothing is lost by it; the game has
saved its settings by then. Half-Life Deathmatch: Source (360, `hl1mp_win64.exe`) does the same on the
newer candidate (`114bc65`): the same DLLs unloaded in the same order, then address 0, then the
same dialog. Both are Valve's 64-bit Source multiplayer builds, so it is their shared engine's
shutdown, or Wine under it, not one game's.

**Why the dialog.** winedbg shows it unless `HKCU\Software\Wine\WineDbg\ShowCrashDialog` is 0.
Proton's `loader/wine.inf.in` sets that value in its `[Debugger]` section, and NotProton's run
script set it with `reg add`; Hadron's `steam-run`, which replaced that script, did not carry it
over. On Windows a crashed game's process ends and Windows Error Reporting handles the report.

**Fix** (wine 0091): Proton's line in `wine.inf.in`. `[Debugger]` is part of `BaseInstall`, so a
prefix gets the value when it is made and existing prefixes at the next `wineboot --update`, which
steam-run runs once after every Wine build. `winedbg --auto` still runs on a crash and still writes
what it can to the session log. Tested with the value set in the game's prefix by hand
(`reg add`): the same crash on quit then ended the session at once, with no window, and Steam
showed the game stopped. The patch itself was checked with `git am` on `wine.inf.in`; a runtime
built with it has not been run yet.

## Doki Doki Literature Club flipped between windowed and fullscreen without end: a key's release was lost with its window (fixed, #147)

Pressing F in Doki Doki Literature Club (698780, Ren'Py 6.99 on SDL 2, OpenGL on Zink) on the 0.4.2
release candidate (114bc65, Mac mini M4, macOS 27.2.1, 2026-12-23) seemed not to switch to
fullscreen, and each try added about 1.7 GB of footprint (0.96, 2.2, 3.9, 5.3 GB). Ren'Py's own
`log.txt` showed what happened: 255 OpenGL starts in 26 s, alternating `Fullscreen mode.` and
`Windowed mode.`, 10 to 20 a second. Each switch is a new window and context: Ren'Py's
`set_mode` calls `pygame.display.quit()` and `init()`. The game was switching, all the time.

The cause is in winemac. A key's press reaches Wine, Ren'Py answers it by destroying the window, and
the key's release is lost in one of two places:

- `macdrv_destroy_cocoa_window` discards every event queued for the window, a `KEY_RELEASE` that
  arrived while the thread was busy remaking its display among them;
- a `keyUp` AppKit delivers after the window has closed has no window, or no `WineWindow`, and
  `-[WineApplicationController handleEvent:]` posted a release only through a `WineWindow`.

The key then stays down for wineserver (`GetAsyncKeyState('F')` reads `0x8000` from then on), and
its repeats each look like a new press to SDL, which forgets its keyboard state when its window
goes away (`SDL_SetKeyboardFocus(NULL)`); Ren'Py's keymap ignores only SDL's own repeats. With +key
the session showed one `key press` for F, no `key release`, and the switching went on until the
game was stopped (5.4 GB after 40 s).

`tests/win/gl-mode-toggle.c` switches an OpenGL window the same way: in `key` mode, a captioned
800x600 window or a borderless popup the size of the screen, new window and context on each press
of F, with every key message and the key's async state logged. One press must give one switch and
one key-up. Pressed once through macagent (key down, 30 ms, key up):

| build | key-ups after presses | F after the presses | DDLC after one F |
|---|---|---|---|
| 0.4.1 (622a5fb) | 0 of 1 (the next press read as a repeat) | down | 101 switches in 10 s, 2.7 GB |
| d9d7b6a | not run | | 97 switches in 10 s, 2.4 GB |
| 114bc65 (RC) | 0 of 1 | down | 236 switches in 15 s, 5.4 GB |
| 114bc65 + Wine 0092 | 6 of 6 | up | 6 presses, 6 switches, ends windowed, 1.1 GB |

So it is not a regression: 0.4.1 and d9d7b6a do the same, and earlier sessions had just never
pressed F. A first version of the fix, which sent a window-less release through the frontmost Wine
window, still lost it when the press went from the fullscreen popup back to a window (no Wine window
was on screen yet); the one committed doesn't need a window.

The fix (Wine 0092) keeps a queued `KEY_RELEASE` when the window is destroyed, and notes the event
queue of the thread that had the last key press: a release that comes with no `WineWindow` is posted
there with no window, and win32u sends it to the focus window, as Windows sends a release to
whichever window has the focus. A release for a destroyed window carries its old hwnd, which
wineserver ignores for keyboard input (it uses the focus). The noted queue is retained and let go
when its thread unregisters it (a queue holds global hot keys until it is freed). A review of the
patch (given the code, not this entry) found no race or lifetime problem; it pointed out that queue,
fixed as above, and that a press and its release both still queued when the window goes keep only
the release, a stray key-up that programs ignore. Modifier releases come through `flagsChanged:` on
a window and are not covered when no Wine window is left, as before. With the fix,
Ren'Py's switch shows the 1920x1080 fullscreen at 60 fps and comes back to its 1280x720 window.

Half-Life (70, GoldSrc, Zink) through 114bc65 + 0092, in a copy of its prefix: switching from
fullscreen to windowed in Options > Video remade the window once (no repeated switching), but the
1920x1080 window on the mini's 1920x1080 screen (its caption above the screen, at y -32) stayed
black. Started windowed through 114bc65 itself, the same window is black too, so that is older than
0092; Wine 0093 fixes it (#148). Half-Life also logs the two swapchain failures described below.

Three things seen on the way, all older than this (the third is Half-Life's above, since fixed by #148):

- **Each switch leaks.** `gl-mode-toggle auto 40` (40 switches in 20 s, no key involved) grew from
  about 630 MB to 1,050 MB through 114bc65 + 0092 and from 600 MB to 1,120 MB through 0.4.1: roughly
  10 to 15 MB per window and context made and destroyed, and DDLC grew about 45 MB per switch. With
  the fix that is per press instead of 15 times a second. Where it leaks (Wine's drawables, winemac's
  client views, or Zink's per-layer display targets) is not yet measured.
- **Two `CreateSwapchainKHR failed with VK_ERROR_FORMAT_NOT_SUPPORTED` per OpenGL start** on the
  game's window, followed by a drawable that works (the same two lines in every DDLC session since
  12-13). Kopper creates the swapchain in the format of the EGL config without checking the
  surface's formats, and Mesa 0030 gives every pbuffer visual the window bit, R16G16B16A16_UNORM and
  B5G6R5 among them, which the Metal WSI can't present (it takes BGRA8, RGBA16F and the two 10-bit
  formats). That is a likely reason, not yet read from the driver: which format DDLC's two failing
  drawables ask for is still to be checked (WINEDEBUG=+wgl lists the pixel formats).

## Half-Life windowed at the screen's size was black: winemac's menu bar hiding looped (fixed, #148)

Half-Life (70, GoldSrc on SDL 2, OpenGL on Zink) windowed at 1920x1080 on the mini's 1920x1080
screen showed a black window, started windowed (`-windowed -w 1920 -h 1080`) or switched from
fullscreen in Options > Video; fullscreen and windowed 1280x720 were fine. 114bc65 (the 0.4.2
candidate) showed it, so it is older than 0.4.2's changes.

It is not OpenGL. With `WINEDEBUG=+wgl` the game set up its drawable and swapped twice (at 640x480,
then 1920x1080), and then never again; `sample` of the game showed its Cocoa main thread busy in
`-[NSApplication _setPresentationOptions:]`, called from a window-frame notification inside AppKit's
`-[NSWindow _displayChangedSoAdjustWindows:]`, inside another `_setPresentationOptions` (winemac's
`-[WineApplicationController updateMenuBarHiding]`, through `adjustWindowLevels` from
`-[WineWindow updateFullscreen]`). With `+macdrv,+event` the game's thread handled 3,401
`REASSERT_WINDOW_POSITION` events in about 20 s, for its window and its IME window, and nothing
else. It is the shape of the loop #116 fixed, by another way in.

SDL makes a 640x480 captioned window with its client area at (0,0); Cocoa moves it below the menu
bar, and its title bar in the menu bar's strip hides the menu bar (Wine 0061, #86). SDL then sizes
it so that its client area covers the screen, with the caption above it. That window is
fullscreen by its Cocoa frame, and `updateMenuBarHiding` leaves fullscreen windows out, so the menu
bar comes back; Cocoa re-places the window for the new layout, where it is no longer fullscreen,
and now it counts as reaching into the menu bar (on its Wine frame), which hides the menu bar; Wine
puts the window back, and so on. The function decided on where Wine put a window (`wineFrame`,
because of #116) except for this one test, on the Cocoa frame.

Wine 0093 leaves out a window whose Wine frame has a client area covering a screen
(`wineFrameCoversScreen`), so the decision no longer follows Cocoa's moves. A window that covers the
screen stays fullscreen as before (above the menu bar while the app is active).

`tests/win/gl-window-sizes.c` draws green and a red triangle in a window of a given size and
style; `grow 0 0 20 -4 -30` does what SDL does. The loop shows as `REASSERT_WINDOW_POSITION` with
`WINEDEBUG=+event` (the test keeps drawing through it; Half-Life starves). On the mini, scratch
runtime of 114bc65 with and without 0093's `winemac.so`, started in the desktop session:

| Case | 114bc65 | + 0093 |
|---|---|---|
| `grow 0 0 20 -4 -30` | 3,439 reasserts in 20 s | 5 |
| Half-Life `-windowed -w 1920 -h 1080` | black, 3,401 reasserts, 2 frames | main menu drawn, 4 reasserts |
| Half-Life `-windowed -w 1280 -h 720` | menu | menu |
| Half-Life `-full -w 1920 -h 1080` | menu | menu |
| `caption 1280 720`, `popup 0 0`, `caption 0 0` | drawn | drawn (caption 0 0: 0 reasserts before, too) |

A captioned window created at the screen's size without the 640x480 step (`caption 0 0`) did not
loop on 114bc65 either, so the order matters: the menu bar has to be hidden first.

Seen on the way, left as they were:

- **The two `CreateSwapchainKHR failed with VK_ERROR_FORMAT_NOT_SUPPORTED` at each OpenGL start**
  come from the two windows SDL makes while it probes WGL, which take pixel format 128: 5/6/5 with
  a 16-bit depth buffer (`ChoosePixelFormat` for SDL's defaults), double-buffered, flagged
  `PFD_DRAW_TO_WINDOW`. Kopper makes the swapchain in the config's format without checking the
  surface's, and the Metal WSI takes only BGRA8, RGBA16F and the 10-bit formats. The game window
  takes format 110 (8/8/8/8, depth 24) and works. Two layers give the window bit to every format:
  Mesa 0030 (all of the surfaceless platform's visuals) and win32u's `describe_egl_config`, which
  adds `EGL_WINDOW_BIT` to every config on `EGL_PLATFORM_SURFACELESS_MESA`, where upstream draws a
  window through a framebuffer object. Windows lists no 16-bit window format (#93, NVIDIA and
  software); 16/16/16/16 UNORM was not checked there. Dropping the window bit for formats the
  surface can't present needs both layers and changes which format `ChoosePixelFormat` returns for
  every OpenGL program, so it is left for after 0.4.2. It is not why the window was black.
- A first version of the test, whose window `CreateWindow` kept to 1920x1048 below the menu bar,
  went see-through partway through in three of its first four runs on 114bc65 (after about 7, 10
  and 16 s; screenshots, the desktop behind), once with presenting stopped, twice with the program
  still drawing 60 frames a second; there were 2 reasserts, no loop. It was not seen in the two
  runs after that (114bc65 and + 0093), nor with the window at the screen's size. Not understood,
  not shown to be the menu bar's, and a race until shown otherwise.

## Half-Life's menu ran at 10 fps: each quad drawn ended KosmicKrisp's render pass (fixed, #149)

The library sweep found Half-Life's main menu at 10 fps with 96 ms of GPU time a frame on the mini.
It looked like a cost of the 2x display's 3840×2160 drawable, but the same menu at 1x on a
1920×1080 display took 95 ms as well. The game draws into a 1920×1080 framebuffer with 4x
multisampling (Wine's framebuffer surface for the window).

A Metal System Trace of three seconds: about 3,600 render encoders from the game in 22 command
buffers, one command buffer a frame, so some 160 render passes a frame. Almost every pass took
between 0.5 and 1 ms (0.78 ms on average), and together they make up the 95 ms; the vertex work
was 7 ms a second. That is what loading and storing a 4x multisampled 1920×1080 attachment
costs, once per pass.

Counting where passes end in a local build of Zink and KosmicKrisp (an experiment, not
committed): Zink ends only three a frame (its clears, the framebuffer change and the resolve
blit). The rest end in KosmicKrisp's `cs_get_compute`, which closes the render encoder when a draw
needs compute work first. None of those draws were triangle fans, 8-bit indices, primitive
restart or flat shading, the cases KosmicKrisp unrolls with a compute pass. They were quads:
Zink draws `GL_QUADS` through a geometry shader of its own when the driver has triangle fans and
geometry shaders, and KosmicKrisp runs geometry shaders as compute work before the draw. GoldSrc
draws its menu, text and HUD as quads, one small draw each.

Mesa patch 0105 leaves quads out of the primitive modes Zink reports on KosmicKrisp, so Mesa's
front end turns them into triangle lists, as on every driver without quads, and no quad draw
needs compute work. Half-Life's menu with it: 4.3 ms of GPU time a frame instead of 95, and 60 fps
(the display's rate) instead of 10.

A first version also treated KosmicKrisp as a driver without triangle fans, which took the menu to
3.5 ms. It failed one OpenGL 4.6 conformance test that passes without it,
`pipeline_statistics_query_tests_ARB.functional_primitives_vertices_submitted_and_clipping_input_output_primitives`:
a fan of 7 vertices converted to a list submits 15, and `GL_VERTICES_SUBMITTED` must count 7. Fans
stay native, then, and KosmicKrisp still unrolls each fan draw with a compute pass that ends the
render pass; a game that draws many fans pays for that until KosmicKrisp unrolls fans without
compute work (the indices of a fan drawn without an index buffer are known on the CPU).

The OpenGL suites on the mini with it match the release candidate's: OpenGL 4.6 15,303 pass and
the 2 known failures, 4.2 (compatibility) 10,954, ES 3.1 35,078, ES 3 42,494 with its 5 warnings.

Cost: the conversion of quads runs on the CPU, in the front end, as on every driver without them.
Lines with stipple or smoothing, edge flags and wide points still take Zink's geometry shader on
KosmicKrisp, with the same cost per draw.

## Terraria stalled at start: FEX counted reserved memory as code and deadlocked on itself in its decoder (fixed, #150)

Terraria (105600, XNA under Wine Mono, 32-bit) stopped at start in about half of all cold launches
on the 0.4.2 release candidate (`069d535`, Mac mini M4): no window, 0% CPU, its log ending after
`Microsoft.Xna.Framework.Xact.dll` loaded (#143 has the first reports). `sample` showed the main
thread, FEX's disk cache writer and Mono's SGen worker in `NtWaitForAlertByThreadId` and nothing
suspended; the last two are idle there in a good start too.

Neither `sample` nor winedbg (its attach failed with error 998) shows the Windows side of a WoW64
thread, and suspending the main thread to read its context never returned. A small ARM64 program
(`stackdump64`, scratch, not committed) read each thread's state without suspending it: Wine's
syscall frame at TEB+0x378, the 64-bit stack above it, and the x86 context in the WoW64 CPU area.
In every stall read this way the main thread was inside FEX, not in the game:

    CompileBlock -> CompileCode -> GenerateIR -> Decoder::DecodeLoop
      -> access violation, read, at 0x26280000 (or 0x26570000)
      -> Wow64PrepareForException -> BTCpuResetToConsistentStateImpl (takes ThreadCreationMutex)
      -> InvalidationTracker::HandleRWXAccessViolation -> CodeInvalidationMutex.lock() -> WaitOnAddress

`CompileBlock` holds `CodeInvalidationMutex` shared while it decodes. The decoder read a byte of guest
code on a page that could not be read, and FEX's fault handler took the read for a write to a page
it had write-protected for self-modifying code detection, since the address lay in a range it
tracks as writable and executable. It then waited for the same mutex exclusively, which this thread
holds: a deadlock on itself, and with `ThreadCreationMutex` held, every other thread that touches
memory waits behind it. The fault address was a 64 KB boundary each time, the start of the next
allocation after a block of code.

FEX learns which ranges hold code from the memory notifications. `BTCpuNotifyMemoryAlloc` recorded an
allocation's protection whether it was committed or only reserved, so `VirtualAlloc(MEM_RESERVE,
PAGE_EXECUTE_READWRITE)` made the whole reservation executable and writable to FEX although none of
it can be touched until it is committed. The decoder, following both ways of a conditional branch,
checks that a page is executable before reading from it; for a reserved page FEX said yes.

`tests/win/reserved-code-neighbour.c` does that alone: it reserves 128 KB, commits the first 64 KB,
and runs `test ecx, ecx; jnz` back into the committed part from the last four bytes, so that the
never-taken fall-through is the first reserved page. On Windows the call returns.

| Build | reserved `PAGE_EXECUTE_READWRITE` | reserved `PAGE_EXECUTE_READ` | reserved `PAGE_NOACCESS` |
|---|---|---|---|
| 0.4.2 RC (`069d535`), 32-bit | hangs | crashes (exit 5) | returns |
| with FEX 0015, 32-bit | returns | returns | returns |
| 0.4.2 RC (`069d535`), 64-bit (ARM64EC) | hangs | crashes (exit 5) | returns |
| with FEX 0015, 64-bit (ARM64EC) | returns | returns | returns |

FEX 0015 is upstream FEX's ba800514b2 ("wow64/arm64ec: Stop tracking reserve only allocations",
2026-11-17), picked back: a notification for a reservation without `MEM_COMMIT` no longer adds
anything, in the WoW64 and ARM64EC frontends; the later commit, with its protection, does. Upstream
made it to save work; here it is what keeps the decoder off reserved pages.

Cold Terraria starts through the Steam launch path (fresh clones of the game's prefix, so each
starts its own wineserver, `HADRON_GPU_TRIPWIRE=1`), alternating, the base being a clone of the
installed runtime and the fix the same clone with FEX 0015 (12 pairs, alternating which went first):

| Build | Cold starts | Stalled |
|---|---|---|
| 0.4.2 RC (`069d535`) | 12 | 4 |
| with FEX 0015 | 12 | 0 |

Before the pairs, 15 more cold starts on the base stalled 7 times. Eight stalls were read with
`stackdump64` once it could find FEX's frames; all eight had that stack, and the seven whose exception
record it printed had faulted at one of the same two addresses. Each start with the fix presented
frames (`present_composited` in its log).

Why it hit cold starts more than warm ones (#143) is not known; where Mono's allocations land
depends on what ran before.

The test programs of the same area give the same results with FEX 0015 as without it:
`suspend-alloc-race` (32- and 64-bit), `smc-rewrite`, `smc-hook-race`, `exec-section-view` (32 and
64), `writecopy-image`, `-race`, `-random`, `-file-view` and `-replies`, and the Mono GC stress test
of #143 with a 64 KB nursery.

Cost: none; one compare per allocation notification. Still possible: the fault handler treats any
access violation in a writable executable range as a write, so a read fault there while compiling
(code memory decommitted or freed by another thread while it is being compiled) would still
deadlock the same way; checking the access type in `HandleRWXAccessViolation` would turn that into
a crash, which is what Windows would give for the same program anyway.

## Luma Island ran out of memory loading a save: one command buffer had too many encoders (fixed, #151)

Reported, with the allocation loop found, in issue #285. A Direct3D 11 program may record any number
of passes between two flushes. DXMT (0.4.2) puts them all in one Metal command buffer, and three
things break on the way up. Measured with `tests/win/d3d11-many-passes.c` and with a plain Metal
program, on an M4 Mac mini with 16 GB, macOS 27.3.1:

| In one command buffer | What happens |
|---|---|
| more than 32,768 occlusion results | the rest are not counted: 60,000 draws of 16 pixels gave 524,288 samples, not 960,000 |
| about 34,000 to 36,000 render passes | Metal refuses the command buffer with `kIOGPUCommandBufferCallbackErrorOutOfMemory` and all its work is lost; textures read back as zero |
| 131,072 encoders of any kind | `allocate_cpu_heap` is asked for 1 MB of pointers, which no 1 MB chunk can hold, and allocates chunks without end |

**The refusal is by count, not by memory in use.** In the plain Metal program the largest command
buffer that ran had 36,578 render passes, the same with one or eight draws in a pass, with 4x4 or
1024x1024 targets, with up to 64 fences and with 200 resources. It had 35,645 with four color
attachments, 34,473 with eight, and 33,916 with eight, depth, stencil and a visibility buffer. That
fits a limit of 64 MB on the records Metal keeps for a command buffer, 1,834 to 1,979 bytes a pass
(inferred from the counts). 99,999 blit or compute encoders ran. Several command buffers in flight
do not add up: four of 30,000 passes ran. Metal's validation layer reports the error and nothing else.
After a refusal every later command buffer of the process failed the same way for as long as it was
watched (1.5 s), also on a new queue, so a game does not recover.

**An occlusion query that ends after a flush, with nothing drawn since, never finished** in 0.4.2
(Begin, Draw, Flush, End, GetData). DXMT read results only for a command buffer that had some.
Splitting command buffers would have made that common.

**The fix** (DXMT 0006 to 0008, downstream only). An allocation larger than a chunk gets its own
block. A pending query always gets its command buffer's results. And the encoding thread commits after
every 8,192 encoders and goes on in a new Metal command buffer. It does so between two passes, below
the contexts, so a deferred list is covered like the immediate context, and the sequence number that
maps, events and resource lifetimes wait for stays one per chunk.

The test alternates clears, chained draws that read each other's output, blended draws and draws to
64 textures, on the immediate context, in one deferred list and in lists of 1,000, with a readback,
an occlusion query and a timestamp. Same Mac, each case in a process of its own:

| Passes | 0.4.2 | with the fix |
|---|---|---|
| 1,000, 20,000 | right, but for the query that ends after a flush | right |
| 40,000 | lost (immediate, 64-bit; the others not run) | right |
| 60,000 | all 24 cases wrong | right |
| 140,000, 200,000 | not run: see below | right |

With the fix all 144 cases are right, 32- and 64-bit. 200,000 passes take 8 to 9 s, 0.7 s when they
merge, at a footprint of 0.8 to 2.1 GB, which grows in step with the count or slower: a chunk's commands and
argument buffers still live until it is done.

**Why 8,192.** It is a quarter of the lowest limit above. It also bounds the loop in `flushCommands`
that looks for passes to merge, which compares every encoder with every later one when none depend on
each other. Time per frame by limit, in ms, two runs each in opposite order:

| Passes in a frame | 0.4.2 | 256 | 1,024 | 8,192 | 16,384 | 30,000 |
|---|---|---|---|---|---|---|
| 200 | 1.58, 1.69 | 1.92, 1.69 | 1.69, 1.58 | 1.59, 1.61 | 1.69, 1.61 | 1.69, 1.90 |
| 2,000 | 16.3, 16.3 | 17.3, 17.4 | 17.0, 16.0 | 16.1, 16.5 | 17.0, 16.3 | 16.7, 16.9 |
| 20,000 | 849, 841 | 831, 832 | 838, 796 | 815, 823 | 877, 832 | 882, 885 |
| 20,000, a texture each | 880, 883 | 836, 837 | 844, 803 | 831, 862 | 907, 870 | 916, 921 |

Runs differ by about 5%, so 1,024 to 8,192 are alike (2,048 and 4,096 were measured too). 256 costs 6%
in a frame of 2,000 passes, and 16,384 and up gain nothing. Frames below the limit are not split at
all. `d3d11gs` and `d3d11vfmt` print the same with and without the fix, 32- and 64-bit.

Games, 0.4.2 and the fixed DXMT in the same scene, 5 to 6 minutes each (M4 mini, macOS 27.2.1):
Among Us (menu, 59.5 fps, 1.1 GB), Subnautica (menu and settings, 55.2 fps, 1.7 GB, window and
fullscreen) and Kerbal Space Program (launch pad, 60.0 fps, 4.4 to 4.5 GB) look and run the same.
None of them has enough passes in a frame to be split.

Not tested: Luma Island, a split in a program that presents, other GPUs.

**The unfixed build took a Mac down.** At 140,000 passes the test reached 30 GB on a 16 GB Mac, which
panicked ("watchdog timeout: no checkins from watchdogd in 93 seconds") and rebooted. The test had
limits of 3 GB and 60 s on a thread of its own, and neither stopped it. Why is not known. Bounded
stand-ins (up to 450,000 blocks of 1 MB from a time-critical thread, and the test itself on 0.4.2 with
lower limits) were all stopped by them, though 700 MB more was allocated between the decision to stop and the
end of the process. A limit inside the process that runs away is not one to rely on: use a watchdog
outside it, by physical footprint. The test now tries 60,000 passes first and goes no higher if they
are lost.

## A chain of more than 255 ifs did not compile: Metal stops at 256 nested braces (fixed, #152, issue #287)

Reported with its cause in issue #287: Tempest Rising (1486920) is black with Direct3D 12 on 0.4.2, and
its log has `bracket nesting level exceeded maximum of 256` for a compute shader with 257 `if`s, each
inside the one before. Metal's front end (Xcode 27.3, 32023.928) counts braces and parentheses apart
and stops at more than 256 open ones of either kind. KosmicKrisp's `nir_to_msl` writes one brace
for each if and loop around a piece of code, and one for the function.

Early exits do the same. NIR has no return inside a shader, so `if (a) return; if (b) return; ...`
becomes an if around all that follows, once for each return: 260 of them in a row, which a programmer sees
as flat code, failed like 260 nested ifs. Which of the two Tempest Rising's shader has in its DXIL is
not known.

**The fix** (Mesa 0106). If a shader would go past 250 braces, an if from level 48 on that does not fit
in the levels left is written without nesting. Its condition goes into a bool, and what it holds
follows in blocks side by side:

    bool guard0 = (t5);               // if (t5) {
    if (guard0) { ... }               //    ...
    bool guard1 = guard0 && (t9);     //    if (t9) {
    if (guard1) { ... }               //       ... }
    if (guard0) { ... }               //    ... }

Only ifs are taken apart, never loops, so `break` and `continue` mean what they did. Only as many
levels are as it takes: in a chain of 257 that is about ten, and the rest stays nested.

`tests/mac/vk-deep-control-flow.py` makes compute shaders with a chain of ifs in the then side, in the
else side or in both, of early returns, and with loops in the chain that break, continue and return; it
runs the same program itself and compares 64 invocations that go down to different levels. M4 mini,
macOS 27.3.1:

| Levels | 0.4.2 | with 0106 |
|---|---|---|
| 40 and 200, 5 shapes | 10 of 10 right | 10 of 10 right |
| 260 to 700, 28 cases | none compiles | 28 of 28 right |

**What flat code costs.** Nested is better where it fits. The same shaders of 200 levels, forced flat
from level 48 with a limit of 60, took 420 ms to compile against 45 ms and 1.9 ms to run against 1.5
(ifs only), and 2.5 s against 0.13 s and 42 ms against 9.8 ms (with loops). That is why the
limit is 250 and not lower. Compile time grows fast with what has to be flat: 65 to 180 ms at 260
levels, 0.4 to 3.6 s at 400, and about a minute at 700 levels with six loops.

**Other shaders are written as before**: the flat form is only reached past 250. The Metal source
of 1,395 CTS tests (10,578 shaders) is the same to the byte with and without the patch.

**Still open:** loops inside loops. Each needs its brace, and the if around it another, so about 250
loops directly inside each other, or 110 to 150 with an if around each, is the most that compiles;
past that the error is the old one. SPIR-V allows 1,023 levels.

**Other limits of the kind**, tried with Metal's compiler alone: 5,000 `else if`s in a row, 300 ifs without
braces and an array of 65,536 constants compile. Parentheses have the same limit of 256, but `nir_to_msl`
writes each instruction as a statement of its own, so an expression nests a handful whatever the shader.

**CTS**, M4 mini, compared with 0.4.2 by test name:
Neither list has a test with another result: 19,115 passes and 1,224 skips of 20,339 for control flow
(`spirv_assembly`, `reconvergence`, `graphicsfuzz`, `glsl` loops, switch, conditionals, functions), 21,520 passes,
5,986 skips and 3 failures of 27,509 for arithmetic and float controls. The 3 are
`float_controls.fp32.input_args.sin_denorm_flush_to_zero*`, known on the M4 (conformance.md).

Not tested: Tempest Rising itself, M1 to M3 and M5, deep chains in vertex and fragment shaders (the code is
the same for all stages).

## The sign of zero was lost in shaders that ask for it: Metal's pragma misses unary minus, and "relaxed" ignores it (fixed, #153)

KosmicKrisp compiles its Metal source in fast math mode and puts `#pragma METAL fp math_mode(...)` around
the instructions that need more. Does that hold? `tests/mac/vk-signed-zero.py` computes 41 expressions
where the sign of a zero, an infinity or a NaN decides the result, in 32 and 16 bits, with
`SignedZeroInfNanPreserve` (without and with `NoContraction`) and with `shader_float_controls2` and no fast
math allowed; that last one has 19 more, for library functions. With that execution mode a Vulkan driver may
not ignore NaNs, infinities or the sign of zero in a negation, addition, subtraction, multiplication,
division or comparison (specification, "Precision and Operation of SPIR-V Instructions"). vkd3d-proton asks for the mode in every Direct3D 12 shader when the driver has it, which
KosmicKrisp does.

| Wrong on 0.4.2 (M4, macOS 27.3.1) | Result | Right |
|---|---|---|
| `-(a - b)` for a = b, `-(a + b)` for a = -b | 0.0 | -0.0 |
| `1 / -(a - b)` for a = b | +inf | -inf |
| `a + 0.0` for a = -0.0, also where a is a product or a quotient (not with `NoContraction`) | -0.0 | 0.0 |
| `0.0 - a` for a = 0.0 (not with `NoContraction`) | -0.0 | 0.0 |

46 of the 284 values were wrong, most of them these in their six variants. Infinities and NaNs were right everywhere, library functions included.

**Cause 1, a bug in Metal's compiler.** The specification (4.1, section 1.6.3) says that the pragma
selects the semantics for a section of source code, and that safe "disables unsafe floating-point
optimizations by preventing the compiler from making any transformations that might affect the results".
The compiler (Xcode 27.3, 32023.928) marks `a + b` as it should, but a unary minus stays `fneg fast` in its
output under any pragma, which allows turning `-(a - b)` into `b - a`. No driver is needed to see it:
`tools/metal-probes/negate-zero.m` computes `-(a - b)` for a = b in plain Metal.

| Library's `mathMode`, pragma | `-x` | `-0.0 - x` | sign bit flipped |
|---|---|---|---|
| fast, safe (what KosmicKrisp does) | **0.0** | -0.0 | -0.0 |
| relaxed, safe | **0.0** | -0.0 | -0.0 |
| safe, none | -0.0 | -0.0 | -0.0 |
| fast, none | 0.0 | 0.0 | -0.0 |

Calls to Metal's library (`floor`, `sin`, `fma`, ...) stay `fast` under the pragma too. That gave no wrong
value in the cases tried. Not reported to Apple.

**Cause 2, ours.** What may be contracted or reassociated ran under the relaxed mode, which the same
section documents as honouring infinities and NaNs but not the sign of zero.

**The fix** (Mesa 0107), for instructions that ask only. A negation is written `-0.0 - x`, which compiles to a plain `fneg`. Instructions that must keep the sign of zero use the safe
mode plus `fp contract(fast)`, so a multiplication and an addition still fuse. All 284 values are right.

**Divisions stay relaxed.** A safe division is correctly rounded; Vulkan asks for 2.5 ULP. In a lighting
shader with ten normalisations and divisions per step (64 x 2,000 threads, 200 steps), with the execution
mode as vkd3d-proton sets it:

| | GPU time |
|---|---|
| 0.4.2 | 3.55 to 3.60 ms |
| everything safe, which is also what the library's `mathMode` would do | 9.2 ms |
| all but divisions safe (0107) | 3.62 to 3.72 ms |

By the documentation a relaxed division could still lose a sign. None of the 13 cases with one does now.
Eight large shaders of 40 such steps without a loop took as long to compile as before (326 to 354 ms,
before 335 to 362) and to run (1.41 ms, before 1.40, medians).

**Not a bug:** `a - a` is 0.0 and not NaN for an infinite a without `NoContraction`. Mesa's
shared optimiser does that on purpose where a shader allows algebraic transformations; the test
leaves it out there.

**Other shaders.** Of the 10,578 Metal shaders of 1,395 CTS tests, the 9,922 without a `math_mode` pragma
are the same to the byte, and 530 of the other 656 changed. Some of those come from ordinary GLSL that asks for nothing:
NIR puts the signed zero flag on a few instructions itself, nearly always `b ? 1.0 : 0.0`, which now
has the safe pragma in place of the relaxed one and is the same selection either way.

**CTS**, M4 mini, compared with 0.4.2 by test name:
Neither list has a test with another result: 19,115 passes and 1,224 skips of 20,339 for control flow
(`spirv_assembly`, `reconvergence`, `graphicsfuzz`, `glsl` loops, switch, conditionals, functions), 21,520 passes,
5,986 skips and 3 failures of 27,509 for arithmetic and float controls. The 3 are
`float_controls.fp32.input_args.sin_denorm_flush_to_zero*`, known on the M4 (conformance.md).

Not tested: a game (none is known to show a wrong picture from this), other GPUs, Metal compilers other than
27.3's.
