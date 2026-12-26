# PS5-QuickResume

Keeps two full PS5 games alive at once on a jailbroken PS5, firmware 13.40, so you can switch
between them in the console's own switcher and return to the exact moment. Works through rest mode.

What it changes in the kernel and in SceShellCore is in memory only; a full restart of the console
removes it. What is written to storage is your choice, made on the PC before you start
(see Configure):

| Setting | Choices | Default |
|---|---|---|
| Switcher helper | on: frozen game listed first and marked "(Frozen)", written into the console's app database. off: app database not touched, switch from the home screen | on |
| Logs | M.2 SSD, internal drive, first USB drive, or none | M.2 SSD |
| kstuff and ShadowMountPlus | inside the starter (you supply the two files) or loaded by you beforehand | loaded by you |

**Experimental. It writes kernel memory. When something goes wrong the console powers off hard and
repairs its storage at the next start. Back up your saves first.**

## Requirements

- PS5 on firmware 13.40. Every program refuses any other firmware. Developed on one CFI-1216A.
- A jailbreak with an ELF loader on port 9021 (`elfldr`).
- A start in which kernel code is writable. We used Byepervisor Reborn, run by the console's owner
  right after the jailbreak. It is not part of this repository.
- kstuff-ng v1.05 and ShadowMountPlus 1.7beta12, loaded after Byepervisor. Not part of this
  repository either.
- For the default log folder, an M.2 SSD mounted at `/mnt/ext1`. Without one, configure the logs
  to the internal drive (see Configure).
