# Building sloperinaGZ (the native, in-game version)

sloperinaGZ (source: `src/`) is built the way gz is built: code that the game loads and runs itself, on its own
thread, once per frame. No emulator attachment, no Python at run time. It is freestanding C++23 (C only for the
generated tables in `src/game/generated/` and the zstd decoder in `src/third_party/`); its rules (no hidden heap, no
exceptions, `constinit` globals, the layers) are in [ARCHITECTURE.md](ARCHITECTURE.md).

## Prerequisites

- [devkitA64](https://devkitpro.org/wiki/Getting_Started) (`DEVKITPRO` set; provides `aarch64-none-elf-g++` and
  `elf2nso`) and a host C++23 compiler (GCC 13 or newer, `HOSTCXX`, default `g++`), **or**
- Docker: `./docker-make` runs the Makefile in the pinned `devkitpro/devkita64` image.

## Building

```
make            # or ./docker-make
make dist       # or ./docker-make dist
```

Outputs:

| File | What |
|---|---|
| `bin/subsdk9` | the shared module (NSO), added to the game's exefs |
| `bin/33FA6C2C23848282A77E8B88A0A93F4887C55920.ips` | 1.0.0 main patch |
| `bin/E0F3CCFAF50065AE4EA01EB5AEB13B1A45DA3348.ips` | 1.1.1 main patch |
| `dist/console/exefs/` | the same NSO as `subsdk1`, with the two IPS patches |
| `dist/` | install trees, see [INSTALLATION.md](../INSTALLATION.md) |

The build must give no warnings. The link also checks the module itself:

- It fails if the module imports a symbol that isn't in `lib/imports.txt` (the functions main and sdk are known to
  export). A function we call but forgot to define would otherwise link as an import and only fail when the game
  loads the module. Add a symbol there only after checking that main or sdk exports it, in 1.0.0 and 1.1.1.
- It fails on a non-empty `.init_array` (every global is `constinit`, set up by an explicit call) and on a `.data`
  object of 4 KiB or more (a non-zero default keeps a big global out of `.bss`).

## Host tests

```
make test
```

