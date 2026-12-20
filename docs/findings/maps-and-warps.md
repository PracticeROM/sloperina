# Maps, warps and the game's sequence

How the game changes maps, what a scene holds, the places inside a map, and the sequence graphs that run the game's
flow from the title screen on.

## How the game changes maps, and warps to warp-song pads

- **Mechanism:** an exit is a `FieldAndDungeonEntranceEventRequestActor` (map layouts) that requests event
  `Dm_SY_BancChangeGo` with `NextBanc`, `NextStartPos`, `NextStartPosAir`, `BootEventName` (the arrival
  event, from its `NextEventName`) and `IsCheckAir`. The flow's `GameSystemActor.EventReserveBancChange`
  is an AI module (`romfs/Pack/Actor/GameSystemActor.pack` › `AI/ReserveBancChange.module.ainb`) that
  only writes GameData: `Sequence_ReservedNextBanc`, `…NextStartPosName`, `…BootEventName`,
  `…EventStarterName` (String64 indexes 0x22, 0x23, 0x20, 0x21: these are game.py's `next_map`, `spawn`,
  `event`, `starter`), `…NextPosition`, `…DungeonRoomID`, `Sequence_BancChangeFadePattern`, and
  `Sequence_ControlInEvent = ChangeBancOnEvent`, which the Event sequence (`romfs/Sequence/Event.module`)
  turns into `ChangeBancOnEvent` › `ChangeBanc`. The native menu requests the same event the way the
  `SeqOneShotRequestEvent` node does (`main+0x32db1a0` in 1.1.1, layout in `game/build_info.hpp`). Verified: instant
  warps to Kakariko and Hyrule Field.
- **Symptom:** warping to `SacredForestMeadow_Child / ForestMinuet` crashed after the game reserved the map.
- **Cause:** `Dm_SY_BancChangeGo` always reserves the spawn name as the *event starter*, and the standard
  arrival (`Dm_SY_BancChangeArrive`) uses that actor. At exit spawns the exit actor has that name; at
  warp-song pads there is only a `StartPos`. The game enters the pads from `Dm_SY_Ocarina` › `OcarinaWarp`
  with `EventStarterName` empty and `BootEventName = OcarinaWarp_Arrive` (blue warps and sage rooms also
  use an empty starter, with story events).
- **Fix (not yet confirmed in game):** `tools/spawnstarters.py` records, per spawn, the actors that share
  its name (`data/spawn_starters.json`: 145 of 336 have the exit actor, 191 have none). Warps to spawns with
  none pass `OcarinaWarp_Arrive` and clear the reserved starter as soon as the game has reserved the map.
- **Found by:** dumping every event flow's `EventReserveBancChange` (`evfl`) and comparing the layouts of an
  exit spawn and the Minuet pad.

## Black screen after warping from the Minuet pad

- **Symptom:** a menu warp to SacredForestMeadow_Child / ForestMinuet made from inside the meadow, with Link on
  the Minuet pad, left the screen black for good (HUD too) while the game kept running.
