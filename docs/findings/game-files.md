# Game files

What the game ships and how to read it. Files that belong to one system (map layouts, the ground map, actor packs)
are described with that system.

## The package, romfs and its formats

- The game ships as a `.nup` package (layout from Hookshot's `nx2/nup.py`); `tools/nupfs.py` lists/extracts it.
- Most romfs files are zstd (`.zs`) with dictionaries from `romfs/Pack/ZsDic.pack.zs` (a zstd SARC):
  `bcett.byml.zsdic` for layouts, `pack.zsdic` for packs, `zs.zsdic` otherwise (`tools/gamefiles.py`). BYML files
  read with `tools/byml.py`.
- `tools/re64.py` does static analysis on a dump of main (`main.bin` = raw image from main's base, `main.base` = its
  load address in hex): string/function cross-references (`xref`), disassembly with field names (`dis`, `func`).

## Event scripts

- Event scripts `Event/EventFlow/*.bfevfl` (format v0.4) decode with the `evfl` Python package;
  `tools/evdump.py` lists what each flow sets and checks. **This is the fastest way to learn how the game itself
  does something** (e.g. which node and parameters a cutscene uses to give an item).
- **Dialogue and flags in event scripts** (1.1.1; read for the flag log, `tools/flaglog.py`): 914 `.bfevfl` files in
  `Event/EventFlow/`, 653 of them with a flowchart. A spoken line is an `EventTalk` action with
  `MessageId: EventFlowMsg/<file>:<label>` (10,158 of them); its speaker is the action's actor, and
  `Npc_EventStarter` is the NPC Link talked to. Flags are set by `GameDataActor` actions with a `GameDataName`:
  mostly `EventTriggerSetGameDataBool` (3,058), then `…SetGameDataInt`, `…AddOrSubGameDataInt`, `…CopyGameDataInt`
  and others, 1,902 different fields in all. Quest stages are moved by challenge steps instead:
  `ChallengeSystemActor.EventExecuteProgressChallengeStep` (287) with `ChallengeName: X, StepName: Y` sets
  `Step_X` to `Y`. 257 of them name a story menu quest and one of its stages (`SageOfWater` / `Step04`, set by
  `SageOfWater` › `IceCavern_WaterSerenade`); the rest are minigames and the like. There are also 39
  `EventExecuteRollbackChallengeStep`. Only 21 of the field writes are `HavePlayedEvent.<event>`, so the game sets
  the rest itself when an event plays. Of the 2,261 `HavePlayedEvent` names, 860 are a script or entry point name, and 883 more start with a script's name
  (`Npc_Kokiri_Mido_Adult_C1_N`).

## Messages

- **Messages:** `Mals/<lang>.Product.110.sarc.zs` (`EUen`, `USen`, ...), a SARC of MSBT files (`EventFlowMsg/`,
  `LayoutMsg/`, `ChallengeMsg/`, ...). The text is **UTF-8** (header byte 0x0C = 0), not the usual UTF-16. A
  control tag is `0x0E`, u16 group, u16 type, u16 size, then its parameters. Seen: (0,4) a page break, (0,2)/(0,3)
  size and colour, (2,n) a game value (a u16 length, then the GameData name, e.g. `SimpleShop_Price`), (4,0) an
  emotion (`Angry`), (5,n) pauses, (201,n) item-name forms. Link's name is plain text.

## The pause screen's layout and the amiibo masks

- **Pause screen layout:** `romfs/UI/Pouch/PouchTable/PouchTable.game__ui__PouchTable.bgyml` (BYML) lists every
  slot of the item, equipment and collection screens with its pouch items: `ItemArray` (item screen, `Pa_ItemIcon_00`
  onward: sticks, slingshot, boomerang, nuts, bombs, bombchus, hammer, hookshot/longshot, bow, fire/ice/light arrows,
  beans, Din's/Farore's/Nayru's, 5 bottles, scrub seed, one trade-item slot, amiibo), `EquipmentArray` (swords,
  shields, tunics, Stone of Agony, Lens of Truth, masks, boots), `CollectArray` (Skulltula tokens, Gerudo card, magic,
  double defense, gauntlets, scale, wallet and bags), `OcarinaArray`, `StoneArray`, `MedalArray`, `NoDisplayArray`
  (deku seeds, heart pieces). Slots holding an upgrade chain list it highest first. ootmenu's items list follows
  `ItemArray`.
- **The amiibo masks**: `Armor_Child_Mask_Amiibo0` (the Fairy-Kid Mask, Link's amiibo) and `…Amiibo1` (the
  Princess Mask, Zelda's), names from `Mals/*/ActorMsg/PouchContent.msbt`. Same actor and pouch setup as the
  shop masks (`Armor_Mask_Base`, `MaskDefault`), but their own `EquipmentArray` slot (`Pa_HeadEquip_03`, both in
  it, `SpecialDeal: amiibo`) beside the shop masks' (`Pa_HeadEquip_02`), and no choice of the item buttons' Enum
  (its `Amiibo` is the amiibo item, `Pouch_Amiibo`). Held as the others are: `PouchData.<name>.StockNum` and
  `IsGet.<name>`. The menu's **amiibo mask** sets those two, one mask at a time.
