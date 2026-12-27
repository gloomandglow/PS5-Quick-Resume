# PS5-Quick-Resume

Keeps two full PS5 games alive at once on a jailbroken PS5, firmware 13.40, so you can switch
between them in the console's own switcher menu and return to the exact moment. Works through
rest mode.

**Experimental. It writes kernel memory. When something goes wrong the console powers off hard and
repairs its storage at the next start. Back up your saves first.**

## What it writes

By default it writes two things to the console's storage. Both are settings (see Configure), and
neither is needed for the switching itself.

- **The app database.** To make the switcher menu aware of the frozen game, the helper needs to
  write to the app database. The frozen game is then listed first in the switcher menu and marked
  "(Frozen)". With the helper off, the database is not touched. Both games are still kept and you
  switch from their tiles on the home screen, but the frozen game has no label and may be missing
  from the switcher menu.
- **Logs.** Each program writes a small log, by default to the M.2 SSD. They can go to the internal
  drive or the first USB drive instead, or be turned off. Switching does not depend on them. With
  logs off there is nothing to read if something goes wrong, and the programs can no longer be
  stopped by hand, because stopping works through a file in the log folder.

Its changes to the kernel and to SceShellCore are in memory only; a full restart of the console
removes those.

## What it needs

To make switching possible it needs three things, every time the console is started:

- **Kernel code that can be written, once.** Two places in the kernel are changed at setup, and that
  only works in a start where the hypervisor has been opened. We used Byepervisor Reborn, run right
  after the jailbreak. After setup, only kernel data is written.
- **kstuff-ng and ShadowMountPlus loaded,** after Byepervisor. Load them yourself before the
  starter, or let the starter carry and load them (you supply the two files, see Configure).
- **Setup finished before the first rest mode.** After a rest-mode wake the setup can no longer be
  done; switching itself keeps working through rest mode.

## Requirements

