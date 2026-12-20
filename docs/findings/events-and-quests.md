# Events, quests, time and pausing

The event manager and how the module ends or starts an event, the quest manager, the clock, and the pause manager.

## Ending the running event

*1.0.0; 1.1.1 addresses in brackets; checked in game on 1.0.0.*

- **The event manager:** M = `[[main+0x4C183E8]]` [`[[main+0x4C7E090]]`] (`event_mgr_ptr`). E = `[M+0x68]` is the
  running event (0: none; the same value as `[[main+0x4E94840]+0x68]`, [Where a load puts Link](ground-and-voids.md#where-a-load-puts-link-the-restart-point-savepos-and-the-safe-place-search)). E holds its flows: pointers at
  `E+0xEB8`, count (s32) at `E+0xEB0`, current index (u32) at `E+0xF18`. A flow's name is a `char *` at `flow+0x8`,
  its player P at `flow+0x220`, and a u64 of flags at `flow+0x3B8`:
  - bit 11 (`0x800`): stop. Set by `main+0x3ADD5B0(flow)`.
  - bit 12 (and 13): ended by the flowchart. Set by `main+0x3ADD5C0(flow, bool)`, which also sets bit 11 of
    `[flow+0x228]+0x1F8`.
  - bits 25-26: a timeline is playing (below).
- **The event's update** [`main+0x3B3BB68`] calls the current flow's P slot 3; when it
  reports done, it moves on to the flow named at `[flow+0x98]` unless bits 11-12 are set.
- **Two kinds of event:**
  - **Timeline** (a played-back cutscene): the flow's bit 25 is set while its timeline plays. The flow's vtable (1.1.1
    `main+0x4C62D58`) starts the timeline with slot 18 `main+0x3AE1D60` [`main+0x3B3F460`] (time `flow+0x3F8` and the
    timeline player `[flow+0x3E0]` back to 0, then `main+0x3ADD7D0(flow, true)` [`main+0x3B3AF50`] sets bit 25),
    advances it with slot 20 and clears bits 25, 26 and 28 at its end with slot 21. Calling slot 18 on a running
    event restarts its timeline.
  - **Flowchart** (camera moves and text boxes): bit 25 is never set. Kakariko Village's first arrival
    (`Dm_Kakariko_0000`, flags `0x80004083`) and Impa's farewell (`HyruleField_DoorOfTime_SendOff` >
    `Dm_HrlField_0020`) are flowcharts.
- **The game's skip** (timelines only): `SeqOneShotEventRequestForceSkip` (vtable `main+0x4B4B678`, slot 39
  `main+0x32729D0` [`main+0x4BB0970`, `main+0x32D1890`]) and `SeqExecuteEventForceSkipAndWaitFinish` (enter
  `main+0x3260700`, update `main+0x3260770` [`main+0x32BF870`, `main+0x32BF8E0`]) call `main+0x3ADD7B0(flow)`
  [`main+0x3B3AF30`] on the current flow: P's vtable slot 11, `main+0x3AE3F30` [`main+0x3B41630`] for P vtables
  `main+0x4ABC640`, `main+0x4BFD318` [`main+0x4B21610`, `main+0x4C62F20`]:
  ```
  if (P+0x2C == 3 /* playing; slot 8 */ && [P+0x10]+0x3B8 bit 25 /* timeline playing */
      && main+0x3AE2F40([P+0x20]))  /* [main+0x3B40640]: settings object (slot 9) +0x1A6 == 0 and +0x1A5 < 1 */
    P+0x28 |= 0x20;                /* skip requested */
  ```
  The WaitFinish update repeats it every 180 updates until `[M+0x68]` is 0 and `M+0xB8` bit 14 is clear. Only the
  title sequences use these nodes (`Sequence/BeforeTitle(.110)`, `CloseTitle(.110)`).
- **The manager's cancel** (any event): in its update's loop over events (`M+0x278`, `main+0x3AEE85C`), an event
  without `E+0xF24` set is cancelled when `M+0xB8` bit 2 is set (all events) or bit 3 is set and it is the running
  event: `main+0x3ADD5B0` on the current flow (bit 11) and `E+0xF24` = 1. The node runner (`main+0xE52450`) then
  drops the flow, and the event is gone the next frame (both flowcharts above, checked in game). A flowchart's own
  end (`main+0xE53114`) does the same with `main+0x3ADD5C0(flow, true)`.
