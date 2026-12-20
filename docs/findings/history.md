# The Python overlay, and findings that were superseded

Kept so that nothing found is lost. The first part is how ootmenu, the Python overlay, worked; the other files still
name its functions where they are how something was found. The second part holds statements that a later finding
replaced or showed to be wrong, each with what replaced it.

## The Python overlay (ootmenu)

Most of this was found with ootmenu, the Python overlay sloperinaGZ replaced; its files (`game.py`, `patch.py`,
`gamedata.py`, `guestmem.py`, the GDB tools) are named below where they're how something was found. They're
archived outside the project (`ootmenu-python-overlay-2026-11-09.tar.gz`); the native code is in `src/`.

In the overlay, field hashes came from `gamedata.murmur3`, and "the patch" was its code patch (`patch.py`, source in
`tools/hook_asm.py`).

### Finding the game from outside

- Guest (Switch) addresses map linearly into Lichii's process: `host = guestbase + guest`. `game.Game` finds
  `guestbase` and the main module base (`game.M`, changes every launch) and checks them against a known pointer
  (`CHECK_OFF`/`CHECK_VAL_OFF` in `game.py`).
- Live access: `game.Game` — `get_field/set_field` (Int by hash), `get_bool/set_bool`, `get_typed/set_typed`
  (`"enum"`, `"float"`), `get_str/set_str` (String64 by `STR_IDX` key).

### The code patch and its request protocol

Lichii applies IPS/IPS32 patches from
`%APPDATA%\eden\load\0400486024DEC000\ootmenu\exefs\E0F3CCFAF50065AE4EA01EB5AEB13B1A45DA3348.ips` **at game start
only** (it translates and caches code; a running game never sees a new patch). Offsets in the file are main
offsets + 0x100 (module header). The menu installs/updates the file on start (`patch.install`) and checks the
running game's memory to see whether the current version is active (`patch.active`); it shows "patch updated,
please restart the game" until it is.

#### Request protocol (`patch.py`)

The menu writes a request into the mailbox Int `SimpleIntForMessage3` (`0xE670579A`); the hook reads it with the
game's GetInt, and if it's tagged, clears it with SetInt and acts:

```
value = 0x0CA7 << 16 | remove << 9 | IsEquipDirect << 8 | item      item = 1..len(ITEMS)
value = 0x0CA7 << 16 | 0x7F                                         call request
```

- **Give** (`patch.request_item`): AddPouch exactly as the `OneShotAddOrRemovePouchContent` event node does:
  `main+0x110d570(*[main+0x4c7e0d0], &name, 0, 1, 0, 0, 0, IsEquipDirect, [sp]=0)`, then its notify
  `main+0x110d0b0(*[main+0x4e6b718], &name, ok, 0)`. `name` is `{char* top; s32 size = 0x80; char buf[]}`.
- **Remove** (`remove=True`): `main+0x33a4fa0(pouch manager, &name, 1, 0, 0, 0)`, what the same node does for a
  negative count (at `main+0x28b5140`).
- **Call** (`patch.call_function(game, fn, x0, x1)`): the game calls `main+fn(x0, x1)` once. Function and arguments
  are passed in the other message scratch Ints (written immediately before the request).
- `patch.ITEMS` is the name table baked into the patch; **its order is the item numbering**, so changing it means a
  new patch version and a game restart.