- To build: [ps5-payload-sdk](https://github.com/ps5-payload-dev/sdk).

## Configure

`builds/qr_start.elf` works as it is with the defaults above. To change them, run on the PC
(Python 3, nothing to install):

```sh
python tools/qr_configure.py
```

It asks the two questions and writes `builds/qr_start_configured.elf`; send that file instead.
The same without questions: `python tools/qr_configure.py --menu no --logs internal`.
It only changes one setting byte, the log folder's text and the room for the two extra programs
inside the ELF; the input file is kept.

To have the starter load kstuff-ng and ShadowMountPlus itself, put their two ELF files next to
`qr_start.elf` (any names containing `kstuff` or `ps5_loaded`, and `shadowmount`) and run the
configurator; it finds them and asks. They are other people's programs and are not in this
repository: get them from their authors. If they already run when the starter starts, the ones
inside are not used.

Use `--logs internal` if the console has no M.2 SSD: the default folder is on the M.2
(`/mnt/ext1/quickresume`), and without it no logs are written and the stop files do not work.

## Usage

The full step-by-step procedure, with every notification, the rules for rest mode, how to stop,
the logs and what to do after a hard power-off, is in [docs/PROCEDURE.md](docs/PROCEDURE.md).
Read it before the first try. In short:

1. Start the console, run the jailbreak, run Byepervisor. The console sleeps; wake it.
2. Load kstuff-ng, then ShadowMountPlus.
3. Send `builds/qr_start.elf` to the ELF loader, before any rest mode.
4. Wait for the notification `Quick Resume: READY for two games`.
5. Start the first game. Wait 30 seconds. Start the second game from the home screen.
6. Switch between them in the switcher. Wait about 5 seconds between switches.

A switch shows the normal loading background for 7 to 10 seconds, then the game continues where
it was.

`qr_start.elf` hands four programs to the ELF loader in order: `qr_patch.elf`,
`qr_buf_wait.elf`, `qr_menu.elf` and `qr_switchd.elf`. They can also be sent one by one in that
order.

In the switcher the frozen game is the first entry under *Recent games*, with "(Frozen)" after its
name. The same name shows on its home screen tile.

With the switcher helper off, a frozen game may be missing from the switcher and has no label;
start it from its home screen tile.


## Build

```sh
export PS5_PAYLOAD_SDK=/path/to/ps5-payload-sdk
CC="$PS5_PAYLOAD_SDK/bin/prospero-clang -Wall -Wextra -Werror -O2"
$CC -DQR_MODE=1 -o builds/qr_patch.elf src/qr_patch.c
$CC -DQR_HOLD -DQR_FRESH -DQR_WAIT -o builds/qr_buf_wait.elf src/qr_buf.c
$CC -o builds/qr_switchd.elf src/qr_switchd.c
SQ="-DSQLITE_THREADSAFE=0 -DSQLITE_OMIT_LOAD_EXTENSION -DSQLITE_DEFAULT_MEMSTATUS=0 \
  -DSQLITE_OMIT_SHARED_CACHE -DSQLITE_TEMP_STORE=3 -DSQLITE_OMIT_DEPRECATED"
$PS5_PAYLOAD_SDK/bin/prospero-clang -O2 -w $SQ -c -o sqlite3.o third_party/sqlite/sqlite3.c
$CC -o builds/qr_menu.elf src/qr_menu.c sqlite3.o
mkdir -p emb && cp builds/qr_patch.elf emb/patch.elf && cp builds/qr_buf_wait.elf emb/buf.elf \
  && cp builds/qr_menu.elf emb/menu.elf && cp builds/qr_switchd.elf emb/guard.elf
$CC -DEMB="\"$PWD/emb\"" -o builds/qr_start.elf src/qr_start.c
```

`qr_start.elf` is about 11 MB: 9 MB of it is empty room for the two extra programs.

## How it works

Four things stop a PS5 on 13.40 from keeping a second game. Each program removes one or two:

| Program | What it does |
|---|---|
| `qr_patch` | Two bytes in SceShellCore, so starting a game next to a frozen game is allowed. |
| `qr_buf` | Gives the kernel a second A53MM app buffer, so the second game has one. |
| `qr_switchd` | After each switch, points ACM's wave 1 table at the returning game's buffer. |
| `qr_switchd` | Gives each game its own number in the security processor's page-table encryption. |
| `qr_menu` | Keeps the switcher right: frozen game first under Recent games, marked "(Frozen)". |

`qr_menu` is separate from the guard on purpose: it holds the database code (SQLite, public
domain, in `third_party/sqlite`), and if it fails, switching is not affected.

`qr_acv` and `qr_gc` are read-only viewers used during development.

Details, addresses and what failed along the way: [docs/HOW_IT_WORKS.md](docs/HOW_IT_WORKS.md).

## Status and limits

Tested on one console (CFI-1216A, firmware 13.40) from 2026-12-24 to 2026-12-26:

- Two games kept, switched back and forth, before and after one rest-mode cycle: works
  (Super Meat Boy 3D and ANIMAL WELL).
- Replacing one of the two games (closing the frozen or the running one, then starting another):
  works, tested once each. Starting a new second game after a rest-mode wake: works, tested once.
- Switcher list and "(Frozen)" label through `qr_menu`: work.
- `qr_start.elf` in each configuration below ran one full scripted test on 2026-12-26: full
  restart, jailbreak, Byepervisor, starter, two games started from the home screen, a switch,
  rest mode, wake, a switch. Checked from the programs' logs and the app database; no hard
  power-off in any of them.

  | Configuration | Result |
  |---|---|
  | kstuff-ng and ShadowMountPlus inside, helper on, logs on the M.2 | passed |
  | Unconfigured, the two programs loaded first | passed |
  | Helper off | passed; no name is marked, switching from the home screen works |
  | Logs on the internal drive | passed |

- Not run on a console: logs on USB, logs off.

Known limits:

- Two games at a time. Starting a third while two are kept gives an error; close one first.
- Start both games from the console's own menu. A game started by another program's launch call
  (a remote-control tool, for example) comes up, but is closed when it is chosen again after being
  kept. Seen in four test runs; the cause is not known.
- Everything must be set up before the first rest mode. After a rest-mode wake, reading kernel code
  from a payload stops the system, and the guard reads it once at start.
- A switch less than 3 seconds after the previous one uses the wrong numbers.
- Games installed as FPKG have a second gap of the same kind (APR); not fixed.
- The two number places are spare entries of the kernel's stack-protector array. "Unused" rests on
  static analysis of one dump and a few hours of running.
- `qr_menu` writes to the console's app database (`/system_data/priv/mms/app.db`) at every start
  and switch, and those writes stay after a restart: the played-records (which only reorder the
  Recent list) and, if the console goes off while a game is marked, " (Frozen)" after that game's
  name until `qr_menu` next starts and cleans it. With the switcher helper off nothing is written there.
- The "Close Game" entry is still only on the home screen tile's Options, not in the switcher.
- All addresses are fixed values for 13.40. See the address table in the docs for porting.

## Credits

Lars Erik Ebbesen (gloomandglow), with Claude (Anthropic). Depends on work by the authors of
ps5-payload-sdk, kstuff-ng, ShadowMountPlus and Byepervisor.

## License

No license chosen yet. Shared privately; please ask before redistributing.