`make test` checks the layer boundaries (`make check-layers`: no `features/` include of `platform/got.hpp`,
`svc.hpp` or `nn_sdk.hpp`, no lower layer including a higher one), compiles every Switch-only unit on the host with
`-fsyntax-only`, then builds and runs each `tests/test_*.cpp` against `obj/host_lib/libhost.a` (every unit that
isn't Switch-only, plus the fakes in `tests/fakes/`: file system, memory, input, svc). The tests compile with
`-std=c++23 -Wall -Wextra -Werror`.

They need GCC 13 or newer. The devkitA64 image's host GCC is older, so with Docker run them in a `gcc` image:

```
docker run --rm -u "$(id -u):$(id -g)" -v "$PWD":/src -w /src gcc:14 make test
```

The suites, one per file: `test_core` (strings, containers, math), `test_memory` (memory checks, pointer chains),
`test_gamedata` (GameData fields), `test_settings` (settings.ini round trip and the move from `sd:/ootgz`, the menu
builder, the job queue, the language table, the keyboard), `test_binds`, `test_remote` (the remote control's
scripts), `test_cct` (Link's physics body, the pause manager, the UI manager), `test_safety` (the safety watch),
`test_gamepatch` (game file patches, ASTC), `test_memfile` (`.szm` files, the memfile pool and folders),
`test_save_caption_reload` (save management: the Load list read again after a restore, the copies),
`test_render_format` (swapchain formats and the overlay), `test_sdfs` and `test_sd_ipc` (the SD card through `nn::fs`
and the kaiHEN fallback, and its wire format), `test_actors` (the actor tree, actor life and invincibility, an
actor's layout entry, the running event's flow name), `test_frame_order` (the order of the features' work in a
frame), `test_levitate` (levitation's steps on a simulated physics record), `test_markers` (the markers file),
`test_memfile_actors` (memfile scene actors, the held actor, a cucco's drown and fade), `test_memfile_core` (the
memfile save and load phases), `test_views` (the shared overlay lists, hitbox settings, view verbs) and
`test_watches` (the watches' values, the jump height's pointer chain, `watch_list`, the box, locks). They model the
game; none of them runs it.

`make nativepreview` renders a menu panel to `obj/host/nativepreview.ppm` on the PC, to check drawing without the
game.

## Layout

The code is in layers, each using only the ones below it ([ARCHITECTURE.md](ARCHITECTURE.md) §1.3, §2):

| Path | gz equivalent | What |
|---|---|---|
| `src/core/` | | freestanding helpers: fixed strings and containers, math, hashes, allocators |
| `src/platform/` | | the console: svc calls, memory checks, `got.cpp` (redirects main's imports), `input.cpp` (`nn::hid`), `fs.cpp` (the SD card), time, the log |
| `src/platform/crt0.S`, `lib/ootgz.ld` | `hdr.S`, `ldr.S`, `gz.ld` | module header (MOD0) and linker script |
| `src/game/build_info.hpp`, `builds.hpp`, `offsets.hpp` | `z64.h`, `lib/liboot-*.a` | main's offsets per build, checked at compile time, and the layouts every build shares |
| `src/game/` | (z64 save context) | the game's systems: GameData, Link, actors, pouch (inventory through the game's own code), events, camera, physics |
| `src/game/generated/` | | tables generated from `data/` (`data.c`, `flagnames.c`, `memfilefields.c`, `actornames.c`) |
| `src/render/` | `gfx.c`, `res/` fonts | drawing over the game's picture through its NVN: the menu, the watches, the 3D overlays |
| `src/app/` | `gz.c`, `menu*.c` | module init and the frame (`runtime.cpp`), the features' interface, the menu (`ui/`), binds, settings, jobs (`job_queue.cpp`), the remote control |
| `src/features/` | `gz_*.c` | everything the menu offers, a feature a file: `link/`, `scene/`, `saves/`, `views/`, `debug/` |
| `src/host/mkips.cpp` | `genhooks`, `gru` scripts | writes the IPS patch from the same offset tables |

### Where a feature lives, and adding one

A feature is a class derived from `app::Feature` (`app/feature.hpp`) with a `constinit` global, e.g. `g_savebackup`
in `features/saves/savebackup.cpp`. It overrides what it needs: `on_module_init` (hooks, at load), `on_frame` (once a
frame on the game's thread), `on_input`, `on_ui_frame` and `on_overlay` (what it draws), `on_menu` (its rows, through
`app::MenuBuilder`: `submenu`, `action`, `setting_toggle`, `dynamic_value`...), `on_settings` (its `settings.ini`
keys, one function for load and save) and `remote_verbs` (its remote-control commands).

To add one: put `foo.cpp` and `foo.hpp` in the right folder under `src/features/` (the Makefile builds every `.cpp`
there), add `&features::g_foo` to `features/registry.cpp` (its place in the list is its place in the menu), and add a
host test, `tests/test_foo.cpp`, for logic that can run without the game. A game address it needs goes in
`game/build_info.hpp`, with its value for both builds in `game/builds.hpp`. A hook into main's imports goes in
`platform/` or `game/` (features can't include `platform/got.hpp`), with the feature calling it.

## How it loads

The emulator or LayeredFS adds the shared `subsdk9` and applies the IPS whose filename matches main's build ID. Both
patches can be installed together.

1. **`subsdk9`** is linked by the game's rtld, which resolves the import of `nnMain` and runs `ootgz_module_init`
   (`app/runtime.cpp`) via `DT_INIT`. The module identifies the build from the exported `nnMain` address and its
   matching MOD0 header offset.
2. **The IPS** writes a marker with the patch format and game revision, a stub in executable padding, and a branch
   from the GameData unlock site to that stub. The stub loads the hook pointer from the build's reserved slot
   (`hook_slot` in `game/builds.hpp`) and falls back to the original unlock until the pointer is set.
3. The module validates the marker, patched branch, and empty writable slot, sets the hook pointer (the log says
   `frame hook installed`), then hooks main's imports: NVN (after the cucco trail's own hook), each other feature's
   own (its `on_module_init`: lank's game file patches), the game's file reads, `nn::hid`, and last the save
   commits. An unknown build or a missing or mismatched patch leaves the hook inactive.

The frame entry runs where the game unlocks GameData: the game's thread, once per frame, with GameData just flushed.
So the game's own functions (AddPouch, gear, screen refreshes) are direct calls; multi-step changes run one step per
frame through `app/job_queue.cpp`, because SetInt is queued until the next flush (confirmed from the disassembly of
`main+0x163b70`).

## Drawing

- **Hooks.** At module init, `platform/got.cpp` rewrites main's GOT slots (found through main's MOD0 and dynamic
  section) for `nvnBootstrapLoader` and the `nn::hid::GetNpadStates` overloads. This doesn't depend on rtld's search
  order. Each wrapper calls what its slot held before when that's another module's code (another add-on's wrapper
  hooked earlier, or the sdk's function), so other add-ons that hook the same imports keep working next to this one.
  main has no `BIND_NOW`: rtld binds its imports at their first call, and until then a slot holds main's PLT0, which
  takes the slot address from x16 as the import's own PLT stub sets it. A wrapper calling PLT0 gets rtld's
  "Unresolved symbol" and a jump to 0, so a slot pointing into main is never chained to: the wrapper calls the sdk's
  function, found in the sdk's exports.
- **NVN.** The game gets `nvnDeviceGetProcAddress` from the bootstrap loader and fetches every function by name
  through it, so the wrapped GetProcAddress swaps in the module's present and swapchain functions
  (`render/nvn_hook.cpp`). Before each present the menu, the watches, the input display and the world overlays are
  drawn into the texture being presented, with the game's own UI shader and font loaded from its RomFS
  (`render/gpu/`, [NATIVE_UI.md](NATIVE_UI.md)); the 3D overlays use the game's scene depth
  (`render/scene_depth.cpp`) to hide what's behind walls. Supported swapchain formats: RGBA8, RGBA8/RGBX8 sRGB,
  RGB10A2, RGBA16F.

## Warps

Warps start at once: the module requests the event an exit requests, `Dm_SY_BancChangeGo` with `NextBanc` /
`NextStartPos` / `NextStartPosAir` / `BootEventName` / `IsCheckAir` (found in the map layouts: exits are
`FieldAndDungeonEntranceEventRequestActor`, `FirstEventName` = `Dm_SY_BancChangeGo`). That flow's
`GameSystemActor.EventReserveBancChange` is an AI module (`romfs/Pack/Actor/GameSystemActor.pack` ›
`AI/ReserveBancChange.module.ainb`) that writes the `Sequence_Reserved*` GameData and sets
`Sequence_ControlInEvent` = `ChangeBancOnEvent`, which the Event sequence turns into the map change. The request is
built like the `SeqOneShotRequestEvent` node does (`main+0x32db1a0`): constructor `main+0xd79f10`, params as
`QueryBancChangeEventRequestArg` fills them (`main+0x29bf380`), submit `main+0xd7a820(**[main+0x4c7e090], &request)`
in 1.1.1 (`game/events.cpp`; both builds' addresses in `game/builds.hpp`). If the game hasn't reserved the map within
180 frames (3 seconds), the warp falls back to swapping the next exit Link takes.

## Generated data

The menus' data (field hashes, stages, warps, actor names) is `src/game/generated/`, generated from the JSON files in
`data/` by `python3 tools/gendata.py` (actor names: `tools/actornames.py`, from two dumps) and committed, so the build
needs no Python.

## Installing

See [INSTALLATION.md](../INSTALLATION.md).
