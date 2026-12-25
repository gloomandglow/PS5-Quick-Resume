#!/usr/bin/env python3
"""Set up a PS5-QuickResume starter on the PC before sending it to the console. No compiler needed.

    python qr_configure.py                      asks the questions
    python qr_configure.py --menu yes --logs internal --in qr_start_own.elf --out my_start.elf

It changes two things inside the ELF and nothing else:
  * whether the switcher helper is started (it writes to the console's app database);
  * the folder for logs and stop files, a text of 21 characters that is inside every program.
The input file is never changed; the result is written to a new file.
"""
import argparse
import os
import sys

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


def main():
    ap = argparse.ArgumentParser(description="Configure a PS5-QuickResume starter ELF.")
    ap.add_argument("--in", dest="src", help="starter to read (default: qr_start_own.elf next to this script or in ../builds)")
    ap.add_argument("--out", help="file to write (default: <input>_configured.elf)")
    ap.add_argument("--menu", choices=["yes", "no"], help="start the switcher helper")
    ap.add_argument("--logs", choices=list(LOGS), help="where logs go")
    a = ap.parse_args()

    here = os.path.dirname(os.path.abspath(__file__))
    src = a.src or next((p for p in (os.path.join(here, "qr_start_own.elf"), os.path.join(here, "..", "builds", "qr_start_own.elf")) if os.path.exists(p)), None)
    if not src or not os.path.exists(src):
        sys.exit("Cannot find the starter. Give it with --in <file>.")
    data = bytearray(open(src, "rb").read())
    if data[:4] != b"\x7fELF":
        sys.exit(f"{src} is not an ELF file.")
    at = data.find(FLAG)
    if at < 0 or data.find(FLAG, at + 1) >= 0:
        sys.exit("This starter has no settings block (or more than one). Use a starter from the same release as this script.")
    now_dirs = {k: data.count(v[0]) for k, v in LOGS.items()}
    current = [k for k, n in now_dirs.items() if n]
    if len(current) != 1:
        sys.exit(f"Cannot tell where this starter logs (found {now_dirs}). Start from an unconfigured starter.")
    print(f"Starter: {src}")
    print(f"  now: switcher helper {'on' if data[at + len(FLAG)] == ord('1') else 'off'}, logs: {LOGS[current[0]][1]}")

    if a.menu is None:
        print("\nThe switcher helper lists the frozen game first in the switcher and adds \"(Frozen)\" to its name.")
        print("It writes to the console's app database. Without it nothing is written there, and you switch from the home screen.")
    menu = a.menu or ask("Start the switcher helper?", ["yes", "no"], "yes")
    if a.logs is None:
        print("\nLogs are small text files. Choose where they go:")
        for k, v in LOGS.items():
            print(f"  {k:9} {v[1]}")
    logs = a.logs or ask("Logs?", list(LOGS), "m2")

    data[at + len(FLAG)] = ord("1" if menu == "yes" else "0")
    old, new = LOGS[current[0]][0], LOGS[logs][0]
    assert len(old) == len(new) == len(DIR_DEFAULT)
    n = data.count(old)
    data = data.replace(old, new)
    out = a.out or os.path.splitext(src)[0] + "_configured.elf"
    if os.path.abspath(out) == os.path.abspath(src):
        sys.exit("The output must be a different file from the input.")
    open(out, "wb").write(data)
    print(f"\nWritten: {out} ({len(data)} bytes)")
    print(f"  switcher helper: {'on (writes to the app database)' if menu == 'yes' else 'off (app database not touched)'}")
    print(f"  logs: {LOGS[logs][1]}  [{n} places changed]" if old != new else f"  logs: {LOGS[logs][1]}  [unchanged, {n} places]")
    print("Send this file to the console's ELF loader instead of qr_start_own.elf.")


if __name__ == "__main__":
    main()
