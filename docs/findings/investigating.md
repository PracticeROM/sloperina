# How to investigate, and what debug code is left

Methods that worked, the cost of the ones that didn't, and what the developers' debug features left in main.

## Methods

- **Ask the game's scripts first.** `tools/evdump.py` on the relevant `.bfevfl` shows which node and parameters the
  game uses (giving the ocarina, removing an item, opening a chest).
- **Screenshots without bothering the player:** `PrintWindow(hwnd, dc, 2)` on Lichii's main window captures the game
  even when covered.
- **Catch the code that touches something** with Lichii's GDB stub (Emulation > Configure > Debug > Enable GDB Stub,
  port 6543): `tools/dpadwatch.py` (write watchpoints), `tools/readwatch.py <field>` (read watchpoint),
  `tools/magicwatch.py`. Notes:
  - With the stub on, the game is held at boot until a debugger connects; start the script first.
  - **Lichii leaves the game halted when a debugger detaches.** The scripts send `c` and close the socket instead.
  - While a watchpoint is set, that memory page can't be written from outside (`WriteProcessMemory` fails).
  - Turn the stub off afterwards, or the next game start hangs at the launch screen.
- **Snapshot diffs:** `tools/snap.py` (all save fields) or a raw read of an object before/after an action.
- **From an object to its methods:** read its vtable from live memory, map entries to `main+` offsets, then look
  them up with `re64.py`. Functions with no direct callers are usually virtual; search main's data for the
  pointer to find the vtable and slot.
