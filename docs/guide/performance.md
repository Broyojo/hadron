# Performance and display

## What to expect

Little in Hadron has been optimised yet. Some games run at the display's refresh rate; others are
held back by translating the game's x86 code to Arm, which costs CPU time (Teardown's frame rate
is limited that way). The [list of games tried](https://github.com/Broyojo/hadron/blob/main/docs/test-games.md)
gives numbers where they were measured, and [HadronDB](https://hadrondb.com) collects how games
run for others.

- **The first start is slow.** A game's first launch makes its prefix and compiles its shaders.
  Later launches reuse both. The first launch after a Hadron update compiles shaders again.
- **To see the frame rate**, turn on **Metal HUD** on the game's
  [Compatibility page](./steam-games#the-compatibility-page), or add `MTL_HUD_ENABLED=1` to its
  launch options.
- **Tearing, or the frame rate locked to the display:** `HADRON_VSYNC=on` or `off` overrides the
  game's vsync choice for Direct3D 9 to 11 games ([Settings](./settings#display-and-frame-pacing)).

## Retina mode

On a Mac whose main display is a Retina display (see [External displays](#external-displays) for
other displays), games see it at its real pixels, as Windows shows a high-density display: the
built-in panel of a MacBook Pro is 3024×1964 to a game, not 1512×982. Since Hadron 0.4.2 it is
also at the scaling Windows gives such a panel, **200% (192 DPI)**, so programs come out at the
size they would on a Windows laptop:

- **Programs that support high DPI**, most games made with Unity, Unreal or another current
  engine, see the real pixels and 192 DPI. They draw sharp, and size their menus for the scaling.
- **Programs that don't**, many older games, launchers and installers, see a desktop of half the
  size (1512×982) and are enlarged 2× by Hadron, as Windows enlarges them: the right size, a little
  soft. Before 0.4.2 they came out half size, with tiny text.
- **A game in exclusive fullscreen** (Direct3D 9, 10 or 11) gets exactly the resolution it picks,
  up to the full 3024×1964. As on Windows, a game that doesn't support high DPI is treated as if
  it did from then on, and Windows and Hadron remember that for later launches, so its windowed
  and borderless modes then get the real pixels too.
- **A resolution a game sets without Direct3D's fullscreen** (many OpenGL and older games) is
  scaled for programs that don't support high DPI, as Windows scales it: 175% at 1920×1080, 150% at
  1440×900, 100% at 1280×720 and below.

So an older game is sharpest in its own **fullscreen** mode. In windowed or borderless mode at the
desktop's size it draws at 1512×982 and is enlarged, as it would be on Windows at 200%, until it
has been fullscreen once.

A game that draws at the full resolution draws four times as many pixels as at 1512×982, which can
cost frame rate. To trade sharpness for speed:

- **Pick a lower resolution in the game's own settings**, such as 1512×982 (half the size each
  way) or lower.
- For **Direct3D 10 and 11 games**, combine a lower resolution with
  [MetalFX upscaling](#metalfx-upscaling).

### Changing the scaling

Hadron sets no scaling, and Wine then takes 200% in Retina mode with a scale of its own for each
resolution, as Windows' **Scale** setting in Display settings does. Setting Wine's `LogPixels`, a
DWORD under `HKEY_CURRENT_USER\Control Panel\Desktop` in a prefix's registry (192 for 200%, 144
for 150%, 96 for 100%), is Windows' custom scaling: that scale for every resolution. Only change a
prefix's registry while nothing is running in it.

A game that has been in exclusive fullscreen is listed under
`HKEY_CURRENT_USER\Software\Microsoft\Windows NT\CurrentVersion\AppCompatFlags\Layers` with
the value `HIGHDPIAWARE`, by its full path, as on Windows. Deleting that value makes it start
without high DPI support again, until its next exclusive fullscreen.

### Turning Retina mode off

Retina mode is Wine's `RetinaMode` setting, a string value under
`HKEY_CURRENT_USER\Software\Wine\Mac Driver` in a prefix's registry. Without it, Retina mode
is on when the main display is a Retina display. `RetinaMode` set to `n`
gives that prefix's programs the display in points again, at 96 DPI, and `y` turns it on whatever
the display. It is for comparing, when
looking into a problem, not for everyday use. Every process in a prefix has to agree on it, which
is why it is a setting of the prefix (one per Steam game, in `steamapps/compatdata/<app id>/pfx`,
and one for all [programs outside Steam](./windows-programs#the-shared-programs-prefix)) and not a
launch option.

## Resolution and fullscreen

Hadron never changes your display's mode. A game sees modes up to the size of each display's
desktop, and when it picks one, the change succeeds at once and the display stays as it was; the
game's window covers the display and its picture is scaled up to it. Native Mac games work the same
way. Old games that set brightness through gamma ramps get no effect from it, as under Proton.

Fullscreen is a borderless window over the display, not a separate full-screen Space.

A resolution of another shape than the screen's, such as 16:9 on a MacBook's taller panel, is
scaled to fit with black bars, as on Windows.

### External displays

With an external display, games open on the main display (the one with the menu bar), and moving a
running game to another display is unreliable. Other displays stay on while a game is fullscreen.

Retina mode is on when the main display is a Retina one, with two pixels to a point, as a
MacBook's panel and most 4K and 5K monitors are at their default size; a main display macOS shows at
one pixel per point, such as a 1080p or 1440p monitor, is offered at its own pixels and at 100%
(96 DPI). Retina mode then applies to every display alike: with a MacBook as the main display, a
1080p monitor beside it is offered at twice its pixels and macOS scales the picture down, and with
the 1080p monitor as the main display, the MacBook's panel is offered in points. A 4K monitor at a
scaled size such as "looks like 2560×1440" is offered at the size macOS draws it at (5120×2880)
rather than its panel's. Giving each display its own pixels and scaling, as Windows does, is
planned. Before 0.4.2, Retina mode was on whatever the main display was, and a game on a 1080p
main display drew four times its pixels.

## MetalFX upscaling

For **Direct3D 10 and 11 games** (those that run on DXMT), Hadron can upscale with Apple's MetalFX.
The game renders at the resolution it is set to, and MetalFX scales the picture up by a factor you
choose, so a game set to 1512×982 with **2x** is shown at 3024×1964.

Turn it on from the game's **Properties → Compatibility** page with the **MetalFX Upscaling** menu
(Off, 1.5x, 1.72x, 2x, 3x), or with launch options:

```
DXMT_METALFX_SPATIAL_SWAPCHAIN=1 DXMT_CONFIG=d3d11.metalSpatialUpscaleFactor=2.0
```

Then lower the resolution in the game's own settings by the same factor. These settings are
DXMT's, so they do nothing for Direct3D 9, Direct3D 12, Vulkan or OpenGL games. If the Mac's GPU cannot run the MetalFX scaler,
the game runs without it.

## Game Mode

macOS Game Mode does not turn on for Hadron's games yet. Hadron declares each game to macOS as a
game, but that is not enough: macOS does not see the game's process as an app it started, and
Hadron's fullscreen is not a full-screen Space, which is likely what macOS looks for. This is an
open problem
([findings #44](https://github.com/Broyojo/hadron/blob/main/docs/findings.md#game-mode-never-sees-a-hadron-game-44-open)).
