# Smash Melee VitaGXM — PS Vita Port

A **PlayStation Vita** native port of **Super Smash Bros. Melee (NTSC-U 1.02)**
powered by [**VitaGXM**](https://github.com/hypnomalice/VitaGXM), developed on
the [`vita-port` branch](https://github.com/hypnomalice/melee-vitagxm/tree/vita-port)
and forked from [zm2283145/melee-Vita](https://github.com/zm2283145/melee-Vita).

This is not an emulator. The decompiled game code from
[doldecomp/melee](https://github.com/doldecomp/melee) and
[melee-pc](https://github.com/999sian/melee-pc) is compiled natively for the
PS Vita's ARM Cortex-A9 CPU, with GameCube platform services replaced by native
Vita input, disc access, audio, saves, hardware JPEG movie playback, and a
native `sceGxm` renderer built on `VitaGXM`.

**This port is experimental.** Expect performance variations, visual or audio
issues, and possible crashes while work is ongoing. Back up your saves before
trying a new build.

You need your own legally obtained, **uncompressed** Melee NTSC-U 1.02 disc
image (`GALE01`), named `GALE01.iso`. Other regions, revisions, and compressed
RVZ/CISO images are not supported. No game data or proprietary console module
is distributed with this project, and you do not need a disc image to compile.

---

## What's Changed & Added in This Fork

- **Pure-MIT `VitaGXM` Renderer (Zero `libvita2d`):** Replaced `libvita2d` and
  the `--wrap=sceGxmBeginScene` / `--wrap=sceGxmCreateRenderTarget` linker
  hacks with [**VitaGXM**](https://github.com/hypnomalice/VitaGXM) through
  [`vgxm_bridge.c`](platforms/vita/game/vgxm_bridge.c) (32 MiB CDRAM pool,
  16 MiB LPDDR pool, explicit depth `FORCE_STORE` / `FORCE_LOAD` scene control,
  precompiled pure-MIT 2D pipelines, thread-safe GPU memory/frame locking, and
  removal of the redundant fullscreen black clear quad before internal-resolution
  upscaling).
- **Fast Cached Shader Uniforms:** Pre-resolved uniform buffer offsets and
  direct `memcpy` writes in [`gx_render.c`](platforms/vita/game/gx_render.c),
  eliminating per-draw `sceGxmSetUniformDataF` driver overhead and repeated
  fragment parameter scans.
- **Optional `libshacccg.suprx`:** Runtime shader compilation via `vitaShaRK`
  is now optional. If `ur0:data/libshacccg.suprx` is not installed, the GPU
  renderer still boots directly from the bundled precompiled shader cache
  (`app0:shadercache/warm5.bin`, 2,588 `.gxp` shaders). Installing
  `libshacccg.suprx` remains optional for compiling newly encountered shaders
  on demand.
- **True Native 16:9 Gameplay + Clean 4:3 Menu Pillarboxing:** Fixed widescreen
  stretching on non-widescreen scenes in
  [`widescreen.c`](platforms/vita/game/widescreen.c). Supported gameplay modes
  (`VS`, `Sudden Death`, `Training`) render in native 16:9 with widened camera
  projections, while title screens, menus, character/stage select, and results
  render cleanly pillarboxed at Melee's native 73:60 aspect ratio with crisp
  960×544 borders.
- **GameCube-Calibrated Analog Sticks & Ergonomic Defaults:**
  - Calibrated Vita's short-throw analog sticks onto GameCube's exact `[0, 80]`
    radius (`10.0` main / `14.0` C-stick deadzone, `110.0` outer saturation,
    1:1 linear response) with `PADClamp` / `PADClampCircle` support in
    [`pad_stick.h`](platforms/vita/game/pad_stick.h) so tilts, dash-dancing,
    cardinals, and diagonals behave like a GameCube controller.
  - Updated default Vita bindings to a GameCube-inspired layout (attack,
    special, jump, grab/light-shield on `L`, hard shield on `R`), saved
    independently to `ux0:data/melee/control-settings-vitagxm.bin` so upstream
    bindings are untouched.
- **Full Vita Clocks at Startup:** Requests `444 MHz ARM` / `222 MHz Bus` /
  `222 MHz GPU` / `166 MHz Xbar` on boot in
  [`main.c`](platforms/vita/game/main.c).
- **Side-by-Side Install & Parallel WSL Build Pipeline:** Uses Title ID
  **`MLVGXM001`** (**Smash Melee VitaGXM**) so it can be installed alongside
  upstream `MLVITA002` while sharing `ux0:data/melee/GALE01.iso` and saves.
  Adds [`platforms/vita/build-wsl.sh`](platforms/vita/build-wsl.sh) for fast
  parallel Linux/WSL builds and host unit tests.

---

## Requirements

- A homebrew-enabled PS Vita with HENkaku/taiHEN and **Enable Unsafe
  Homebrew** turned on, plus
  [VitaShell](https://github.com/TheOfficialFloW/VitaShell) to install VPKs and
  copy files.
- Your `GALE01.iso`, plus free space on `ux0:` for the image (1,459,978,240
  bytes, about 1.36 GiB), the app, saves, and shader cache.
- *(Optional)* The Vita runtime shader compiler **`libshacccg.suprx`** at
  **`ur0:data/libshacccg.suprx`**. Not required to boot or play using the
  bundled precompiled shader cache, but recommended if you want uncached
  shaders to compile on demand. It is not included.

Release VPKs do **not** need VitaDebugger, its kernel companion, or kubridge,
and contain no DebugNet logger or GDB server.

## Install and Run

1. Build `SmashMeleeVitaGXM.vpk` (or download a build from
   [Releases](https://github.com/hypnomalice/melee-vitagxm/releases) when
   published).
2. Install it with VitaShell. It uses Title ID **`MLVGXM001`** and appears as
   **Smash Melee VitaGXM** in LiveArea (installs side-by-side with upstream
   `MLVITA002`).
3. Copy your disc image to **`ux0:data/melee/GALE01.iso`**.
4. Launch the LiveArea bubble. The game reads that fixed path; there is no disc
   picker.

## Controls

The built-in controls act as GameCube controller port 1, with GameCube-calibrated
linear stick scaling (`[0, 80]` radius).

| PS Vita | GameCube / Use |
| --- | --- |
| Left stick | Main stick (calibrated 1:1 linear) |
| Right stick | C-stick (calibrated 1:1 linear) |
| D-pad | D-pad |
| Cross | A (Attack) |
| Square | B (Special) |
| Circle / Triangle | X / Y (Jump) |
| L | Z (Grab on press / Light Shield on hold) |
| R | R trigger (Hard Shield / Air Dodge / Tech) |
| Select | L trigger (Secondary Shield / Menu L) |
| Start | Start / Pause |

Touch controls, rumble, external controllers, and more than one human player
are not supported on Vita. Open **Options → Vita Options** to change the menu
and gameplay render resolution or remap buttons. Custom bindings persist to
`ux0:data/melee/control-settings-vitagxm.bin`.

## Shader Cache

The VPK bundles a precompiled shader cache (`app0:shadercache/warm5.bin`). When
`libshacccg.suprx` is present, any newly encountered shaders are compiled on
first appearance and cached to `ux0:data/melee/shadercache/` so subsequent runs
stay smooth. Keep the cache when updating unless release notes say otherwise.

## Saves

The virtual memory card lives in **`ux0:data/melee/save/`** (shared with
upstream `MLVITA002`). Back up that folder with the game closed, especially
before updating. Dolphin `.gci` files in `save/import/` are imported at boot,
and game saves are exported to `save/export/`. Don't change those files while
the game is running.

## Hidden Debug Tools

Release builds include a hidden, session-only version of Melee's developer
tools. In **Options**, press **Up, Up, Down, Down, Left, Right, Left, Right,
Select** on the D-pad to reveal **DEBUG TOOLS**. It disappears again when the
game closes and never writes an unlock to the memory card.

Inside, use the D-pad to move and change values, Cross to select, and Circle to
go back. Save-data, memory-card, raw memory, and unsupported GameCube hardware
options are shown but disabled. To leave a debug match, press Start, then hold
L and R and press Cross. See the
[Debug Tools Guide](platforms/vita/DEBUG-TOOLS.md) for the item spawner, debug
camera, collision overlays, and match shortcuts.

## Building

See the [Vita build instructions](platforms/vita/README.md) for toolchain
details. On Linux or WSL (with a hard-float VitaSDK and `libVitaGXM.a`
installed in the local sysroot):

```bash
./platforms/vita/build-wsl.sh
```

The output VPK is `build-vita/wsl/SmashMeleeVitaGXM.vpk` (Title ID
`MLVGXM001`).

## Bugs and Issue Reports

Please report problems in
[GitHub Issues](https://github.com/hypnomalice/melee-vitagxm/issues). Check for
an existing report first, then include:

- the commit ID or build version, Vita firmware, and installed plugins;
- the game mode, characters, and stage;
- whether `libshacccg.suprx` is installed and what resolution settings you use;
- clear steps to reproduce and what you expected.

Screenshots or a short video help. Never attach your disc image, game assets,
proprietary modules, or personal information.

## Scope

Online play and rollback are not implemented on Vita. The desktop launcher,
settings overlay, custom soundtrack streaming, and PC cheat toggles are
PC-only. The inherited [PC README](README-PC.md) and [roadmap](ROADMAP.md)
describe the upstream PC project, not promises for this Vita port.

## Credits and Licensing

Thanks to the [doldecomp/melee](https://github.com/doldecomp/melee) and
[melee-pc](https://github.com/999sian/melee-pc) contributors,
[zm2283145/melee-Vita](https://github.com/zm2283145/melee-Vita),
[VitaGXM](https://github.com/hypnomalice/VitaGXM), aurora, VitaSDK, vitaShaRK,
SceShaccCgExt, and the Vita homebrew community. The LiveArea artwork is by
Reddit user [u/cool_pain_6315](https://www.reddit.com/user/cool_pain_6315/).
The VPK includes five alternate Giga Bowser costume archives from the supplied
mod pack.

This project is not affiliated with Nintendo, HAL Laboratory, or Sony. Read
[LICENSE.md](LICENSE.md) and [COPYING](COPYING) before redistributing. The
port code and third-party components have their own licenses; the decompiled
game code is not covered by the port's GPL license.