- PS5 on firmware 13.40. Every program refuses any other firmware. Developed on one CFI-1216A.
- A jailbreak with an ELF loader on port 9021 (`elfldr`).
- Byepervisor Reborn, kstuff-ng v1.05 and ShadowMountPlus 1.7beta12. They are other people's
  programs and are not part of this repository: get them from their authors
  ([kstuff-ng](https://github.com/EchoStretch/kstuff-ng),
  [ShadowMountPlus](https://github.com/drakmor/ShadowMountPlus); a Byepervisor Reborn with 13.40
  support is at [EchoStretch/Byepervisor-Reborn](https://github.com/EchoStretch/Byepervisor-Reborn)).
- For the default log folder, an M.2 SSD mounted at `/mnt/ext1`. Without one, configure the logs
  to the internal drive (see Configure).

## Configure

Get the five `.elf` files from the repository's Releases page and put them in `builds/`, or build
them (see Build). `builds/qr_start.elf` works as it is with the defaults above. To change them,
run on the PC (Python 3, nothing to install):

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
6. Switch between them in the switcher menu. Wait about 5 seconds between switches.

A switch shows the normal loading background for 7 to 10 seconds, then the game continues where
it was.

`qr_start.elf` hands four programs to the ELF loader in order: `qr_patch.elf`,
`qr_buf_wait.elf`, `qr_menu.elf` and `qr_switchd.elf`. They can also be sent one by one in that
order.

In the switcher menu the frozen game is the first entry under *Recent games*, with "(Frozen)" after its
name. The same name shows on its home screen tile.

With the switcher menu helper off, a frozen game may be missing from the switcher menu and has no label;
start it from its home screen tile.


## Build

Needs [ps5-payload-sdk](https://github.com/ps5-payload-dev/sdk).

```sh
PS5_PAYLOAD_SDK=/path/to/ps5-payload-sdk ./build.sh
```

It writes the five files and the finder to `builds/`. `qr_start.elf` is about 11 MB: 9 MB of it is empty room
for the two extra programs.

## How it works

Four things stop a PS5 on 13.40 from keeping a second game. Each program removes one or two:

| Program | What it does |
|---|---|
| `qr_patch` | Two bytes in SceShellCore, so starting a game next to a frozen game is allowed. |
| `qr_buf` | Gives the kernel a second A53MM app buffer, so the second game has one. |
| `qr_switchd` | After each switch, points ACM's wave 1 table at the returning game's buffer. |
| `qr_switchd` | Gives each game its own number in the security processor's page-table encryption. |
| `qr_menu` | Keeps the switcher menu right: frozen game first under Recent games, marked "(Frozen)". |

`qr_menu` is separate from the guard on purpose: it holds the database code (SQLite, public
domain, in `third_party/sqlite`), and if it fails, switching is not affected.

`src/dev/` holds two read-only viewers used during development (`qr_acv`, `qr_gc`).

Details, addresses and what failed along the way: [docs/HOW_IT_WORKS.md](docs/HOW_IT_WORKS.md).

## Other firmware: the finder (extremely experimental)

Everything above is for firmware 13.40: the programs carry fixed kernel addresses and refuse any
other version. `qr_find_extremely_experimental.elf` (on the Releases page, source `src/qr_find.c`)
is a first step towards other versions. It is read-only: it looks for the same places in the
kernel by the shape of the code around them and writes a report. It does not make Quick Resume
work on that firmware.

It has only ever run on 13.40, where it finds all seven things it looks for. On another firmware
it may find fewer or none. Both results are worth having.

To run it:

1. Start the console, run the jailbreak, run Byepervisor, wake the console. The finder reads
   kernel code, which only works in a start where the hypervisor has been opened.
2. **Run it before any rest mode.** Reading kernel code after a rest-mode wake powers the console
   off hard. The finder stops by itself if the code pages are not open, but it cannot see whether
   the console has been through rest mode.
3. Optional, for the checks on live data: load kstuff-ng and ShadowMountPlus and start one game.
4. Send `qr_find_extremely_experimental.elf` to the ELF loader.

It takes a few seconds. The report comes back over the connection that sent the file (`nc` prints
it), a notification says how many of the seven were found, and the same text is saved as
`qr_find_<firmware>.txt` in the log folder (`/mnt/ext1/quickresume/`, else `/data/quickresume/`,
else `/mnt/usb0/quickresume/`).

The report holds addresses, offsets and match counts, and no kernel code. If you ran it on a
firmware other than 13.40, please open an issue with the report text and your console model.

## Status and limits

Tested on one console (CFI-1216A, firmware 13.40) from 2026-12-24 to 2026-12-26. What was run and
how is in [docs/TESTING.md](docs/TESTING.md).

- Works: two games kept and switched back and forth, before and after rest mode; replacing one of
  the two games; starting a new second game after a rest-mode wake; the switcher menu's list and
  "(Frozen)" label.
- `qr_start.elf` passed a full scripted test in four configurations: the two extra programs
  inside, unconfigured, helper off, and logs on the internal drive.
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
  name until `qr_menu` next starts and cleans it. With the switcher menu helper off nothing is written there.
- The "Close Game" entry is still only on the home screen tile's Options, not in the switcher menu.
- All addresses are fixed values for 13.40. See the address table in the docs for porting.

## Credits

Lars Erik Ebbesen (gloomandglow), with Claude (Anthropic).

Quick Resume stands on other people's work:

- **Byepervisor Reborn** and its authors, for opening the hypervisor on these firmwares. Without it
  the two places in kernel code could not be changed. Its README credits theflow0 with first
  finding the weakness, and the write-up is
  [here](https://github.com/soniciso1/ps5-hv-writeups/blob/main/s3-resume-startup_mp-ap-launch.md).
  It follows SpecterDev's original [Byepervisor](https://github.com/PS5Dev/Byepervisor).
- **[kstuff-ng](https://github.com/EchoStretch/kstuff-ng)** (EchoStretch and contributors).
- **[ShadowMountPlus](https://github.com/drakmor/ShadowMountPlus)** (drakmor and contributors).
- **[ps5-payload-sdk](https://github.com/ps5-payload-dev/sdk)** and
  [elfldr](https://github.com/ps5-payload-dev/elfldr) (ps5-payload-dev).
- **SQLite**, public domain, in `third_party/sqlite`.

## License

Copyright (C) 2026 Lars Erik Ebbesen.

This program is free software: you can redistribute it and/or modify it under the terms of the
GNU General Public License, version 3, as published by the Free Software Foundation. It comes
with no warranty. The full text is in [LICENSE](LICENSE).

`third_party/sqlite` is SQLite, which is in the public domain.
