# Midnight Club: Los Angeles — native Linux

<a href="https://recomplauncher.com"><picture><source media="(prefers-color-scheme: dark)" srcset="https://recomplauncher.com/assets/press/launcher/badge-light.svg"><img alt="Get it on RecompLauncher" src="https://recomplauncher.com/assets/press/launcher/badge-dark.svg" height="48"></picture></a>

A native Linux build of the Xbox 360 game, made with the
[ReXGlue](https://github.com/hasenfuss/rexglue-sdk) recompiler from
[Renan Queiroz's mcla-recomp](https://github.com/RenanQueiroz/mcla-recomp).
No emulator is involved: the recompiled code runs as an ordinary 64-bit Linux
program.

**No game data is included.** The setup copies the files from your own disc
image into this folder. Keep and use only a copy you own.

## What you need

- A 64-bit x86 Linux PC, glibc 2.35 or newer (Ubuntu 22.04, Debian 12,
  SteamOS 3 and newer all qualify).
- A Vulkan 1.3 graphics card and driver.
- Your own copy of **Midnight Club: Los Angeles** for Xbox 360, as a disc
  image (`.iso`). The Complete Edition is the one this build is tuned for.
- About 13 GB free while setting up (6.2 GB for the game files).

## Setting up

### With RecompLauncher

Add the game from the catalog and press **Easy Setup**, then pick your disc
image. The setup copies the 13 game files out of the image, reports its
progress, and leaves the install ready to play.

### By hand

```sh
tar xzf MidnightClubLA-Linux-x64.tar.gz -C ~/Games/MCLA
cd ~/Games/MCLA
./mcla --prepare --game=/path/to/Midnight\ Club\ LA.iso
./mcla
```

The second command can be run again at any time; it starts the game. Data is
found relative to the program, so the folder can be moved after setup.

## Settings

The game's own settings menu and RecompLauncher's settings both edit
`mcla.toml` in this folder. Display options include fullscreen, a 720p to
2160p render scale, 16:9 or 21:9, vsync, a 30/60/120/uncapped frame cap,
sRGB or HDTV gamma, anisotropic filtering and Xbox or PlayStation prompts.

The bundled `shaderpack/` holds pipeline descriptions only (no game data); the
game rebuilds them from your own files at start, so the first drive does not
compile shaders on the fly. The game draws at 720p, the console's resolution.
On a high-DPI display the original game's dithered foliage and distant
billboards are more visible when that picture is scaled up; raise the render
scale to 1440p to sharpen the distance. On an integrated Radeon 780M, 720p runs
at about 30-35 FPS and 1440p at about 25 FPS, so the default stays at 720p.

Saves, caches and logs stay under the game's data folder (in RecompLauncher,
the game's own data folder; by hand, `recompdata/` beside `mcla`).

## Updating

RecompLauncher updates the build when this project publishes a release. The
release workflow rebuilds automatically when the original port publishes a
new commit, so improvements to the recompiler and the port arrive here too.
Updates replace the program files; the game files you extracted and your saves
are kept.

## Controls

Keyboard and mouse controller emulation is on by default (`mnk_mode = true`), so
the game is playable without a controller:

- **Return** or **X**: Start; **Space** or **;**: A; **Backspace** or **'**: B;
  **L**: X; **P**: Y
- **W A S D**: left stick; **arrow keys**: right stick
- **Q** / **I** and **E** / **O**: left and right triggers; **1** / **3**:
  bumpers
- **Z** or **Tab**: Back; **F**: left stick press; **K**: right stick press
- **Shift + arrow keys**: D-pad
- Set `mnk_mouse = true` in `mcla.toml` to steer the right stick with the mouse.

Xbox-compatible controllers (XInput-style) over SDL work at the same time.
Connect the pad before starting for the right button prompts, or force
Xbox/PlayStation prompts in the settings.

The first launch can sit on a black screen for about 10-20 seconds (a little
longer while the shader cache is empty) as the game loads the city and compiles
shaders. Wait for the title screen, then press **Return** (Start) or **Space**
(A). The default `mcla_intro = "fast"` skips through the start-up logos quickly.

## Credits and licences

- Recompilation toolkit: [ReXGlue SDK](https://github.com/hasenfuss/rexglue-sdk)
  (MIT).
- Port: [RenanQueiroz/mcla-recomp](https://github.com/RenanQueiroz/mcla-recomp),
  following [holdmysocks/mcla-recomp](https://github.com/holdmysocks/mcla-recomp)
  (GPL-3.0-or-later).
- This Linux packaging is GPL-3.0-or-later. The source, including the build
  scripts and the exact patches, is at
  <https://github.com/Swordberry/mcla-recomp-linux>.
- Midnight Club: Los Angeles is a trademark of Take-Two Interactive. This is
  an unofficial fan project, not endorsed by or affiliated with Rockstar
  Games or Take-Two.

Third-party notices travel with this build in `THIRD-PARTY-NOTICES.md`.