- **Cause:** auto-exit puts Link into the nearest exit, and the nearest of the meadow's two exits is the
  Forest Temple door, 1.6 units from the pad (the other is the Lost Woods one, 205 away). The warp swapped the
  door's destination for the meadow: the door's own transition started (fade out) but never got its arrival,
  so the fade-in never came. After that, loading zones did nothing either (moving Link into the Lost Woods exit
  with a new warp armed didn't fire it).
- **Fix:** `arm_warp(..., keep_into=DUNGEONS)`: if an exit's original destination is a dungeon, the warp leaves
  it alone ("skipped", Link goes into the dungeon normally) and the menu remembers that exit for the session so
  auto-exit picks another one next time.
- **Not checked:** whether other door-like exits (houses, shops, grottos) behave the same.

## The scene's managers

`S = *[*[main+0x4e97648]+0x1F0]` (the scene manager's current scene) holds 41 component pointers at `*[S+0x58]`
(count at `S+0x50`). Each component's vtable has a name getter (`adrp x0; add x0; ret`) among its first 24 slots.
Read in Kokiri Forest:

| Entry (offset) | Component | Entry (offset) | Component |
|---|---|---|---|
| 0 (+0x000) | Sequence (`FormalSequence.root`) | 22 (+0x0B0) | WarpMgr |
| 5 (+0x028) | PlayingInfoMgr | 23 (+0x0B8) | OptimizeChangeBancMgr |
| 6 (+0x030) | GlobalGameParameterTable | 24 (+0x0C0) | SystemCullingMgr |
| 7 (+0x038) | BancLoadMgr | 25 (+0x0C8) | DropMgr |
| 8 (+0x040) | LocationMgr | 26 (+0x0D0) | LimiterActorCountMgr |
| 9 (+0x048) | NavMeshMgr | 27 (+0x0D8) | CompoundNavMeshObjectMgr |
| 10 (+0x050) | StaticCompoundBodyMgr | 28 (+0x0E0) | GameSafetyMgr |
| 11 (+0x058) | PhiveVolumeStatsMgr | 29 (+0x0E8) | AreaCullingMgr |
| 12 (+0x060) | AutoSaveMgr | 30 (+0x0F0) | RouteRailMgr |
| 13 (+0x068) | LoadProgressMgr | 31 (+0x0F8) | DungeonMgr |
| 15 (+0x078) | ResidentActorMgr | 32 (+0x100) | OcarinaMgr |
| 16 (+0x080) | BakeLoadMgr | 33 (+0x108) | OcarinaCreationMgr |
| 17 (+0x088) | OwnedHorseMgr | 34 (+0x110) | NaviMgr |
| 18 (+0x090) | MinigameMgr | 36 (+0x120) | NpcMgr |
| 19 (+0x098) | TimerMgr | 37 (+0x128) | AgonyStoneTargetMgr |
| 20 (+0x0A0) | LoadingPauseMgr | 38 (+0x130) | FoliageLoadMgr |
| 21 (+0x0A8) | AmiiboMgr | 39 (+0x138) | EventSubstituteStarterMgr |

Entries 1 to 4 and 14 were empty; 35 and 40 had no name getter.

- **NaviMgr keeps a copy of Link's transform** every frame for Navi (the game's `QueryNaviGetPlayerPosAndRot`
  reads it): a row-major 3x3 rotation at +0x894 (yaw = atan2(+0x89C, +0x8B4)), the root position (his feet) at
  +0x8B8, the position at +0x8D0 and the velocity in units per second at +0x8DC. The chain held through loading
  zones, a death, the title screen and a game reboot. It's only a copy: writing it doesn't move Link.
- Leads, not followed up:
  - AutoSaveMgr `+0x1DC` holds a short name that follows what Link is doing: `Move`, `Wait`, `EvtTalk`, `EvtWait`,
    `EvtLookAroundAttention`. A start for a Link state watch.
  - WarpMgr (`+0x170`, a flag at `+0x148`) and OptimizeChangeBancMgr (`+0x80`) hold the destination of the exit Link
    is nearest to; in the Lost Woods they switched between `GoronCity_Child`, `KokiriForest_Child` and
    `LostWood_Child` as he walked.
  - StaticCompoundBodyMgr is the obvious place to look for the map's collision in memory (COLLISION.md, "the
    unknowns"), and DungeonMgr for the explored room a menu warp leaves unset ([Open](items-and-ui.md#open)).
- **`NaviMgr` reload hook** (1.0.0; 1.1.1 in brackets)**:** `scene = [[main+0x4C184D0]]` [`[[main+0x4C7E178]]`]; `navi = navi_get(scene)` at
  `main+0x945E50` [`main+0xCAF800`]; `navi_on_load(navi)` at `main+0x3230F70` [`main+0x3290060`].

## A map's places: dungeon rooms, grottos and interiors in the layouts

*1.1.1 dump; checked in game, 25th November 2026.*

- **No separate maps for them.** `romfs/Banc` has 33 maps (and two folders of shared data); grottos and interiors
  are placed inside their parent map's layout (`<Layout>_{Static,Dynamic}.bcett.byml.zs`), the way the dungeon rooms
  are inside the dungeon's. `tools/places.py` writes them to `data/places.json` (392 places in 48 layouts), built into
  `data_places` / `data_placemaps` (data.c) for the explorer (features/debug/placer.cpp), found by the map name (`GD_STR_MAP`).
- **Dungeon rooms:** one `DungeonRoomCenterAnchor` per room (11 to 34 in each dungeon), with no room number; the
  number is the `Dynamic.DefaultDungeonRoomIndex` most of the nearest numbered actors carry. Labelled by the room's
  enemies and chests (as conversation-log/dungeon-rooms-2026-11-10.md).
- **Grottos** (the game's "hiding holes"): each is an AI group `HidingHole_Level_Hole_NN_Prefab_xxxx` (NN its kind)
  whose references are the grotto's actors, a `DestinationAnchor` where the game puts Link when he drops in, the
  inside `Area` and the hole's `Area` on the surface (Hyrule Field's ReDead grotto: anchor 154.2 136.5 18.7, the hole
  163.6 155.7 27.9). One grotto can be several groups at one spot (its hole, its room, `..._EnvArea_*` its look):
  merged within 6 m across. About half have no anchor (Kakariko's: its entrance under a rock); those are placed at
  their lowest actors. 13 in Hyrule Field (child).
- **Interiors** are inside their buildings where they stand: a building `Land_<Town>_House_*` (not its
  `HouseOutside` shell) has its origin on the floor inside (Kakariko's `House_A_03`: an NPC 0.7 m from it), and
  interiors elsewhere are made of `Land_*_Interior_*` / `*_Inside_*` pieces, and in Hyrule Field and Gerudo Valley
  marked by `IndoorAreaBox` volumes too (none in Kakariko or Kokiri Forest). Doors (`Obj_Kakariko_Door_*`,
  `Obj_Door_Hinge_*`) are plain openings with no links. Gathered where they're within 7 m across and 5 m up.
  Checked: Link moved to a Kakariko house's origin by load position's move stands inside it, on its floor.
- **Not here:** loading zones (exits.json) only lead to other maps, never into a grotto or a house. Not checked: going
  to a dungeon room by load position's move, without the room change the Wallmaster's flow makes
  (shelved-room-warp-2026-11-10.md), may leave the room asleep.
- **What wakes a room** (Forest Temple, 25th November 2026): with Link at the entrance, the camera in room 4 shows
  its walls, floor and chest but not its two Stalfos; Link moved there by load position's move wakes it at once
  (both Stalfos, 18/18, the map marking him in it). Writing GameData `DungeonRoom` (Int `0x9B529F63`, -1 outside a
  dungeon) to 4 directly stuck (the game didn't put it back) but woke nothing, the map still marking him at the
  entrance: it's a record of the room, not what wakes one. The waking follows Link himself, likely through the room
  number in the VolumeStats grid where he stands (`DungeonRoomId`, [Void-outs ("Abyss")](ground-and-voids.md#void-outs-abyss-what-triggers-one)); not found yet.
- **What the explorer does for now:** going to a room moves Link into it (load position's move) so it wakes, and B
  puts him back where he was (features/debug/placer.cpp, `home`).
- **To wake a room with Link left where he is** (the explorer's room loading as it should be; estimated 2 to 4 hours,
  about an even chance): dump main from Lichii's memory (main-memory-dump in the session notes) and find
  1. the event action `GameSystemActor.EventChangeDungeonRoom` (`ChangeRoomID`; the Wallmaster's
     `Enemy_Wallmaster_ReturnToEntrance` flow and `Defeat_Ganon` use it, shelved-room-warp-2026-11-10.md): its
     handler, and the manager it tells (the current room, and what creates and deletes the rooms' actors);
  2. who reads the VolumeStats `DungeonRoomId` at Link's position each frame and hands it to that manager;
  3. whether the room's actors are then made by room alone, or also only within a distance of Link (the traverse
     positions of [A free camera](camera-and-rendering.md#a-free-camera-the-render-cameras-matrix-and-what-the-world-is-streamed-round): index 0 follows Link; an additional position there woke nothing in Hyrule Field).
  Then, from the explorer: call the room change for the room the camera is on (or override what the manager reads
  for Link), and give the room back to Link's own when exploring ends. If actors are also made by distance from
  Link, a traverse position at the room may be needed too; if that can't be done, moving Link stays.

## Farore's Wind: WarpMgr and the sparkle

*1.0.0; 1.1.1 in brackets; checked in game on 1.0.0.*

- The point is GameData struct `WarpPoint_FaroreWind` (`0x66CED69E`, 9 members, saved): flat keys `BancName`
  `0xB09FBD99` (String64), `LocationName` `0xEA129426`, `Pos` `0xBEB37B31` (Vector3, Link's feet when cast). Setting it
  (AINB node, `main+0x28E2D70`) writes all members at once; casting and arrival read them live.
- The sparkle is actor `FaroreWindWarpPoint` (no AI: an effect and links), placed by **WarpMgr**, a game component
  made once (factory `main+0xE0FE10`, constructor `main+0xE0FE60`, registered as `WarpMgr` at `main+0x4DFC950`). It's
  the scene's component 22 ([The scene's managers](#the-scenes-managers)): the game's getter `main+0x27C2AD0` [`0x28147E0`] reads `[[[M+0x1F0]+0x58]+0xB0]`
  after checking the count at `+0x50` is at least 23, with `M = [main+0x4E271E8]` [`0x4E97648`] (the scene manager;
  the GOT slot at `navi_scene_ptr` holds that address in both builds). Its caller `main+0x2886F30` [`0x28D94D0`]
  then calls `place`. Vtable `main+0x4B3CFF8` [`0x4BA2248`]; it's `0xD0` bytes, 8-aligned, with a listener vtable
  at `+0xB8`.
  - `WarpMgr::place(mgr, x, y, z)` `main+0x3251430` [`0x32B0750`] (from `OneShotFaroreWindSetActorPos`,
    `main+0x2886F98`): writes the sparkle's transform at `+0x4C..+0x7B` (y + 2, or + 1.5 as a child) and sets `+0xB0`
    bit `4`; the actor moves on the next update.
  - Slot 6 `main+0x465210` [`0x57F4F0`] (mgr, change bits) is its GameData change listener: four `u32` of change bits
    and a hash map at `+0x10`, all zero meaning everything. It compares `BancName` with the current map and rewrites the
    transform at `+0x7C`, or hides it, but doesn't move an existing sparkle.
- A GameData restore doesn't notify listeners, and ResetGimmick keeps a sparkle cast in the current visit (one placed by
  the map load is rebuilt from GameData), so after a fast load it stays where it was last cast. features/saves/memfile.cpp finds WarpMgr
  through that chain (checking its vtable) and calls `place` with the restored point.

## The game's sequence scripts and the ResetGimmick item wheel bug

*Both builds; checked in game on 1.0.0 20th November 2026.*

- **Where they are:** the game flow runs as AINB graphs in `romfs/Sequence/*.ainb` (version `0x408`), read here with the
  `ainb` package (PyPI) after `tools/gamefiles.py read`. `Main.module.ainb` (11395 bytes) is the same in 1.0.0 and 1.1.1.
- **Main.module:** its root (node 23) is an `Element_Simultaneous` running `UpdateShortCutOpenHoldFrameCounter.module`
  (node 22: what opens the item wheel on L/R) beside a branch picker (node 15) with children `GameOver`, `ResetGimmick`,
  `MinusMenu`, `PlusMenu`, `Event`, `AssignableItemShortCut`, `BancChange` and `None`.
  - `ResetGimmick` is taken while `DebugParam.IsRequestedResetGimmick` is set: a sequence (node 12) runs
    `ResetGimmickImpl.module` (requests a pause, FastLoadOn/Off, suspends and resumes the 3D layer, deletes and recreates
    the reset actors, releases the pause) then clears the flag.
  - **Bug:** node 12's transition goes to node 15 alone, not the root, so afterwards the hold counter never runs and
    the item wheel can't be opened (`Sequence_ShortCutOpenHoldCounter` stays 0) until something leaves Main: a map change
    (`ChangeBancOnMain` transitions to node 23), or a menu or event (they end Main, which restarts from its root).
  - Fix (features/saves/memfile.cpp): the game keeps the file loaded. Before each fast load it's found through the Sequence component
    (below) by its first `0x40` bytes, and the transition plug's `s32` node index at file `+0x1204` (`15`, followed by
    transition entry `7`) is set to `23`. The runtime reads it from there: patching it fixes the wheel.
- **Where the file is** (static, the same offsets in both builds; 1.0.0 addresses, 1.1.1 in brackets):
  - Sequence `C = [[S+0x58]+0]` ([The scene's managers](#the-scenes-managers); vtable [`main+0x4C72AD8`], update slot 6 `main+0x3B60410` [`0x3BBE020`]).
  - `X = [C+0xE8]`: its AI controllers' holders, `u32` count at `+0`, array at `+8` (made at `main+0x3B60224`
    [`0x3BBDE34`], filled by the loader `main+0x3A59460` [`0x3AB8E90`]).
  - A holder's controller is `[holder+0x18]` (the loader passes `holder+0x18` to the controller setup `0x382D0`
    [1.1.1], and the setup's caller then stores the component at `[[holder]+0x18]+0x1F0`).
  - The controller lists the AINB definitions it loaded, the root's and its modules': `u32` count at `+0x168`, array at
    `+0x170` (stored at `main+0x7B5E0` [`0x38480`]; the loader's cap is `0x15E`).
  - A definition (vtable [`main+0x4C26A98`], `0x68` bytes, `[resource+0x28]`) holds the file's bytes at `+0x10`
    (init `main+0x82C374` [`0x840D60`]: `str x8,[x0,#0x10]; ldr w3,[x8,#4]; cmp w3,#0x408`).
  - No name is kept with a definition ("Main.module" isn't in main): it's told apart by its header.
- **UpdateShortCutOpenHoldFrameCounter:** on L/R pressed with the shortcut openable (`SeqQueryIsOpenableShortCut`)
  it sets `UI_IsNeedOpenShortCut`, zeroes the counter and sets `UI_CurrentShortCutCategory` = AssignableItem; while L/R
  are held it adds the frame step rate to the counter, and a counter in `[1, 9999]` sets `UI_IsNeedOpenShortCut` too.
- The UI side (`1.0.0: main+0x32A4980`, update slot of a 0x30-byte controller with vtable `main+0x4B6AD10`, factory
  `main+0xE0BDC0` registered under hash `0x4AA865D7`) also reads `IsRequestedResetGimmick` and moves to its state at
  `+0x28` while it's set (current state `+0x1E`, pending `+0x2A`), but its state was the same before and after a reset:
  it isn't what broke the wheel.
- `Sequence/ResetGimmick.module` (used from `Event.module` when `Sequence_ControlInEvent` = ResetGimmick) runs the same
  `ResetGimmickImpl` inside an event, then sets the control back to Idle.

## Sequence control and debug flags

*1.0.0; 1.1.1 in brackets.*

- **Sequence AINB control and debug flags (`Sequence/*.ainb`):**
  - `DebugParam.IsRequestedResetGimmick` (`0x3FC35576`, `Bool`, `save_file == -1`) and `Sequence_ResetGimmickOption`
    (`0x37B1DAC9`, `Int`): `Main.module` N15 checks `0x3FC35576` and runs `ResetGimmickImpl.module` in place without a
    loading screen, deleting resettable actors (`option == 0` unconditionally; `option == 2` applies a 30 m distance
    filter), resetting `PreActor` flags, re-traversing around `SeqGetPlayerPos`, and clearing `0x3FC35576` back to
    `false` (`Main.module` N14). Note: `Main.module` N15's `BancChange` branch (`[x19+0x29]`) is dead code in retail
    `1.0.0: main+0x32A4980`.
  - `Sequence_IsAlreadyResetForLoadSave` (`0x8CD71F3A`, `Bool`): skips ResetType 0 and ResetType 8 wipes in
    `ChangeBanc.module` N7–N9 and auto-clears to `false`.
  - `DebugParam.IsSetChildhoodManually` (`0x86724737`, `Bool`): makes `LoadBancImpl.module` N29–N35 honor the existing
    `Sequence_IsChildhood` value and auto-clears to `false`.
    The scene setup (1.1.1 `main+0x9B76A0`) reads it again later in the load: with it off, it writes the scene's
    `GameBancParam.IsChildWhenInitializingScene` to `Sequence_IsChildhood`. A map that forces an age
    (`IsForceSwitchChildOrAdult`, e.g. `GerudoFortress_Adult`) therefore keeps Link's age only if the flag is set
    again after `LoadBancImpl` clears it; warps > override age writes it every frame until the map has loaded
    (checked in game on 1.1.1: child Link in Gerudo Fortress).
  - `DebugParam.IsOverrideTraversePos` (`0x7325CE62`, `Bool`) + `DebugParam.OverrideTraversePos` (`0x527FA715`,
    `Vector3`): overrides chunk/actor traverse coordinates in `OnLoadBancParam.module` N12–N16 (not auto-cleared by the
    engine).
  - Clearing `Sequence_ReservedBootEventName` and `Sequence_ReservedEventStarterName` to `""` causes
    `AfterChangeBanc.module` N16–N23 to skip the arrival event and ~190-frame arrival camera.

## Returning to the title screen

*Both builds; 1.0.0 addresses, 1.1.1 in brackets; checked in game on both, 24th November 2026.*

- **No call does it:** the game reaches its title screen by a state change of the sequence graph
  (`romfs/Sequence/FormalSequence.root.ainb`, read with the `ainb` package 0.2.17; 0.2.18 doesn't import). Its
  `Title` state (node 0, `Title.module`) is entered by the transition named `Title` of two states only: `PlusMenu`
  and `Event`. `Main` has no such transition.
- **The pause screen's System > Return to Title** (`PlusMenu.module`): the string selector on the decided button
  (node 51) takes `Pa_System_00/Pa_Button_04` to `ConfirmationBackToTitle.module`, which opens `SystemWindow_00`
  (preset `BackToTitle`: the strings `NewGame`, `ResetOption`, `BackToTitle`, `BackToTitleFromGameOver`... in main
  are these confirmation presets, not requests) and waits for its buttons; Yes runs `PlusMenuToTitle.module`, then
  `DeletePouchAssignableItem`, `ResetCursorLog` and `ResetSystemMenuCursor`, and the state ends with `Title`. All of
  it is chosen by the screens' buttons, so it can't be asked for without driving the pause screen.
- **Leaving an event:** `Event.module` runs `AfterEvent.module` once no main event plays; its string selector on the
  String16 `Sequence_EventResult` (`0x6000F875`) takes `Title` to `EventToTitle.module` and the state ends with
  `Title`. This is how Game Over's Quit leaves play: `DmF_SY_GameOver` › `DisplayGameOver` runs
  `GameSystemActor.EventSetEventResult(EventResult=Title)` and sets `Sequence_ToTitleFromGameOver`. In
  `GameSystemActor.pack` › `AI/GameSystemActor.event.root.ainb` that command is node 33, whose only child writes
  `Sequence_EventResult` through `OneShotSetNonStructGameDataString16`. `Defeat_Ganon` does the same with
  `Sequence_ToTitleFromGameClear`; no other event flow uses the command.
- **EventToTitle and PlusMenuToTitle do the same work** (close `SystemWindow_00` / `SystemBG_00`, prepare the loading
  screens, unload the resident screens, `XLinkModuleReset`, `System_IsSaveTemporaryStorage` = false,
  `GameSafetyMgrStopSafety`, `UnloadBanc` with the resident actors, Link's pouch and the menu actor deleted,
  `ChangeScenery`, `BeforeTitle`, `CloseLoadingFade`). EventToTitle also closes `GameOver_00` and clears the texture
  cache, and only with `Sequence_ToTitleFromGameOver` (`0x53F4FC89`) releases `GameOverPause`, only with
  `Sequence_RequestLastGameOverSave` (`0x2C095360`) saves, and only with `Sequence_ToTitleFromGameClear`
  (`0x04D31E64`) makes the game clear save. With all three false it saves nothing. The graphs are byte for byte the
  same in both builds except EventToTitle, where 1.1.1 adds two `SeqExecuteGenericDummyAction` nodes.
- **The event has to be a real one:** Main's branch picker (a native selector, `_LocalModule_cf31571495c4` is empty;
  1.1.1 vtable `main+0x4BD0158`, select slot 39 `main+0x3303CA0`) takes `GameOver` while `IsGameOverTrig` is set and
  `Event` while `[M+0x68]` (the running event, [Ending the running event](events-and-quests.md#ending-the-running-event)) isn't 0. So something must run as an event for AfterEvent to
  read the result.
- **The carrier:** `DefaultParentEvent` (`romfs/Event/EventFlow`, the same file in both builds) is one
  `GameSystemActor.EventWait(Frames=30)`. It has its own row in `RSDB/EventSetting` (`FlowchartEvent`: non-members
  `AllPause`; StarterPos base setting) and many `Dm_*` cutscene rows use its flowchart as theirs. The running flow's
  name (`flow+0x8`, [Ending the running event](events-and-quests.md#ending-the-running-event)) is `DefaultParentEvent`.
- **The game's SetString16** `main+0xF83410` [`main+0xF69FF0`] (`manager, const char *const *value, hash`): what both
  String16 nodes call (1.1.1 `SeqOneShotSetNonStructGameDataString16` slot 40 `main+0x3BB64F0`, vtable from
  `main+0x4C6F630`; 1.0.0 `main+0x3B588E0`, through the GameData manager `[[main+0x4C184D8]]`). It finds the field in
  the String16 type's hash table (manager `+0x4A0`, so the type entry is at manager `+0x488`) and queues the write
  (`+0x4B8`, `0x28`-byte entries, string copied), applied at the next flush like SetInt's. 1.0.0's was matched by
  masked signature over 64 instructions: one match, the same over 16 to 64, and its four callers line up with 1.1.1's.
- **The other states lead to Event too** (from the graphs): a game over is an event (Main's `GameOver` branch runs
  `BeforeGameOver`, which clears `IsGameOverTrig`, then `BeforeEvent`, then the state ends with `Event`), and so is a
  cutscene, a dialogue or a chest. AfterEvent's string selector reads `Sequence_EventResult` as soon as it's entered,
  so any running event whose end is reached with "Title" written takes the game to the title screen. The menus don't:
  `PlusMenu` and `MinusMenu` end with `Event` only through `MenuToEvent.module`, on their own screens' choices (a warp
  from the map, ...), never on a requested event; they go back to Main when closed.
- **Starting whatever Link does:** `DefaultParentEvent` waits until Link can join an event. `RSDB/EventSetting` rows
  with the component list `FlowchartWithIgnoreDissentPlay` (109 of 2380, `Dm_SY_BancChangeGo` among them) don't;
  `DefaultBootEvent` (camera and player-state settling, base setting PlayerPos) is one with no lasting effect.
- **Don't end a map change's event before its load:** ending `Dm_SY_BancChangeGo` two frames after it reserved the
  map (`Sequence_ReservedNextBanc` set) reached the title screen, but Continue afterwards loaded the map and stayed
  black with Link not in play (checked in game on 1.1.1, 24th November 2026). Waiting until `Sequence_IsLoadingBanc`
  has come on (and gone off) first works: the load, then the arrival event (`Dm_SY_Ocarina_move_Ed` after a Bolero
  warp), then the title screen, and Continue plays normally.
- **features/link/title.cpp** (remote `title`, **debug > return to title screen**), every frame until Link has been gone for 10
  frames with nothing loading (a minute at most):
  - a map loading or reserved and not yet loaded (see above), the game saving or loading, the module's own warp or
    memfile: wait (a warp armed for the next exit is cancelled);
  - a game menu up (`GameData::game_menu_screen`, or paused / pausing): B for 3 frames in every 6 (given to the game even
    while the module's menu or free camera holds the controls);
  - an event running: write "Title" with SetString16 every frame, and after 2 frames end it with the event
    manager's cancel (features/scene/eventskip.cpp), again every 20 frames while one runs; if the flow's name has `GameOver` in it,
    `Sequence_ToTitleFromGameOver` is set too (EventToTitle then releases the game over's pause, as Quit does);
  - otherwise: request `DefaultParentEvent`, then `DefaultBootEvent`, alternately every 30 frames.
  "Title" is only written while an event runs, so AfterEvent is its only reader; it's written `""` at the end. Frame
  advance doesn't hold the game meanwhile, and the free camera is turned off.
- **Checked in game** (24th November 2026): ordinary play (1.1.1: 50 frames), the pause screen (1.1.1: 83 frames;
  1.0.0: 96 frames, the first request not taken while the screen closed), a warp under way (1.1.1: through the load
  and the arrival event), the game held by frame advance (1.1.1); Continue afterwards each time. **Not checked:** a
  game over, a dialogue or chest, Link mid-air or swimming.
- **Not used:** driving the pause screen (open it with `DebugParam.IsRequestedTransitionPlusMenu`, which
  `BeforeMinusMenu` clears, then pick System > Return to Title > Yes): it depends on the screens' cursors and
  animations.
