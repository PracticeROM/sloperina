# The two builds and the code patch

sloperinaGZ supports the base game (1.0.0, package v65536) and the update (1.1.1, v131072). The same code sits at
different addresses in the two, and most struct layouts are shared.

## Base game support

*1.0.0, package v65536.*

- **Symptom:** The 1.1.1 IPS never matches the base build. Reusing the update's offsets would
  call or write unrelated locations.
- **Fix:** Ship one subsdk9 and two IPS32 patches. The loader chooses by main build ID. The
  module matches nnMain and MOD0, then checks the patch format, game revision, branch, and
  writable slot before installing the hook. Both stubs fall through to the game's original
  UnlockMutex when the slot is zero.
- **How:** Matched instruction sequences and callers across both executables, resolved the
  unlock import by name, followed code references to globals, and compared relocated vtable
  methods. The base hook is at main+0x3af2a6c, with executable padding at +0x3be6a00 and a
  slot at +0x4e2a070 after MOD0's bss end. The base item's event calls AddPouch and returns
  without the update's separate notification, so the base profile omits that call.
- **String64:** The base game's data puts Sequence_CurrentBanc at index 0x1d. The update puts
  it at 0x1f. This broke both the old anchor test and the warp fields at fixed indices.
  Both GetString64 implementations use the type at manager+0x608 and the value pointer at
  object+0x68 (stride 0x108). The module resolves strings by hash and checks the value's
  capacity and mapping. A failed warp fallback now ends the pending request.
- **Verified:** The port built on v0.0.1 ran on both revisions in Lichii. The loader selected the
  correct IPS, and the shared module initialized the frame, input, and drawing hooks. The menu
  opened on 1.0.0. A host-side read/write test used the different String64 indices from each build.
  Full in-game warping after the String64 fix still needs a play test.

## The code cave and the frame hook

*1.1.1.*

Lichii applies IPS and IPS32 patches at game start only; offsets in the file are main offsets + 0x100 (the module
header). More in [history.md](history.md#the-code-patch-and-its-request-protocol).

- Main's code ends at `main+0x3c461d0`; rodata starts at `main+0x3c47000`. The gap is mapped executable and
  zero-filled (used for the patch, below).
- Code cave: `main+0x3c46400`..`0x3c47000` (Lichii's own fixes use `0x3c46200`–`0x3c46278`). Marker
  `OOTMENU\0` + version at `0x3c46400`, hook code at `0x3c46440`, item names (32 bytes each) after it.
- Hook site: every frame `main+0x3b500a4` locks GameData, applies its command queue (`main+0xb99980`) and tail-calls
  the unlock at `main+0x3b500dc`. The patch redirects that tail call to the hook, which unlocks, then handles one
  request. So requests run **on the game's thread, once per frame, while the game is running** (not while paused by
  the emulator).

## Direct pointer paths

*1.0.0 and 1.1.1.*

Disassembly of both `1.0.0` (`v65536`) and `1.1.1` (`v131072`) `main` binaries mapped every remaining
heap/struct/vtable walk in `sloperinaGZ` to O(1) direct paths (shared struct layouts in both builds):

- Link's Havok physics record: [link-physics.md](link-physics.md#links-physics-record).
- The magic meter and Link's equipment owner: [items-and-ui.md](items-and-ui.md#game-functions-and-objects).
- GameData's type entries: [gamedata.md](gamedata.md#gamedata-the-live-save-fields).
- AutoSaveMgr: [ground-and-voids.md](ground-and-voids.md#where-a-load-puts-link-the-restart-point-savepos-and-the-safe-place-search).
- **1.0.0, again** (22nd November 2026): a memory dump of the running game, mapped independently (globals through
  the code that loads them, functions by masked signature, vtables slot by slot), gave the same seven addresses, and
  the caption update `0x4E9760` (what `0x33A95D0`, v131072's `0x340A460` matched whole, calls), so every caption
  offset is filled on both builds.
