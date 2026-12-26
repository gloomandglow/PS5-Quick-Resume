# Procedure: two games on firmware 13.40, step by step

This is the procedure that worked on the development console (CFI-1216A, firmware 13.40) on
2026-12-24. Follow the order exactly. What has and has not been tested is listed in the README.

Back up your saves before the first try. If a step goes wrong, the console powers off hard and
checks its storage at the next start.

## What you need

- A PS5 on firmware 13.40 with your usual jailbreak and an ELF loader listening on port 9021.
- Byepervisor Reborn, kstuff-ng v1.05 and ShadowMountPlus 1.7beta12, each as an ELF you can load.
  Get them from their authors.
- An M.2 SSD in the console (mounted at `/mnt/ext1`) for the logs, or a starter configured to log
  to the internal drive. Paths below use the M.2 folder; with another setting the files are in
  `/data/quickresume/` (internal) or `/mnt/usb0/quickresume/` (USB).
- Two installed games that run under your jailbreak. Not FPKG-installed ones (see Limits).
- From this repository's Releases page (or built yourself): `qr_start.elf`. If you want the switcher menu helper off (nothing
  written to the console's app database) or the logs somewhere else, first run
  `python tools/qr_configure.py` on the PC and use the file it writes. With the helper off the
  switcher menu is not kept right: a frozen game may be missing from it and has no "(Frozen)" label;
  switch from the home screen. Everything else in this procedure is the same.
- A way to send an ELF to the console. Either of:
  - from a PC on the same network: `nc <console-ip> 9021 < qr_start.elf`
    (or `socat -u FILE:qr_start.elf TCP:<console-ip>:9021`);
  - a payload manager on the console. With Payload Manager (pldmgr), put the file in its own
    folder, `/data/pldmgr/payloads/local/quickresume/qr_start.elf`, and it appears in the list
    of local payloads.

## One-time preparation

1. Make sure nothing in your jailbreak's autoload list loads kstuff. On the development console,
   Byepervisor failed (blue light, then off) in every start where kstuff had been loaded before
   it, even when kstuff had been ended again. An autoload list of only the ELF loader, or the ELF
   loader followed by Byepervisor, is fine.
2. Put `qr_start.elf` where you can start it (see above).

## Every start of the console

All of this lives in memory. Do it again after every full restart. Do not do it again after rest
mode.

1. Turn the console on and run your jailbreak. Wait until the ELF loader is up.
2. Run Byepervisor. Load nothing else first.
   - Works: the light goes from white to yellow/orange and the console sleeps.
   - Failed: the light goes blue, then off. Start over from step 1.
3. Wake the console with the PS button.
4. Load kstuff-ng. Wait about 10 seconds.
5. Load ShadowMountPlus. Wait for its notification and until your games appear.
   (Skip 4 and 5 if you put both programs into the starter with the configurator: it loads them.)
6. Run `qr_start.elf`. It takes about 15 seconds and shows notifications:

   | Notification | Meaning |
   |---|---|
   | `setting up, about 15 seconds. Do not start a second game yet.` | Running. |
   | `setting up, about 40 seconds. Do not start a game yet.` | Running, and loading kstuff / ShadowMountPlus from inside the starter first. |
   | `READY for two games. Start the first game and wait 30 seconds before the second.` | Done. |
   | `stopped: load kstuff ... first, then run this again. Nothing loaded.` | Do step 4 or 5, then run it again. |
   | `stopped: not a Byepervisor start (kernel code not writable). Nothing loaded.` | Step 2 did not work in this start. Do not continue; restart. |
   | `already set up in this start, nothing done` | It has already run. Go on. |
   | `stopped: N games are there, close all but one first. Nothing loaded.` | Close games until at most one is left, run it again. |
   | `NOT ready: the guard did not set up the numbers. Do not start a second game.` | Something failed. Use one game only and check the logs. |

7. Start the first game. Wait 30 seconds. (The second buffer goes in once the game has been
   running for 15 seconds.)
8. Press PS, go to the home screen and start the second game. The console freezes the first one
   by itself.

