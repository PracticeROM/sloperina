# Items, equipment and the game's UI

Giving and removing items, what Link wears, the HUD and the pause screens, the message window and the item wheel.

## Game functions and objects

| Address | What | Signature / notes |
|---|---|---|
| `main+0x163d20` | GameData GetInt | `(mgr, &out, hash)`; `mgr = *[main+0x4c7e180]` |
| `main+0x163b70` | GameData SetInt | `(mgr, value, hash)` |
| `main+0x110d570` | AddPouch (give) | see [the code patch](history.md#the-code-patch-and-its-request-protocol); negative counts do nothing |
| `main+0x33a4fa0` | Remove from pouch | `(pouch mgr, &name, count, 0, 0, 0)`; also re-applies Link's gear via `0xf201b0` |
| `main+0x2df6c80` | Create one equipment slot on Link | `(equipment component, slot)`; reads `PlayerStatus.Equip*`; slot `0xd` = ocarina. Doesn't take gear off |
| `main+0xf201b0` | Re-apply all of Link's gear | `(owner, 0)`; owner holds the component at `+0x470`; takes off empty slots |
| `main+0xa77ff0` | HUD screen method 98 | `(screen)`; redraws the HUD, turns the D-pad on |
| `main+0x33e12c0` | Map screen method 98 | `(screen)`; re-reads the dungeon flags |
| `main+0x837240` | UI manager: screen by hash | `(ui mgr, hash)`; HUD hash `0x5c7f1c3c` |

Objects:

- **Link's equipment component**: vtable `main+0x4b49698`, `+0x18` = Link's actor (`game.equip_component`; several
  actors have one, match the owner).
- **Its owner**: vtable `main+0x4bdfe68`, component at `+0x470` (`game.equip_owner`).
- **UI manager**: `*[main+0x4c7e098]`; screen count at `+8`, screen array at `+0x10`. **Every UI screen's virtual
  method 98 (`vtable+0x310`) is its "refresh contents"** — what opening it or unpausing runs.
  `patch.refresh_screen(game, vtable)` calls it. HUD (PlayerStatus screen) = vtable `main+0x4beb710`, holds the
  D-pad widget (vtable `main+0x4be1068`) at `+0x330`; pause map screen = vtable `main+0x4be8300`.
- **Link's equipment owner and component (`game/link.cpp`):**
  - Callers of `equip_all_fn` (`1.0.0`: `0xEE0840`, `1.1.1`: `0xF201B0`) pass `owner = *(*(main + pouch_mgr_ptr))`
    (`1.0.0`: `0x4C18428`, `1.1.1`: `0x4C7E0D0`; vtable `vt_equip_owner`), and `equip_all_fn` reads
    `component = *(owner + 0x470)` (vtable `vt_equip`, `+0x18 == link_actor()`).

## Magic

- The real current magic lives in the magic meter object (holds the hashes of `Current magic` / `Magic capacity` at
  +0x38/+0x3C, value at +0x44). Every frame the game writes `clamp(value, 0, capacity)` into the save field, so
  writing only the field is undone (`game.set_magic` writes both). Capacity 0 = no meter; 240 normal, 480 double.
- **Magic meter (`features/link/cheats.cpp`):**
  - Inline inside Link's player component at `[[link_actor() + 0x270] + 0x358] + 0x1B78` (`1.0.0`: `0x421030`
    called by `0x6DD260`/`0x6DDB68`; `1.1.1`: `0x1639B0` called by `0x608CD0`/`0x6095D8`). Value at `+0x44`,
    hashes at `+0x38`.

## Ocarina shows on the D-pad but doesn't play

- **Symptom:** after giving the ocarina (pouch count, `IsGet`, `EquipOcarina`), the D-pad shows it but pressing the
  button does nothing. Area reloads, the ocarina tutorial flag, `IsEquipDirect` either way, and matching every
  tutorial flag to a working save made no difference.
- **Cause:** Link's usable gear is a separate object. Pouch data and `PlayerStatus.Equip*` are only data; the game
  creates the object with `main+0x2df6c80(equipment component, slot)`, which reads the slot's `PlayerStatus.Equip*`
  name (slot `0xd` = `EquipOcarina`). The full set is applied in slots 0, 6–10, 0xd–0x10 by `main+0xf201bc`.