- **No other event starts while one runs** [`main+0xD7A9D0`, the acceptance behind the request submit]: a request
  is refused when `M+0xB8` bit 0 is set, when the running event's name at `[M+0xC0]` differs from its own, or
  whenever `[M+0x68]` ≠ 0 and it isn't a sub-event. The `PrioritySetting` priorities (table `main+0x3F6FCF0`
  [1.1.1]: 1, 10, 50, 300, 400, 600, 999; lower wins) only decide between queued requests (`M+0x300`) while nothing
  runs. So a warp or map reload can't interrupt an event (checked in game: refused, `M+0xB8` = `0x28000`).
- **Settings:**
  - `SkipSetting.IsDisableSkip` (`engine__event__SkipSetting`, byte `+0x39`): set only by the component
    `Event/EventSetting/EventSettingComponent/SkipSetting/DisableSkip`, used by `Dm_Kokiri_0000`, `Dm_Title_0005` and
    `Dm_StaffCredit_0005`. The force skip and the cancel don't read it.
  - Skip settings named in main but used by no event file, AINB or event flow in romfs: `IsEventSkipedMostRecent`,
    `IsStopByEventSkip`, `BgmsStopOnEventSkip`, `IsSkipAutoPlayNextEvent`, `IsASEventSkipOnlyAttack`,
    `IsASEventSkipPosUpdate`. `IsNotOpenIfSkipedMostRecent` is used once, by `AI/MiniGameNpcCommon.event.root.ainb`.
  - A screen named `UIEventSkipScreen` exists (`main+0x33DC040` [1.1.1]); what opens it wasn't traced.
- **Story flags:** an event ended early doesn't run the rest of its flowchart, so its later GameData writes and the
  `HavePlayedEvent.<event>` the game sets when it plays may be missing; the flag log (`features/debug/flaglog.cpp`) shows which.
- **`features/scene/eventskip.cpp`** (scene > end cutscene): skips every flow with bit 25 set (with the bounds checks, repeated every
  180 frames like the WaitFinish node, up to 1800 frames); an event with no timeline gets the manager's cancel. It
  logs each flow on the first press (`eventskip: flow i/n ...`) and when the event is gone.

## Starting an event by name, and its starter

*1.1.1; 1.0.0 addresses in brackets, its offsets the same; checked in game on 1.1.1.*

- Found by NovaOOT/OOT-PC (MIT; `runtime/debug_warp.c`), which starts events the way `SeqOneShotRequestEvent`
  does: a request of 0x1B20 bytes made by `main+0xD79F10` [`0xD3C9A0`], the event's name written into the text
  whose `char *` is at request`+0x1A90` (its capacity, s32, at `+0x1A98`), then `main+0xD7A820` [`0xD3D2B0`]
  (event manager `[[main+event_mgr_ptr]]`, the request): bit 0 of the result is accepted.
- **The name** is a row of `RSDB/EventSetting.Product.111.rstbl.byml`: the flowchart, its entry point and how the
  event's actors are placed (`StarterPos`: at the starter). Example: `Item_Bottle_TutorialEvent_Animal_Insect_GetEvent`,
  the potion shop's bottle task end (flowchart `Npc_Hylia_020_Shop_Child`, run by the bottle's `Dm_SY_InsertBottle`
  once `Market_Item_Bottle_TutorialEvent_Started` is set): the shopkeeper comes to Link, wherever he is.
- **The starter** is in the request at `+0x1918`: a row-major 3×4 transform (rotation rows with the position in
  each row's fourth float), then at `+0x1918+0x38` the starter's actor handle (`+0x08` the handle's entry, `+0x10`
  its id; -1 for none). The event's actors are made when the manager takes the request, so it must be filled
  before the call: written into the running event afterwards it does nothing. With no starter the event uses the
  world's origin (the shopkeeper there, and Link voided out).
- **An actor's handle entry** is the pointer at actor`+0x1B0`; the entry holds the actor at `+0x40` and its id
  (u32) at `+0x48`. The same on 1.0.0: the code that lets an actor's entry go (1.1.1 `main+0x1A5AE0` [`0x164860`], the same
  in both builds) clears `+0x40`, sets the id to -1 and clears actor`+0x1B0`; the request's constructor, which
  puts the identity transform at `+0x1918`, is the same in both builds too.
