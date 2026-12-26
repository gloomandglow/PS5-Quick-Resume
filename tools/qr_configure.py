#!/usr/bin/env python3
"""Set up a PS5-QuickResume starter on the PC before sending it to the console. No compiler needed.

    python qr_configure.py                      asks the questions
    python qr_configure.py --menu yes --logs internal --extras no --in qr_start.elf --out my_start.elf

It changes three things inside the ELF and nothing else:
  * whether the switcher menu helper is started (it writes to the console's app database);
  * the folder for logs and stop files, a text of 21 characters that is inside every program;
  * optionally it puts kstuff and ShadowMountPlus into the room the starter has for them, when you
    have those two ELF files (in the same folder, or given with --kstuff and --smp). The starter
    then loads them itself when they are not running yet. They are other people's programs and are
    not part of this project: get them from their authors.
The input file is never changed; the result is written to a new file.
"""
import argparse
import os
import sys

ROOM = b"QRROOM1\x00"
ROOM_SIZE = 9 << 20  # must match ROOM_SIZE in src/qr_start.c
FLAG = b"QRCFG1:MENU="
DIR_DEFAULT = b"/mnt/ext1/quickresume"
# Every choice must be exactly as long as DIR_DEFAULT. Extra slashes at the end are harmless in a path.
LOGS = {
    "m2": (b"/mnt/ext1/quickresume", "M.2 SSD (/mnt/ext1/quickresume)"),
    "internal": (b"/data/quickresume////", "internal drive (/data/quickresume)"),
    "usb": (b"/mnt/usb0/quickresume", "first USB drive (/mnt/usb0/quickresume)"),
    "none": (b"/nologs/quickresume//", "no logs (the folder cannot be made, so nothing is written; stop files then do not work)"),
}


def ask(question, choices, default):
    keys = "/".join(choices)
    while True:
        a = input(f"{question} [{keys}] (default {default}): ").strip().lower() or default
        if a in choices:
            return a
        print("  please type one of:", ", ".join(choices))


def find_extra(folders, words):
    """First .elf in the folders whose name contains one of the words (any case)."""
    for d in folders:
        try:
            names = sorted(os.listdir(d))
        except OSError:
            continue
        for n in names:
            low = n.lower()
            if low.endswith(".elf") and any(w in low for w in words) and not low.startswith("qr_"):
                return os.path.join(d, n)
    return None


def read_elf(path, what):
    b = open(path, "rb").read()
    if b[:4] != b"\x7fELF":
        sys.exit(f"{path} is not an ELF file ({what}).")
    return b