Steps 1 to 6 must all be finished before the console goes into rest mode for the first time. If
the console has been in rest mode since step 3, do not run `qr_start.elf`: restart instead.

## Using it

- To switch, pick the other game in the switcher menu or start it from its tile on the home screen.
- The frozen game is the first entry under *Recent games* in the switcher menu and has "(Frozen)" after
  its name, there and on its home screen tile. The label moves when you switch.
- To close the frozen game, use *Close Game* in the Options of its home screen tile. The switcher menu's
  Options do not offer it.
- A switch shows the normal loading background for 7 to 10 seconds. The game then continues from
  the exact moment you left it.
- Wait about 5 seconds after a switch before you switch again. The numbers for the next switch are
  set 3 seconds after a game has come back; switching sooner will most likely stop the console.
- A third game cannot be started while two are kept. On the development console the attempt gave
  the console's "something is wrong with the game files" kind of error and left both kept games
  untouched (seen once).
- Rest mode is fine with both games kept. After the wake the running game continues, and switching
  works as before. Nothing needs to be loaded again.
- You can replace either game: close it (the frozen one or the running one) and start another.
  The new game takes the closed game's place. Closing a frozen game takes longer than closing the
  running one.

## Do not

- Do not load kstuff before Byepervisor in the same start.
- Do not run `qr_start.elf`, `qr_switchd.elf` or any other tool that reads kernel code after
  the console has been through rest mode. That read stops the system.
- Do not run the programs on any firmware other than 13.40. They refuse, and they are right to.
- Do not start a second game before the READY notification, or less than 30 seconds after the
  first game.

## Stopping

Restarting the console removes everything.

To stop without a restart, close games until at most one is left, then create these two empty
files (over FTP or from a shell payload):

- `/mnt/ext1/quickresume/acvd_stop`: the guard sets both numbers back to 0 and ends.
- `/mnt/ext1/quickresume/buf_stop`: the buffer program takes its buffer out of the pool again
  (it waits while a game still uses it) and ends.

The switcher menu helper (`qr_menu`) ends at the restart. If the console went off while a game was
marked, its name keeps "(Frozen)" until the helper starts again; it cleans every leftover mark at
start.

The two bytes in SceShellCore and the changed kernel code stay until the restart. With both
numbers at 0 the changed code behaves like the original.

## Logs

All in `/mnt/ext1/quickresume/` on the console:

| File | Written by | A good run shows |
|---|---|---|
| `qr_start.log` | `qr_start.elf` | each program `sent`, then `READY for two games` |
| `qr_patch.log` | ShellCore change | `apply -> rc=0, bytes now 90 90: DONE` |
| `qr_buf.log` | buffer program | `WAITING for the first game`, later `pool written -> 0, reads back ...: OK` |
| `qr_menu.log` | switcher menu helper | `runs <title>: played-record set, name plain`, `frozen <title>: name marked`, `clear:` at the start of each switch |
| `qr_acvd.log` | guard | `kernel code changed once (writes 0 0, state 1 1)`, then per switch a `fix N:` line and a `slots:` line; `the game with number N ... is gone` and `new game, pid P, takes number N` when a game is replaced |

If the guard's log ever shows `WARNING ... SOMETHING ELSE WRITES THERE`, stop using two games and
report it: it means the two spare kernel data places are not spare on your console.

## If the console powered off

1. Press the power button. After a hard stop the first press may only bring the console to
   standby; press again or use the PS button.
2. Let it check its storage. A "System Software Error" notice at the next start is the report of
   that stop.
3. Before trying again, read the logs above. The last line of `qr_acvd.log` and `qr_buf.log`
   usually tells which step it was. Compare with the failure table in
   [HOW_IT_WORKS.md](HOW_IT_WORKS.md).

## Limits

- Two games only.
- Games installed as FPKG have another gap of the same kind that is not fixed. Do not use them as
  one of the two.
- Tested with Super Meat Boy 3D and ANIMAL WELL, and with several other games as second or
  replacement game.
