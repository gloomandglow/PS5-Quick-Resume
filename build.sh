#!/bin/sh
# Builds the five programs and the finder into builds/. Needs ps5-payload-sdk:
#   PS5_PAYLOAD_SDK=/path/to/ps5-payload-sdk ./build.sh
set -e
: "${PS5_PAYLOAD_SDK:?set PS5_PAYLOAD_SDK to the ps5-payload-sdk folder}"
cd "$(dirname "$0")"
CLANG="$PS5_PAYLOAD_SDK/bin/prospero-clang"
CC="$CLANG -Wall -Wextra -Werror -O2"
SQ="-DSQLITE_THREADSAFE=0 -DSQLITE_OMIT_LOAD_EXTENSION -DSQLITE_DEFAULT_MEMSTATUS=0 \
  -DSQLITE_OMIT_SHARED_CACHE -DSQLITE_TEMP_STORE=3 -DSQLITE_OMIT_DEPRECATED"
mkdir -p builds emb

$CC -DQR_MODE=1 -o builds/qr_patch.elf src/qr_patch.c
$CC -DQR_HOLD -DQR_FRESH -DQR_WAIT -o builds/qr_buf_wait.elf src/qr_buf.c
$CC -o builds/qr_switchd.elf src/qr_switchd.c
# SQLite is compiled once; delete sqlite3.o to compile it again.
[ -f sqlite3.o ] || $CLANG -O2 -w $SQ -c -o sqlite3.o third_party/sqlite/sqlite3.c
$CC -o builds/qr_menu.elf src/qr_menu.c sqlite3.o

# The starter carries the four programs inside.
cp builds/qr_patch.elf emb/patch.elf
cp builds/qr_buf_wait.elf emb/buf.elf
cp builds/qr_menu.elf emb/menu.elf
cp builds/qr_switchd.elf emb/guard.elf
$CC -DEMB="\"$PWD/emb\"" -o builds/qr_start.elf src/qr_start.c
# Read-only address finder for other firmware (see the README).
$CC -o builds/qr_find_extremely_experimental.elf src/qr_find.c
ls -l builds/*.elf
