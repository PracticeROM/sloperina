# Platform Notes

Platform- and host-specific details for running `sloperinaGZ` outside standard Nintendo Switch 2 / emulator environments. (Game-level reverse engineering stays in [FINDINGS.md](FINDINGS.md).)

---

## Longshot PC Recompilation (`1.1.1` / `e0f3ccfa`)

Longshot (`v4.0.0+`) ahead-of-time lifts `exefs/subsdk9` and `exefs/E0F3CCFAF50065AE4EA01EB5AEB13B1A45DA3348.ips` from a profile folder mod (`permissions = ["exefs"]`) into native x86_64 code.

All Longshot-specific code is isolated under `src/longshot/` so `src/ootgz/*`, `src/host/*`, and `lib/imports.txt` remain completely unmodified for Switch and emulator builds.

### Build & packaging
- **Isolated `make longshot` pass (`Makefile`)**:
  - Compiles unmodified `src/ootgz/*` into `obj/longshot/` with `-funwind-tables -fno-jump-tables`:
    - `-funwind-tables` + `-Wl,--eh-frame-hdr` populates `MOD0`'s `.eh_frame_hdr` so Longshot's CFG lifter discovers every `static` callback function (such as menu item getters/setters) without missing indirect-call targets.
    - `-fno-jump-tables` avoids GCC `ldrh + adr + add + br` switch jump tables that Longshot's Clang jump-table recognizer does not match.
  - Links `obj/longshot/ootgz.elf` with `src/longshot/longshot.c`, `-Wl,--eh-frame-hdr`, and GNU `ld` `--wrap` flags, validates imports against `lib/imports.txt` + `src/longshot/imports.txt`, and writes `build/longshot/exefs/subsdk9`.
  - Runs `src/longshot/mklongshotips.c` against `bin/E0F3CCFAF50065AE4EA01EB5AEB13B1A45DA3348.ips` to produce `build/longshot/exefs/E0F3CCFAF50065AE4EA01EB5AEB13B1A45DA3348.ips`.
- **Release & installers**: `scripts/make-release.sh` bundles `build/longshot/` as `files/longshot/` inside the release zip; `scripts/install.ps1` and `scripts/install.sh` auto-detect Longshot profiles and install/uninstall `mods/sloperinaGZ/`.

### IPS post-patcher (`src/longshot/mklongshotips.c`)
Longshot lowers `main`'s PLT stubs to static direct tail calls, so runtime `got_hook` on `main` never fires. `mklongshotips` copies all standard `1.1.1` IPS32 records and appends (before `EEOF`):
- NOP at `main+0x10ADBCC` (`b.ls abort`) so `subsdk9`'s ~24 MB BSS does not trip the game's 137 MB (`0x8900000`) `Program` boot memory-budget assertion.
- 7 five-instruction code-cave stubs at `cave_start + 0x380` backed by 8-byte BSS slots past `trail_slot`, and `bl` redirects at `main`'s call sites:
  - `nvnBootstrapLoader`: `0x346BF88`, `0x346BF98`, `0x346BFB4` (PLT `0x3C42A90`)
  - `nn::hid::GetNpadStates` (`FullKey`, `Handheld`, `JoyDual`, `JoyLeft`, `JoyRight`): `0x346966C`, `0x3469698`, `0x34694F8`, `0x3469524`, `0x3469550`
  - `nn::fs::Commit`: `0x0DE0438`, `0x0DE0930` (PLT `0x3C429B0`)

### Link-time shims (`src/longshot/longshot.c`)
- **`--wrap=got_hook`**: intercepts `nvnBootstrapLoader`, the 5 `nn::hid::GetNpadStates` overloads, and `nn::fs::Commit` by symbol name and writes the wrapper pointer into `main`'s direct-hook BSS slot.
- **`--wrap=sdfs_mount`**: Longshot does not HLE `MountSdCard*` or `sm:` IPC (calling lifted `MountSdCard` triggers `svcBreak` in `sdk`); calls weak `nn::fs::CreateCacheStorage(0, 0, 0)` + `nn::fs::MountCacheStorage("ootgz", 0)`, mapping `ootgz:/sloperinaGZ/` to `%APPDATA%\Longshot\cache\0\sloperinaGZ\` (Windows) or `$XDG_DATA_HOME/Longshot/cache/0/sloperinaGZ/` (Linux).
- **`--wrap=swkbd_ask`**: `nn::swkbd` is not HLE'd; returns `SWKBD_UNAVAILABLE` so `osk.c` uses `sloperinaGZ`'s built-in on-screen keyboard.
- **`--wrap=sys_mapped`, `sys_ptr`, `sys_read32`**: Longshot allocates `MapPhysicalMemory` / VAMM regions (including VolumeStats octrees read by `voidmap.c`) top-down from `0x8000000000` (496–512 GB), but `hos_svc.c`'s `svcQueryMemory` omits those regions and reports `Free`; permits non-exec (`!(perm & SYS_PERM_X)`) checks in `0x7000000000..0x8000000000`.
- **`--wrap=_ZN2nn3hid6detail13GetNpadStatesE...`** (3 overloads): Longshot HLEs public `nn::hid::GetNpadStates` (not `detail::`) and intentionally omits virtual stick-direction bits `16–23`; forwards to the public imports and synthesizes bits `16–23` from `lx/ly/rx/ry` (`±0x4000`).