- Checked: `event Item_Bottle_TutorialEvent_Animal_Insect_GetEvent here` in Castle Town puts the shopkeeper in
  front of Link and Link 2 m from where he stood along his facing, turned round (the event's own placement);
  `actor Npc_Hylia_Zelda_Child` does the same in front of Zelda. The boot event fields
  (`Sequence_ReservedBootEventName`, `EventStarterName`) start an event only through a map load with a real
  `StartPos` starter, so they can't do this.

## Quest stages: the ChallengeMgr

*V131072; from the disassembly, checked in game 19th November 2026.*

A quest's stage is a GameData Enum (`Step_<name>`, the **story** menu's values), but the game's **ChallengeMgr**
keeps every quest's stage itself and reads GameData back only after a save load (leo's finding in #practicerom).
Writing the Enum alone changes what reads GameData (dialogue choices, expression flags) and not what asks the
manager: NPC schedules (`AISchedule`) and the stage's own events.

- **The instance:** `*[main+0x4E29950]` (`SeqOneShotChallengeSyncToGameData`'s work, `main+0xD8D000`, loads it
  through GOT `main+0x4C7F9F0`). Its quests are in three lists of 352-byte entries, count (s32) and array at
  `+0x40`/`+0x48`, `+0x50`/`+0x58`, `+0x60`/`+0x68`. In an entry: `+0x08` the quest's key, murmur3 of its name
  without `Step_` (`Meet_DekuTree` 0x4DBCA27F); `+0x10` the stage (murmur3 of its name); `+0x16` flags (u16; 0x400
  a new stage is queued); `+0xA0` the GameData field (murmur3 of `Step_<name>`); `+0xA4` the queued stage.