- **Fix:** set `EquipOcarina`, give through the patch (Saria's way, `IsEquipDirect = 0`), then call
  `main+0x2df6c80(component, 0xd)` through the call request (`patch.give_gear`). Link then wears it at his waist.
- **Found by:** the string `EquipOcarina` is referenced once, in `main+0x2df6c80`; its callers apply every equip
  slot in turn.

## D-pad / HUD doesn't redraw until a pause

- **Symptom:** after a give, the D-pad (and the ocarina on it) only appears after pausing.
- **Cause:** pausing/unpausing calls the HUD screen's virtual method 98 (`main+0xa77ff0`, via `main+0xd212c0`),
  which rebuilds the HUD and turns the D-pad on.
- **Fix:** call `main+0xa77ff0(HUD screen)` after the give (`patch.give_gear`).
- **Found by:** snapshot of the D-pad widget before/after a pause (bytes `+0x28` 0→2, `+0x2a` 0→1, `+0x189` 1→0),
  then GDB write watchpoints on them (`tools/dpadwatch.py`) caught the call chain from the pause.

## Unticking the ocarina leaves it with Link

- **Cause / fix:** AddPouch with a negative count does nothing; the game's node uses `main+0x33a4fa0` for removals.
  The single-slot call doesn't take gear off; the full re-apply `main+0xf201b0(owner, 0)` does once the slot is
  empty. So: empty `EquipOcarina`, remove (patch v8), re-apply, redraw the HUD, clear `IsGet`.
- **Found by:** event scripts with `Num=-1` (`tools/evdump.py`), then the node's code (`main+0x28b4a70`).

## Unticking worn gear leaves Link wearing it

- **Fix:** if `PlayerStatus.Equip<slot>` is that item, empty it and call `main+0xf201b0(owner, 0)` + HUD redraw
  (`patch.unequip`). Gear itself stays plain data: the player equips it in the pause menu, which runs the game's
  own equip code.

## Unticking an item leaves it on an item button

- **Fix:** set any of the four button Enums holding it to `Empty`, then redraw the HUD (`patch.clear_buttons`).
- **Gotcha:** the in-game item wheel keeps its own copy of the buttons and writes it back when it closes, so a clear
  done while it's open is undone. `clear_buttons` keeps watching for 2 minutes while the item stays unticked.

## Upgrades (wallet, bags, quiver, strength, scale, magic, double defense) don't take

- **Symptom:** the capacity/depth number changes but the pause screen still shows the old item (e.g. Kokiri wallet
  with a 500 capacity).
- **Cause:** the game's screens and story checks use pouch items, not the numbers (e.g. the Lost Woods scrub runs
  `EventQueryIsExistInPouch(Item_Wallet_Medium)`).
- **Fix:** hold the matching item through the game's add/remove code (`patch.UPGRADES`, `patch.set_upgrade`) and still
  write the number. Item names: `Item_StickBag_*`, `Item_NutBag_*`, `Item_BulletBag_*`, `Item_BombBag_*`,
  `Item_Quiver_*`, `Item_Wallet_*` (Small/Medium/Large), `Item_Scale_Silver/Gold`, `Item_FairyBless_MP/MPDouble/
  DefenseDouble`, `Armor_Child_Gauntlet_Goron`, `Armor_Adult_Gauntlet_Silver/Gold`. Wallet verified in game.

## Dungeon map / compass don't show

- **Symptom:** the map screen shows "???" after ticking the map.
- **Cause 1:** entering a dungeon through the menu's warp leaves no explored room registered, so the map screen shows
  "???" whatever you own. Entering through the door works. (Without the map the screen shows explored rooms; with
  it, the whole layout.)
- **Cause 2:** the map screen reads the flags when it opens. Ticking while it's open needs a refresh.
- **Fix:** the flags `DungeonInfo.<Dungeon>.IsGet*` are all that's needed; after a toggle the menu calls the map
  screen's method 98 (`main+0x33e12c0`, `patch.refresh_screen`).
- **Found by:** GDB read watchpoint on the `IsGetMap` value (`tools/readwatch.py`): the map screen reads it on open
  at `main+0x33e158c` and `main+0xb2a2c4`.

## The message window and the item wheel