- **Ground rules that saved time:** never write save files (back up with `python flags.py backup`); verify each
  claim with a memory read or screenshot before asking the player to test; warping can mislead tests ([Dungeon map / compass don't show](items-and-ui.md#dungeon-map--compass-dont-show)).
- **Finding a node's code:** a node's name getter (`adrp x0; add x0; ret` to its name) sits in its vtable; enter,
  update and leave follow it at `+0x50`, `+0x58` and `+0x60` (checked on `ExecutePlayerUseWarpItem`, [Where a load puts Link](ground-and-voids.md#where-a-load-puts-link-the-restart-point-savepos-and-the-safe-place-search)). The
  dump keeps vtable entries as plain `main+` offsets, so search the data for the getter's offset.
- In Ghidra `thunk_FUN_03c41c50` is marked no-return, so decompiles stop after it (FUN_00945220, FUN_00375BA0):
  read the disassembly (`tools/re64.py dump/v131072 func <offset>`).

## Finding objects with no static pointer: what a heap walk costs

- Heap regions are `svcQueryMemory` type 5, read-write (about 9.4 GB under the emulator). Reading all of them in one
  frame took ~3.3 s; 8 MB a frame from when Link first exists finished in ~17–26 s but was felt as lower performance
  after boot, and 1 ms a frame took about a minute. features/saves/memfile.cpp used such a walk to find the `Main.module` file
  (16-aligned) and WarpMgr (8-aligned; a pass that stepped 16 bytes missed it).
- Both are now reached through the scene's components instead ([The game's sequence scripts and the ResetGimmick item wheel bug](maps-and-warps.md#the-games-sequence-scripts-and-the-resetgimmick-item-wheel-bug), [Farore's Wind](maps-and-warps.md#farores-wind-warpmgr-and-the-sparkle)): no walk, nothing to wait for after boot.
  Link's physics record has a direct path as well ([Link's physics record](link-physics.md#links-physics-record)).

## Debug leftovers

A name in main doesn't mean the feature still works: release builds keep the names of registered nodes and
parameters while the code behind them is compiled out.

- **Scene selector: almost certainly compiled out.** RomConfig (`sInstance` at `main+0x4e97e60`) is filled from
  `System/RomConfig/%s%s` (`main+0x3bc1230`) and `System/GameRomConfig/%s%s` (`main+0x9b9a90`), with the build name
  picked from `Debug`, `Develop`, `Pilot` and `Product` by an index hard-coded to 3 (Product). The reader
  (`main+0x9b9de0`) stores `BootupScene` (+0x8) and `UseSceneSelector` (a byte at +0x118). The reflection type's
  constructor defaults `UseSceneSelector` to 1 and the Product config sets 0, but nothing reads +0x118: the boot only
  checks whether `BootupScene` is empty (scene manager init `main+0x3ba9fb0`, update `main+0x3baa670`), and no
  string names a scene select screen. Not checked: whether romfs also holds Debug or Develop RomConfig files.
- **Debug drawing: the game side is compiled out, the renderer side isn't.**
  - Every `ExecuteDebugDraw*` and `ExecuteDebugEntry*` node keeps its parameter list, but its per-frame method is a
    bare `ret` (`ExecuteDebugDrawBox`, slot 29; the same for `DrawSphere`, `EntryCapsule`, `EntrySphere`, `AppLog`
    and others).
  - `ExecuteDebugEntryRigidBodyShape` still has a body. It asks `main+0x38bb7b0` to draw each `RigidBodyConst`,
    `RigidBodyEntity` and `RigidBodySensor`, which loads the physics object `X` (`*(*(main+0x4c7df00))`, then
    `+0xC0`) and returns at once if `X+0xE0`, the debug draw manager, is null. It always is: the physics setup
    (`main+0x1206010`) creates X's members at +0xD8 and +0xE8 to +0x108 but nothing at +0xE0.
  - Still there: the render layer table (`main+0x4c0bab0`: `CalcView`, `CalcGPU`, `BG`, `Opa(Debug)`, `Opa`, `Xlu`,
    `Xlu(Debug)`, `PostEffect`, `DebugInfo`, `FinalImage`, `Text(Debug)`) and the system shader list
    (`main+0x4c04608`: `debug_primitive`, `debug_shape_instanced`, `debug_point_instanced`, `debug_line_instanced`,
    `debug_triangle_instanced`, `debug_colored_mesh`). These are the candidates for COLLISION.md's stage 2, route 1
    (a shader the game has already built). Whether they're loaded at run time wasn't checked.
  - `phive_debug_draw` is the water simulation's height field view, not collision. Havok's Visual Debugger viewers
    (`hknpShapeViewer`, `hknpBroadPhaseViewer` and others) are linked in; whether the VDB server starts wasn't
    checked.
- **Player debug move: may survive.** `ExecutePlayerDebugMove` and `ExecutePlayerSubDebugMove` are registered
  nodes, and Link's behaviour tree has `SelectorPlayerSchedulerDebug` and `SelectorPlayerSubSchedulerDebugMove`.
  Unlike the draw nodes, `ExecutePlayerDebugMove` isn't empty: slot 29 (`main+0x27d3e60`) follows `[this+8]`,
  `+0x8`, `+0x1F0`, `+0x270`, `+0x358` to a player component and calls `main+0x933270` on it with request 0xF. Not
  traced further. From inside the game it can simply be tried; if it's a free-move state, it's a levitate that
  doesn't need Link's physics record ([Copies of Link's position](link-physics.md#copies-of-links-position)).
- Other names: `FocusDebugCamera` (compared as a command name at `main+0x3b54b34`); the scene parameters
  `DebugBootScript`, `IsChildWhenChangeBanc` and `IsForceSwitchChildOrAdult`; the rendering switches
  `dev_colorization`, `dev_scope_draw`, `dev_color_bars`, `dev_lkt_ui` and `tera_develop`;
  `SeqExecuteResetGameDataAllForDebug`; `engine__debug__ClickMenu` (no references). Not found: anything named cheat,
  noclip, god mode, level or stage select, or ImGui.

## Leads not followed up

- From [Debug leftovers](#debug-leftovers) and [The scene's managers](maps-and-warps.md#the-scenes-managers): a player debug move state that may survive (levitate without searching for the
  physics record), the game's own debug line and triangle shaders (collision view, stage 2), and the scene's
  managers (a Link state name, the exit Link is nearest to, the map's collision, the explored room after a warp).