- **Setting a stage:** `main+0x2CF54A0` (mgr, quest key, stage, flag, reset, force), what
  `OneShotChallengeSetStep` (`main+0x28BE1A0`) calls. It finds the entry by key, refuses (returns false) when the
  quest is at NotReady or Complete unless `force`, and otherwise queues the stage (`+0xA4`, flags 0x400; `flag`
  clears 0x8 instead of setting it; `reset` marks the stage's sub-entries); the manager's update
  (`main+0x2CF3E6C`) makes the change and writes GameData. `TriggerChallengeSetStep`'s path calls it with 0, 0, 0.
- **Re-reading GameData:** `mgr+0x72 = 1` (what `SeqOneShotChallengeSyncToGameData` does, unless `mgr+0x75` bit 0)
  makes the next update read every quest's field and queue the stages that differ, then clear the byte.

The story menu sets a stage through `main+0x2CF54A0` (with force) where the build's addresses are known, else it
writes GameData. Checked in Lichii on 1.1.1, Kokiri Forest save: the manager held the new stage two frames after
the menu set it, and the game wrote GameData itself; with **deku tree** set to complete and the map reloaded, the
game played its own "Deku Tree completed" scene (`KokiriForest_Get_StoneOfForest_Completed_Event`, which clears
`KokiriForest_Npc_Kokiri_Mido_Child_Blocker`), and after one more reload Mido no longer stood on the path to the Deku
Tree. Writing the Enum alone, as before, left the manager at Ready: no scene, and Mido still blocked.

- **1.0.0** (22nd November 2026, from a memory dump): the instance `*[main+0x4DB9998]`, through GOT `main+0x4C19D48`
  (v131072's loads of its GOT slot matched, 10 of 10 agreeing); the set-step `main+0x2CA16F0` (v131072's matched by
  masked signature, unique over 64 words, and again over 40 instructions; leo gives the same address, and #43 found both separately). The set-step's
  code is the same, so the manager's fields it uses are at the same offsets.

### The ChallengeMgr on save loads and memfiles

*Both builds; 1.0.0 addresses, 1.1.1 in brackets.*

- 1.0.0's update is `main+0x2CA00BC`; its instance and set-step are above. Every offset below is the same in both
  builds.
- The update (vtable slot `+0x10`, `main+0x2CA00B0` [`0x2CF3E60`]) does nothing until `+0x70` is 1 (set once by the
  init). With `+0x72` = 1 it compares every quest's GameData field with its stage and applies any that differ, in
  either direction, without set-step's NotReady/Complete refusal (and without flagging a regression at `+0x71`);
  a field that isn't found is left alone. It then clears `+0x72` and `+0x73` together (`strh wzr`).
- `+0x73` (SetChallengeMgrSaveLoading, work [`0x32E0100`]: set unconditionally) is read before each stage change:
  set, the change is made quietly. `+0x75` bit 0 skips the resync (SyncToGameData's helper `main+0xD468F0`
  [`0xD8D040`]: `if (!(+0x75 & 1)) +0x72 = 1`); nothing in main sets it.
- **A save load** (`OnLoadGameSaveData.module`, run by the title's continue, the pause menu's Load and the game
  over retry): the GameData resets, `OnResetGameData` (SetChallengeMgrSaveLoading), the deserializer, then
  `AfterLoadSaveData`: SetSavedSelectedChallenge (work `main+0x3289D20` [`0x32E8D50`]: reads UInt `0x2029D3D8` and
  selects that quest, `main+0x2CA1A00` [`0x2CF57B0`], or none, `main+0x2CA19C0` [`0x2CF5770`]), WorldMgr's and NaviMgr's
  on-load, ..., then SyncToGameData; the map load follows.
- A memfile restores GameData through the deserializer alone, so the manager kept its stages: loading one taken
  after Ganondorf into the castle collapse on a fresh boot left Zelda standing. features/saves/memfile.cpp (quests_on_load) now
  does what the save load does after WorldMgr's and NaviMgr's on-load: the selected quest, `+0x73`, then `+0x72`.

## The time of day: the WorldMgr's clock, and when it runs

*Both builds; 1.0.0 addresses; checked in game on both, 24th November 2026.*

- **`WorldMgr` (time of day is not pulled automatically from GameData on map load):** `wm = [[main+0x4C18BF0]]`
  [`[[main+0x4C7E898]]`]. `[wm+0x578]` is the clock object, whose vtable slot `+0x30` returns the seconds into the day.
  `setTime(wm, seconds)` is at `main+0x33F1580` [`main+0x34522D0`] (called by `ExecuteWmSetTime`); `onSave(wm)` is at
  `main+0x33F1410` [`main+0x3452160`] (flushes live clock/weather into GameData before save serialization); `onLoad(wm)`
  is at `main+0x33F1300` [`main+0x3452050`].
- **Setting it** (features/scene/timeofday.cpp, features/saves/memfile.cpp; `wm = [[main+wm_ptr]]`): `setTime` doesn't set
  the clock itself: it calls `main+0xEC1F10` on `[wm+0x510]`, which stores the seconds at `+0x48` (and `-1` at `+0x4C`)
  and sets request bits in the flags at `+8`. The WorldMgr's update applies the request later.
- **Before the story starts the clock** the clock reads exactly 06:00, doesn't move, and every request is ignored
  (the user's early save, Hyrule Field, both builds). Talking to Kaepora Gaebora in Hyrule Field on leaving the Lost
  Woods starts it, and so does Impa's escort after Zelda's Lullaby (from the user). On a later save (Goron City)
  setting the hour and minute, the presets and freezing (setting it back every 10 frames) all work.
- **What starts it isn't found yet.** Ruled out:
  - Kaepora's flow (`HyruleField_Goto_HyruleCastle_Kaepora`, flowchart `Goto_HyruleCastle`) writes no GameData of its
    own: it plays `Dm_HrlField_0010`, whose only clock actions are
    `EventWorldManagerController.EventTrigger_SetTime(7:30, then 7:00)`, and moves the quest `Goto_HyruleCastle` to
    Step02. Impa's escort cutscene (`Dm_HrlField_0020`) has no clock action at all, so the switch is probably a
    condition the WorldMgr checks rather than something either event sets.
  - Setting `Goto_HyruleCastle` to Step02, and `DoorOfTime` to Ready and to Step01, in memory (story menu) didn't start
    the clock at once. No map was reloaded afterwards (that might autosave the changed story state).
  - `IsWorldTimeStop` and `IsDisableTimeProgress` are strings in main but not GameData (no field has their hashes).
    `HyruleField_Child`'s GameBancParam and WorldParam have no time switch (the WorldParam's `$parent`,
    `MainField`, isn't a loose romfs file).
- **Next:** the same quest steps followed by a map reload, or watching `[wm+0x510]+8` / `+0x48` with the GDB stub to
  find what applies or drops the request.

## Pausing: the pause manager

- **The `Sequence_*Pause*` values only keep count.** Opening the map (Minus) or the pause screen (Plus) sets
  `PreGamePauseRequestCount` and `IsPreGamePause` to 1, about 60 ms later `GamePauseRequestCount` and `IsPause` to 1
  with the pre request back to 0; closing puts both back to 0 with a one-frame `PostGamePauseRequestCount` and
  `IsPostGamePause`. A dialogue changes none of them. The menu starts to fade in with the pre request, so
  **settings > hide in game menus** hides the HUD from `IsPreGamePause` / `PreGamePauseRequestCount` on
  (`GameData::game_pausing`); waiting for `IsPause` left it over the menu for a few frames. They belong to the sequence graphs `ChangeGamePause.module`,
  `ChangePreGamePause.module` and `ChangePostGamePause.module`: on input `IsPause` they add or take 1 from the count,
  at 1 run `SeqOneShotRequestPause` with `PauseType` `GamePause`, back at 0 `SeqOneShotReleasePause`, and below 0
  raise an app error ("[Seq]GamePause underflow, please report"). Callers: `GamePauseOn`/`Off`,
  `PlusMinusPauseOff`, `OcarinaPauseOn`/`Off`, `ShortCutPauseOn`/`Off`.
- Writing the `Sequence_*Pause*` GameData values (`GamePauseRequestCount` at 1 for 2 s, `PreGamePauseRequestCount`
  at 1 for 20 s): nothing happens. They only keep count for the pause graphs (above). **Don't leave one changed**
  (debug > pause research can): at 1, the game's own pause screen and menus would skip their real pause request.
- **The item wheel pauses exactly like the pause screen** (`ShortCutPauseOn` runs `ChangePreGamePause` and
  `GamePauseOn`: the same values, at the same times). What tells them apart is an unnamed Enum, `0x578D41E1`
  (values `None`, `ItemMenu`, `EquipmentMenu`, `CollectMenu`, `SystemMenu`, `Save`, `Load`, `Option`, `ActionGuide`,
  `ToTitle`, `WorldMap`, `DungeonMap`, `FieldMap`, `UnopenMap`, `ChallengeMenu`, `ChallengeMenuFullScreen`,
  `ImportantMenu`, `Ocarina`, `Title`, `Loading`, `GameOver`): the menu screen that's up. Logged in Lichii
  (debug > pause research, 2026-11-15): the wheel left it `None`; Plus set `ItemMenu` and Minus `UnopenMap` one
  frame after the pre request, back to `None` with the post request. The wheel's own fields (`UI_IsNeedOpenShortCut`,
  `UI_IsShortCutBCancel`, `UI_CurrentShortCutCategory`, `Sequence_ShortCutOpenHoldCounter`) didn't change.
  **hide in game menus** now also needs it to be other than `None` (`GameData::game_menu_screen`); paused with it `None`
  (the wheel), **hide over item wheel** decides instead.
- **The pause manager** is `*[main+0x4e97e38]`: `+0x00` the number of pause types (20), `+0x08` the type table,
  sorted by ID, 0x20 bytes per type: `+0x00` name, `+0x08` ID (MurmurHash3 of the name), `+0x0C`, `+0x10`
  and `+0x14` bitmasks (what the type stops: [the masks](#the-world-stopped-while-the-game-draws-the-pause-managers-masks)), `+0x1C` the request count (bit 31 is a separate flag; keep it). `+0x48`
  is a listener whose notify function (`main+0xafba60`) is an empty `ret`.
- `SeqOneShotRequestPause` (vtable `main+0x4c6e208`, work in slot 39 at `main+0x3bb4260`) turns `PauseType` into an
  ID and calls `main+0xafb980`, which finds the type, adds 1 to its count atomically and notifies the listener.
  Release is the next function, `main+0xafba70`. So a pause is just a count above 0, and raising one from outside the
  game works like the game's own request. From inside, those two functions are the ones to call (their arguments
  weren't traced).
- The 20 types: `ResetGimmickFromScript`, `LoadingPause`, `UpdateBancResource`, `DebugPause`, `SceneBeginning`,
  `EventPlayMovie`, `EventDisableController_Camera`, `EventSetupOrRestore`, `WarpPause`, `PostGamePause`,
  `SystemPauseWhileLoading`, `UpdateResourcePause`, `EventBancChangePause`, `ResetGimmick`, `PreGamePause`,
  `GameOverPause`, `GamePause`, `EventDisableController`, `SceneTransition`, `ClickPause`. IDs: `GamePause`
  `0xba597383`, `EventDisableController` `0xd468c7d1`, `EventDisableController_Camera` `0x5cf23aab`, `DebugPause`
  `0x2d67e2da`, `ClickPause` `0xfbad2d6a`.
- **Tested in Lichii**, a count raised to 1 from outside and back to 0:
  - `EventDisableController`: Link ignores the controller while the world keeps moving (gz's menu behaviour). It
    was raised and lowered for each of 16 menu opens in one session, while the game's own events raised and lowered
    it too, with no trouble.
  - `GamePause`: everything stops like the pause screen and the game keeps drawing, but some objects disappear while
    it lasts (the game's pause screen hides that behind a captured picture).

## The world stopped while the game draws: the pause manager's masks

*1.1.1; checked in game, 27th November 2026; 1.0.0 not checked.*

- **What the game's systems read** is the pause manager's `+0x30`: three words, the OR of the masks
  (`+0x0C`, `+0x10`, `+0x14`) of the types whose count is above 0, worked out once a frame after the module's frame
  hook. So a count raised by the module took effect a frame late (raised while frame advance held the game, the next
  frame still played); working the three words out at once as well (game/pause_mgr.cpp) makes it the very next frame, both
  ways. Checked with a boomerang in flight: held, raised, 30 frames drawn, lowered, held: the same position, and one
  step moved it one frame's worth.
- **Masks** (1.1.1): `GamePause` `7f3a9f14 2c9022af 0001269f`, `DebugPause` `7c2f4ab0 a698251f 0001e28d`,
  `ClickPause` `782f4820 a698252f 0001e28f`. Tried by giving `DebugPause` other masks (remote `pausetype <type> masks`)
  and raising it, the free camera flown, the actors within 30 m compared before and after:
  - `DebugPause`'s own: everything stopped (Navi too), but so is the game's camera: its view isn't built at all (the
    render camera's matrix function, [A free camera](camera-and-rendering.md#a-free-camera-the-render-cameras-matrix-and-what-the-world-is-streamed-round), isn't called), so the free camera's doesn't show.
  - `GamePause`'s: everything stopped and the view goes on, but Link isn't drawn. The third word's `0x10` is what
    hides him (and, alone, what stops him).
  - `DebugPause`'s with the third word's `0x2` (or `0x400`) as well: everything stopped, Link drawn, lighting as
    ever. The game still doesn't build its view, but the free camera builds it itself where the game's call would
    (the camera's own `+0x08`, as its matrix function's out), so its view shows. Used for frame advance's camera
    tools (app/runtime.cpp, `game::pause_freeze`).
  - The shared bits alone (`DebugPause` and `GamePause`'s AND) don't stop Link's pose; `GamePause`'s without its two
    `0x10`s leave the actors running. With the second word's `DebugPause`-only bits added to that, everything
    stopped but the lighting went white (its exposure).
- **What isn't drawn while stopped:** an actor off the screen when the world stopped (Malon and the Gossip Stone at
  Hyrule Castle, seen from the free camera) isn't drawn until it runs again, with every mask that stops it; one on the
  screen stays drawn. Its visibility is evidently worked out in its own update.
- **The game's camera** doesn't run while stopped, so its view isn't built again when the free camera goes off:
  features/debug/freecam.cpp keeps the game's eye, look-at and up (as its camera last set them) and puts them back and builds the view
  itself.
