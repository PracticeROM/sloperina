# Working on sloperinaGZ

Read [`docs/FINDINGS.md`](docs/FINDINGS.md) first: it covers how the game works, every problem already solved and
the approaches that are known not to work. [`docs/BUILDING.md`](docs/BUILDING.md) covers the build, the tests, where a feature
lives and how the module loads; [`docs/ARCHITECTURE.md`](docs/ARCHITECTURE.md) the code's layers and rules.

## Rules that saved a lot of time

- **Don't guess, find the game's own way.** Before changing a value by hand, check how the game does it: the event
  scripts (`tools/evdump.py`) and the game's files (`tools/gamefiles.py`) show which node, parameters or pouch
  items it uses, and the module can call the game's own code. Most "it doesn't show / doesn't work" bugs were the
  game keeping a second copy of the state (Link's gear objects, the item wheel, UI screens) that only its own code
  updates.
- **Verify before asking someone to test.** Check the log (Lichii: `%APPDATA%\eden\log\eden_log.txt`, lines
  tagged `sloperinaGZ:`). Window capture can't see the emulator's picture: check drawing with the emulator's own
  screenshot.
- **Never write save files.** Live memory only; settings go to the SD card (`sd:/sloperinaGZ/settings.ini`).
- **Watch out for the menu's warp in tests:** it leaves some state unset (e.g. the explored room), which once made
  working changes look broken.

## After changing code

1. `./docker-make dist`. It must build without warnings; the link fails if the module would import a symbol that
   isn't in `lib/imports.txt` (add one only after checking main or sdk exports it).
2. `make test` (GCC 14 or newer) or `./docker-make test` (a pinned GCC 14 image, as CI): the layer check, the
   syntax check of the Switch-only code, then every host test. `./docker-make test-asan` runs the tests again under
   AddressSanitizer and UndefinedBehaviorSanitizer. Add a test in `tests/` for logic that can run without the game.
3. Copy `dist/lichii/load/0400486024DEC000/sloperinaGZ/exefs/*` into the emulator's
   `load/0400486024DEC000/sloperinaGZ/exefs/` (or install as in [`INSTALLATION.md`](INSTALLATION.md)) and restart the game.
4. Check the log for errors.

After changing the JSON data in `data/`, run `python3 tools/gendata.py` (writes `src/game/generated/`). After changing menu
text, run `python3 tools/lang_template.py` (writes `lang/template.json`). After adding or changing a remote
control script line (its usage and description are beside it in its verb table), run `./docker-make remote-doc`
(writes `docs/REMOTE.md`).

## Docs

- Add every verified finding to `docs/FINDINGS.md`: symptom, cause, fix, how it was found, and anything that was
  tried and didn't work (§6).
- `python3 tools/build_docs.py` regenerates the field / quest / tutorial reference in `docs/reference/`.