- **Timing:** there is one request slot, and a request only runs while the game runs (the menu pauses the
  emulator). So every multi-step job goes through one worker, `patch.submit(key, fn, ...)`, which runs jobs in
  order and keeps only the newest pending job per key (scrolling through wallet sizes runs just the last one).
  `patch.wait_handled` waits as long as the game is paused and only gives up after the game has run ~4 s without
  taking the request. Before this, overlapping jobs interleaved on the slot (e.g. two wallet changes removing each
  other's items) and steps were abandoned after 10 s with the menu open.
- After each item request the hook also sets the `SeqOneShotResetPlayerStatus` flags (harmless, but they don't
  redraw anything, see [What didn't work](items-and-ui.md#what-didnt-work)).

#### Changing the patch

1. Edit `tools/hook_asm.py` (or `patch.ITEMS`), bump `patch.VERSION`.
2. `python -B tools/hook_asm.py` assembles it (needs `keystone-engine`, `capstone`) and prints the bytes; put them in
   `patch.HOOK_BYTES` and check it prints `matches patch.py: True`. Use `-B` and delete `__pycache__/patch*.pyc`
   between steps: a stale cached `patch` module once produced bytes for the old item table.
3. Restart the menu (installs the file), then restart the game.

### Requests misfire / vanish

- **Symptom:** requests sometimes didn't run; the game sometimes "gave" an item by itself.
- **Cause:** the mailbox `SimpleIntForMessage3` is also written by the game's save-date text (day of month).
- **Fix:** tag requests (`0x0CA7 << 16`); the hook ignores and doesn't clear anything else (patch v6).

### Levitate laggy with the air wall view on

- **Symptom:** with scene > collision > show air walls on, levitating (and input in general) felt laggy.
- **Measured** (the real App in a harness pretending Lichii is focused, Link hovering; the levitate thread's
  position writes counted):
  - View off: 240 writes/s, longest gap 6.5 ms, 1.3 ms per Tk tick.
  - View on: 88 writes/s with one **2.4 s stall**, 3.9 ms per tick (the stall didn't happen on every run).
  - The emulator's own frame rate was unaffected (51 frames/s with or without a 60 Hz see-through overlay).
- **Cause:** the levitate thread shares the process (and the GIL) with the Tk thread, which redrew every wall
  from scratch each tick. With Lichii in the foreground Windows favours it, so the overlay's threads get less
  CPU and the levitate loop misses its slots; while it isn't writing, gravity pulls Link down.
- **Fix:**
  - The process runs above normal priority (`win32.raise_priority`) and the levitate thread at highest
    (`win32.raise_thread_priority`); `sys.setswitchinterval(0.001)`.
  - The view caches each wall's world-space corners, projects each corner once, reuses canvas lines
    (`airwall.Painter`), redraws at most `AIRWALL_FPS` (30) times a second, and checks the picture's position
    twice a second.
  - The "inside a wall" test only runs when the view, its watch or the menu is showing.
  - Result: view on 168-176 writes/s, longest gap 11 ms, 1.4 ms per tick.
- **Also found:** the landing heal checked health once, 0.6 s after touching down, and once missed the damage
  (6 quarter hearts). It now watches for `LAND_HEAL_WINDOW` (1.5 s).

### After a warp, a fresh attach found the wrong memory

- **Symptom:** after a menu warp to LostWood_Child, a newly started tool (or ootmenu after a restart, or after
  the save data went missing for 3 s) reported "save data not found" and no Link, while the game was running.
- **Cause:** `_find_base` scans the process from low addresses for the self-referencing value at
  `main+CHECK_OFF`. Lichii also keeps the guest RAM as a flat backing store (the 14 GiB block `guestmem` uses),
  where the same value matches. That page had become readable, so it was found first: guestbase `0x4e1000`,
  main `0x1ae892d2000` instead of `0x2304c200000` / `0x8073a000`.
- **Fix:** `_valid_base` also needs Link's vtable (`main+VT_LINKOBJ_OFF`) to start with a function inside main.
  Vtable entries are absolute guest addresses, so this only holds in the real mapping.

### Upgrade choices (magic meter etc.) jumped between values

- **Symptom:** inventory > magic > magic meter wouldn't settle on 0 / 240 / 480; one burst of presses logged
  "= 0" then "= 480" in the same second and ended with neither magic item held.
- **Cause:** upgrades change the pouch through the game's own code (`patch.set_upgrade`), which only runs while
  the game runs; with the menu open the emulator is paused, so the request waits. The choice read the value back
  from the pouch, i.e. the old one, so every press stepped from the old value and queued a stale change.
- **Fix:** while a request for that setting is queued or running (`patch.pending`), the choice shows and steps
  from the value last chosen; the queue keeps only the newest request per setting, so the last choice is what
  gets applied. Applies to every upgrade choice (magic, wallet, bags, quiver).

## Superseded

### The document's old scope
The file once covered one build only. Sections now name the build their addresses are for.

> Applies to **Ocarina of Time (Switch 2), program `0400486024DEC000`, update v131072, main build
> `E0F3CCFAF50065AE4EA01EB5AEB13B1A45DA3348`**, running in **Lichii** (an Eden/yuzu fork, Windows). Other versions
> have different addresses.

### "Leads" that the module now uses
The old section 9 opened with the sentence below. Most of what it held (the pause manager, the scene's managers,
the ground map, the event manager and the rest) is used by sloperinaGZ now.

> Found from outside the game (memory reads and test writes in Lichii, static analysis of main) and not used by
> sloperinaGZ yet. Same build as everything else here.

### Finding Link's physics record by scanning the heap
Replaced by the direct path from Link's controller body ([Link's physics record](link-physics.md#links-physics-record)),
which `game::cct_motion_record()` follows.

- **Now:** levitate scans the heap like game.py (16 MiB per frame, regions nearest the actor first) for a match
  within 0.3 that is followed by float motion state, not doubles, and test-lifts each (at most 6). Not yet
  confirmed in game.

### Clearing the record's vertical velocity to stop the fast fall
Not enough: the controller keeps its own velocity. What works is in
[Releasing a float](link-physics.md#releasing-a-float-the-controllers-velocity-and-the-fall-history).

- **Fast fall after L3 release (fork 0.0.7):** the user reports a very fast fall when stopping
  levitation. Previously `drop()` stopped position writes without clearing any physics velocity.
  At that stage stored falling velocity was suspected but unconfirmed. That release cleared only the
  documented requested/post-collision y velocities (`record +0x2C/+0x44`, [Levitate floats Link through walls](link-physics.md#levitate-floats-link-through-walls)), once, after checking
  the record still follows Link, is readable/writable and has plausible motion state. It does not
  change position, horizontal velocity or gravity. Host tests cover the exact writes, L3/disable,
  invalid records and no further writes after release. The game may have additional momentum state;
  the user has now confirmed that 0.0.7 still drops too fast. Clearing these fields is insufficient;
  that attempt was insufficient.

### Frame advance through `GamePause`, with `DebugPause` untried
`DebugPause` has since been tried, and frame advance's camera tools use its masks with one more bit
([The world stopped while the game draws](events-and-quests.md#the-world-stopped-while-the-game-draws-the-pause-managers-masks)).

- For frame advance: `GamePause` stops the world without stopping the picture, with the missing objects as the
  catch. `DebugPause` and `ClickPause` look like debug leftovers and haven't been tried; either may be the
  developers' own stop.

### Statements about the ground map and void-outs
The void-out section was written before the ground map was decoded, and said:

- "The `.bpvsts` format isn't decoded." The chunks are decoded as loaded in memory: [Where Link voids out](ground-and-voids.md#where-link-voids-out-the-ground-map-its-two-probes-and-the-void-areas).
- Of the collision's user shape tag `Abyss` (PhiveConfig material presets `Floor_Abyss`, `Material_Sand_Abyss`,
  `Material_Metal_Spike_Abyss`): "exists, but no code reading it was found yet", listed under "Not the trigger". A floor
  tagged with it does void on touch, through P`+0x13E8` bit 4.
- Of the cell's attribute 8: "Probably `OutsideOuterBoundary` / `OuterBoundaryDist` (guess: attribute 8 isn't matched
  to a name)". The cell records' fields 20 and 21 carry the same rule and sit at those names' places in the attribute
  list.

### Other statements
- "features/link/levitate.cpp's search for Link's physics record is still a walk" (the heap walk section): it follows
  the direct path now.
- "Void-trigger visualization and optional levitation void immunity are still under investigation" (the float's
  release): both exist, as the void view and **link > no void outs**
  ([ground-and-voids.md](ground-and-voids.md)).
- The pause manager's `+0x0C` and `+0x10` "bitmasks (probably what the type stops)": there are three words, with
  `+0x14`, and they are what the type stops
  ([the masks](events-and-quests.md#the-world-stopped-while-the-game-draws-the-pause-managers-masks)).
- The save captions' reload and the open Load list's refresh were labelled "untested" and "proposal, untested" above
  the results that tested them ([Save captions](gamedata.md#save-captions-the-captionmgr-and-reloading-it)).