def main():
    ap = argparse.ArgumentParser(description="Configure a PS5-QuickResume starter ELF.")
    ap.add_argument("--extras", choices=["yes", "no"], help="put kstuff and ShadowMountPlus into the starter (needs both files)")
    ap.add_argument("--kstuff", help="kstuff ELF (default: a *kstuff*.elf or ps5_loaded*.elf next to the starter or this script)")
    ap.add_argument("--smp", help="ShadowMountPlus ELF (default: a *shadowmount*.elf next to the starter or this script)")
    ap.add_argument("--in", dest="src", help="starter to read (default: qr_start.elf next to this script or in ../builds)")
    ap.add_argument("--out", help="file to write (default: <input>_configured.elf)")
    ap.add_argument("--menu", choices=["yes", "no"], help="start the switcher menu helper")
    ap.add_argument("--logs", choices=list(LOGS), help="where logs go")
    a = ap.parse_args()

    here = os.path.dirname(os.path.abspath(__file__))
    src = a.src or next((p for p in (os.path.join(here, "qr_start.elf"), os.path.join(here, "..", "builds", "qr_start.elf")) if os.path.exists(p)), None)
    if not src or not os.path.exists(src):
        sys.exit("Cannot find the starter. Give it with --in <file>.")
    data = bytearray(open(src, "rb").read())
    if data[:4] != b"\x7fELF":
        sys.exit(f"{src} is not an ELF file.")
    at = data.find(FLAG)
    if at < 0 or data.find(FLAG, at + 1) >= 0:
        sys.exit("This starter has no settings block (or more than one). Use a starter from the same release as this script.")
    room = data.find(ROOM)
    if room < 0 or data.find(ROOM, room + 1) >= 0 or room + ROOM_SIZE > len(data):
        sys.exit("This starter has no room for extra programs. Use a starter from the same release as this script.")
    head, body, tail = data[:room], data[room:room + ROOM_SIZE], data[room + ROOM_SIZE:]
    have = [int.from_bytes(body[8:12], "little"), int.from_bytes(body[12:16], "little")]
    if have[0] + have[1] > ROOM_SIZE - 16:
        sys.exit("The room for extra programs does not look right.")
    # The log folder text is only replaced outside the room, never inside other people's programs.
    now_dirs = {k: head.count(v[0]) + tail.count(v[0]) for k, v in LOGS.items()}
    current = [k for k, n in now_dirs.items() if n]
    if len(current) != 1:
        sys.exit(f"Cannot tell where this starter logs (found {now_dirs}). Start from an unconfigured starter.")
    print(f"Starter: {src}")
    print(f"  now: switcher menu helper {'on' if data[at + len(FLAG)] == ord('1') else 'off'}, logs: {LOGS[current[0]][1]}, "
          f"kstuff and ShadowMountPlus {'inside' if have[0] and have[1] else 'not inside'}")

    if a.menu is None:
        print("\nThe switcher menu helper lists the frozen game first in the switcher menu and adds \"(Frozen)\" to its name.")
        print("It writes to the console's app database. Without it nothing is written there, and you switch from the home screen.")
    menu = a.menu or ask("Start the switcher menu helper?", ["yes", "no"], "yes")
    if a.logs is None:
        print("\nLogs are small text files. Choose where they go:")
        for k, v in LOGS.items():
            print(f"  {k:9} {v[1]}")
    logs = a.logs or ask("Logs?", list(LOGS), "m2")

    folders = [os.path.dirname(os.path.abspath(src)), here]
    kpath = a.kstuff or find_extra(folders, ["kstuff", "ps5_loaded"])
    spath = a.smp or find_extra(folders, ["shadowmount"])
    extras = a.extras
    if extras is None:
        asking = sys.stdin.isatty() and (a.menu is None or a.logs is None)  # never stop to ask in a scripted run
        if kpath and spath and asking:
            print("\nFound kstuff and ShadowMountPlus:")
            print(f"  {kpath}\n  {spath}")
            print("The starter can carry them and load them itself when they are not running yet.")
            extras = ask("Put them into the starter?", ["yes", "no"], "yes")
        else:
            extras = "no"
            if have[0] and have[1]:
                print("\nkstuff and ShadowMountPlus are already inside and are kept. (--extras no takes them out.)")
                extras = "keep"
            elif kpath and spath:
                print("\nkstuff and ShadowMountPlus were found but are not put in (add --extras yes to do that).")
            else:
                print("\nNo kstuff / ShadowMountPlus ELF found next to the starter: they are not put in.")
                print("Load them yourself before running the starter, or put the two files here and run this again.")
    if extras == "yes":
        if not (kpath and spath):
            sys.exit("--extras yes needs both files: give them with --kstuff and --smp, or put them next to the starter.")
        kb, sb = read_elf(kpath, "kstuff"), read_elf(spath, "ShadowMountPlus")
        if len(kb) + len(sb) > ROOM_SIZE - 16:
            sys.exit(f"The two files are too big together ({len(kb) + len(sb)} bytes, room for {ROOM_SIZE - 16}).")
        body = bytearray(ROOM + len(kb).to_bytes(4, "little") + len(sb).to_bytes(4, "little") + kb + sb)
        body += bytes(ROOM_SIZE - len(body))
    elif extras == "no":
        body = bytearray(ROOM + bytes(ROOM_SIZE - len(ROOM)))

    head[at + len(FLAG)] = ord("1" if menu == "yes" else "0")  # the settings block lies before the room
    old, new = LOGS[current[0]][0], LOGS[logs][0]
    assert len(old) == len(new) == len(DIR_DEFAULT)
    n = head.count(old) + tail.count(old)
    data = head.replace(old, new) + body + tail.replace(old, new)
    out = a.out or os.path.splitext(src)[0] + "_configured.elf"
    if os.path.abspath(out) == os.path.abspath(src):
        sys.exit("The output must be a different file from the input.")
    open(out, "wb").write(data)
    print(f"\nWritten: {out} ({len(data)} bytes)")
    print(f"  switcher menu helper: {'on (writes to the app database)' if menu == 'yes' else 'off (app database not touched)'}")
    print(f"  logs: {LOGS[logs][1]}  [{n} places changed]" if old != new else f"  logs: {LOGS[logs][1]}  [unchanged, {n} places]")
    inside = int.from_bytes(body[8:12], "little") and int.from_bytes(body[12:16], "little")
    print("  kstuff and ShadowMountPlus: " + ("inside; the starter loads them when they are not running" if inside else "not inside; load them yourself first"))
    print("Send this file to the console's ELF loader instead of the unconfigured starter.")


if __name__ == "__main__":
    main()
