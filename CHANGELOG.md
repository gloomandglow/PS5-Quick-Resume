# Changelog

## [Unreleased]

## 0.1.0 - 2026-12-26

_For PS5 firmware 13.40 only. Tested on one console; see docs/TESTING.md._

### Added

- Keep two full games at once and switch between them, also after rest mode
- Add `qr_start.elf`, one file that sets everything up and reports `READY for two games` on screen
- Free a closed game's place, so one of the two kept games can be replaced by another
- List the frozen game first in the switcher menu and mark it "(Frozen)" (the switcher menu helper, `qr_menu`)
- Add a PC configurator, `tools/qr_configure.py`: helper on or off, logs on the M.2, the internal drive, USB or off, and kstuff-ng and ShadowMountPlus carried inside the starter
- Add a step-by-step procedure (`docs/PROCEDURE.md`), a description of how it works with the addresses for porting (`docs/HOW_IT_WORKS.md`) and a record of what was tested (`docs/TESTING.md`)
- Add `build.sh`, which builds all the programs
- Add an extremely experimental, read-only finder (`qr_find_extremely_experimental.elf`) that looks for Quick Resume's kernel addresses on any firmware and writes a report; only ever run on 13.40
- License the project under the GNU General Public License, version 3