*1.1.1, read live in Lichii 23rd November 2026; 1.0.0 the same, from its code.*

- Both are screens of the UI manager ([Game functions and objects](#game-functions-and-objects), `[[main+ui_mgr_ptr]]`: count at `+0x8`, the screens' array at `+0x10`),
  kept all the time whether shown or not. A screen's layout name is the `char *` at screen`+0x178`: the message
  window is `MessageDialog_00`, the item wheel `ShortCut_00`.
- **The message window's state** is the u32 at `+0x2F8`: 2 the text typing, 3 all shown and waiting for A, 6 turning
  to the next page after A, 5 the choices appearing, 4 a choice up, 12 closed. Measured by comparing the screen
  through a soldier's talk with a choice (Castle Town) and the potion shop's. At 4 the u8 at `+0x1AC` is the
  cursor (0 = the first option). The message's id is the `char *` at `+0x4B8`:
  `EventFlowMsg/<flowchart>:<label>` (`EventFlowMsg/Npc_Hylia_Soldier_008_Child:Talk_03`).
- **The item wheel's phase** is the high u16 of the u32 at `+0x1A4`: 0 closed, 1 opening, 2 open. The wheel takes
  the stick only at 2: a stick pushed during 1 picks nothing. It doesn't open while Link is still moving (after a
  warp he slides in for a few frames).
- `game/nav_state.cpp` reads both (`status`'s `dialog`, `msg` and `wheel`; `wait until dialog`/`choice`/`wheel`; `talk`,
  `choose`). The menu screen that's up is the Enum `0x578D41E1` of [Pausing](events-and-quests.md#pausing-the-pause-manager) (`status`'s `screen`).
- **1.0.0** (not run: from its code, through the two builds' function pairs, all with the same code in both): a UI
  screen's constructor (1.1.1 `main+0x67EB40` [`0x68D580`]) writes `+0x178`, `+0x1A4` and the cursor's `+0x1AC`
  (in the u64 at `+0x1A8`); the message window's (`main+0xA66FD0` [`0xAF96E0`]) sets the state to 12 and
  `+0x4B8`; its destructor (`main+0x33E71B0` [`0x3386C60`]) frees 0x6B0 bytes in both. The state is read at `+0x2F8`
  in `main+0x33E88B0` [`0x3388360`]. So the window's layout is the same in both builds.
- The ZR item (`status`'s `zr`) is the item button's own value, not a GameData field: a bottle's content (bug,
  fish...) shows in the bottle's GameData field, which is what `wait until value` reads.

## What didn't work

Each of these was tried and verified not to help:

- `SeqOneShotResetPlayerStatus` flags (HUD screen `+0x384 = -1`, `+0x388 = 1`): consumed, but no redraw.
- `main+0xe35440(screen)` (the "event end in" routine): no redraw.
- `IsEquipDirect = 1` vs `0`: neither makes the ocarina playable on its own ([Ocarina shows on the D-pad but doesn't play](#ocarina-shows-on-the-d-pad-but-doesnt-play)).
- Reloading the area (warp): doesn't create the ocarina on Link.
- `ActionGuide_IsEnd.Ocarina` / shortcut tutorial flags: unrelated to the ocarina playing.
- AddPouch with a negative count: does nothing.
- `main+0x2df6c80` with an empty slot: doesn't take gear off.
- AddPouch with `Item_Dungeon_Map/Compass/BossKey/SmallKey`: sets none of the dungeon flags.

## Open

- Warping into a dungeon doesn't register the current room, so the map screen shows "???" until you walk through a
  door. Leads: DungeonMgr ([The scene's managers](maps-and-warps.md#the-scenes-managers)) and
  [what wakes a room](maps-and-warps.md#a-maps-places-dungeon-rooms-grottos-and-interiors-in-the-layouts).
- Upgrades other than the wallet are wired up ([Upgrades (wallet, bags, quiver, strength, scale, magic, double defense) don't take](#upgrades-wallet-bags-quiver-strength-scale-magic-double-defense-dont-take)) but not yet confirmed in game.
- Count items (sticks, nuts, bombs, bombchus, beans), bottles and masks aren't cleared from item buttons when
  removed.
- Unticking an ocarina leaves `ActionGuide_IsEnd.Navi` set (the D-pad stays, empty).
