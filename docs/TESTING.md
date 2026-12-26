# What has been tested

Everything here was run on one console: CFI-1216A, firmware 13.40, with Byepervisor Reborn,
kstuff-ng v1.05 and ShadowMountPlus 1.7beta12. Games: Super Meat Boy 3D and ANIMAL WELL unless
another is named.

## By hand, 2026-12-24 and 2026-12-25

- Two games kept, switched back and forth, before and after one rest-mode cycle: works.
- Replacing one of the two games (closing the frozen or the running one, then starting another):
  works, tested once each.
- Switcher menu list and "(Frozen)" label through `qr_menu`: work, tested with a start, a second
  game and switches both ways.
- Starting a third game while two are kept: the console shows an error and leaves both kept games
  as they were.

## Scripted, 2026-12-26

One test is a whole start with nobody touching the console: full restart, jailbreak, Byepervisor,
its sleep and wake, the starter, two games started from the home screen, a switch, rest mode, wake,
a switch. After each step the script reads the programs' logs and a copy of the app database and
checks: each game got its own number, the table was corrected at each switch, no warning in the
guard's log, the helper's lines, the "(Frozen)" mark on the right game, the played order.

| Configuration of `qr_start.elf` | Result |
|---|---|
| kstuff-ng and ShadowMountPlus inside, helper on, logs on the M.2 | passed |
| Unconfigured, the two programs loaded first | passed |
| Helper off | passed; no name is marked, switching from the home screen works |
| Logs on the internal drive | passed |

No hard power-off in any of these runs. Also seen on that day, by hand: a new second game started
after a rest-mode wake works.

## The finder, 2026-12-26

`qr_find_extremely_experimental.elf` was run on a copy of the 13.40 kernel and on the console
(fresh Byepervisor start, one game running, no Quick Resume loaded). Both times every shape matched
exactly once and all seven results equal the fixed values in the programs; on the console the checks
on live data agreed too. The console stayed up. It has not been run on any other firmware.

## Found while testing

- A game started by another program's launch call (a remote-control tool) comes up, but is closed
  when it is chosen again after being kept. Four runs. Games started from the console's menu do not
  have this. The cause is not known.

## Not run on a console

- Logs on USB, logs off.
- More than one rest-mode cycle in a row.
