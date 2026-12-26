# How it works (firmware 13.40)

All kernel addresses below are written against the reference base `0xffffffff84390000`
(shortened to `84390000`; so `850396d4` means `0xffffffff850396d4`). The programs add the
running kernel's own base: `K(a) = KERNEL_ADDRESS_TEXT_BASE + (a - 0x84390000)`.

They come from analysis of the kernel of one console on 13.40. No kernel code is included in this
repository.

## What the PS5 already does

With one change in SceShellCore (wall 1) and a second buffer (wall 2), the PS5's own menu freezes
the running game and starts a second one by itself. The kernel has an app swap: a game's memory is
held in 2 MiB physical blocks, written to the SSD when another app takes the blocks and read back
at swap-in. What is missing is not the swap but four pieces of per-game state that the system
keeps only once.

## Wall 1: SceShellCore refuses a second game

`checkExistingApp()` looks for another game and answers "close it" (0x80940010), even when that
game is already frozen.

Fix (`qr_patch`): in SceShellCore, after `cmp eax, 0x10000` (category of the new app), change
`jb +0x12` (`72 12`) to two nops (`90 90`). Games then take the same path as media apps: a running
app must be paused first, a paused one is left alone. Found by a 31-byte pattern that must match
exactly once; otherwise nothing is written.

## Wall 2: one A53MM app buffer

Every game needs one 8.9 MB A53MM app buffer (0x88ffe8 bytes). The kernel makes one at start-up and
keeps a pointer in a pool with room for one (`app_bufs[0]` at `87d51cb8`). A frozen game still
holds it, so the next game finds the pool empty and the kernel stops (`a53mm.c:371`,
`app_buf != NULL`).

Fix (`qr_buf`): allocate 0xa00000 bytes of direct memory aligned to 2 MB, check that it is
physically in one piece, check that the kernel can write it through the direct map, and write that
direct-map address into the empty pool. The program keeps running because the memory must stay
allocated. It only acts when exactly one game exists and the pool is empty.

- Game list: first context at `87de8438` (`+0` next, `+8` process, `+0x3120` its buffer).
- Leaving this out: the console stops shortly after the second game starts.

## Wall 3: ACM's wave 1 table is set at launch only

ACM has wave 0 (system) and wave 1 (the game). `acmInterface_ApplicationLaunch` (`84969ed0`)
allocates a 2 MB buffer per game, maps it at a kernel address, sets globals (`87a464d8` = kernel
address of the current game's buffer) and sets the wave table at `87ecc090 + 0x220`: four lists,
count (0x100) at `+0x78 + k*0x88`, pointer at `+0x80 + k*0x88` = buffer `+ 0xb848 + k*0x800`.

Swap-out (`8496a240`) clears the globals. Swap-in (`8496a2b0`) sets the globals again but not the
table. So after game B's launch the table points into B's buffer. When A wakes,
`sys_resume_process` -> `sceAcmSuspend_ProcessResumePhase0` (`84fc59c0`) -> `sceAcvHwStartWave`
(`8473d6f0`) writes through the stale pointers (fault at `84c8bb47`), and the console powers off.

Fix (`qr_switchd`, part 1): poll `87a464d8` every millisecond. When it holds a kernel address K and
the table is not K's, write the four counts and pointers for K. This must happen after swap-in
(K's buffer is not mapped while the game is swapped out) and before the wave starts. Kernel data
only.

A good wake prints, among others: `[ACM] sceAcvHwStartWave:1088 - Starting Wave 1 in VMID 1`,
`:1169 Finished`, `Resume process => 0`.

## Wall 4: one number in the security processor

At swap-out the kernel encrypts the game's graphics page tables (`sceSblTmrEncAmmPt`, `850396a0`)
and at swap-in decrypts them (`sceSblTmrDecAmmPt`, `850397d0`). Both always pass number 0, and the
security processor keeps one state per number. Two swapped-out games need two numbers.

In a switch the kernel first encrypts the game that leaves, then decrypts the game that returns.
So while the game with number s runs, encrypt must send s and decrypt the other number.

Fix (`qr_switchd`, part 2), kernel code changed once, 16 bytes per function:

| At | Original | New |
|---|---|---|
| `850396d4` | `mov [rbp-0x1b0],edi` ; `mov dword [rbp-0x1ac],0` | `mov rax,[rip+0x2c62c65]` ; `mov [rbp-0x1b0],rax` ; `66 90` |
| `850397f5` | `mov [rbp-0x1a0],edi` ; `mov dword [rbp-0x19c],0` | `mov rax,[rip+0x2c62b4c]` ; `mov [rbp-0x1a0],rax` ; `66 90` |

The two loads read `87c9c340` (encrypt) and `87c9c348` (decrypt). `rax` is free at both places (it
holds the stack canary, already stored). Three seconds after a game's buffer became current, the
guard writes that game's number to the first place and the other number to the second. The first
game seen is 0, the second 1.

At the same moment the guard reads the A53MM game list and each game's process id. A number whose
process is gone is free again, and a new game takes it. The process id is needed because a new game
was seen getting the same ACM buffer address as the game closed just before it.

The two places are elements 6 and 7 of the 8-entry stack-protector array at `87c9c310`. Compiled
code only reads element 0. Writing `87c9c310` itself would make every kernel function return panic.

This needs kernel code to be writable, hence the Byepervisor start.

## The switcher menu (not a wall, but needed to make it usable)

Found by copying the console's menu databases before and after each action and comparing every
row (`/system_data/priv/mms/app.db`, user tables `tbl_iconinfo_<user>`, `tbl_concepticoninfo_<user>`,
and `tbl_version`).

- The switcher menu lists the titles whose `lastPlayedDate` is set, newest `lastPlayedIndex` first: the
  active game, two recent games, then media apps in their own section. It reads this each time it
  is opened. Some titles never get a played-record from the system and so never appear.
- `tbl_version.played_index` is the system's own counter for `lastPlayedIndex`. Anything that
  stamps a title must move this counter too, or the system's next stamp lands below.
- The home screen and the switcher menu show `tbl_iconinfo_<user>.titleName`.
- When a game is activated the system copies its `titleName` into its concept's
  `tbl_concepticoninfo_<user>.primaryTitleName`.
- The switcher menu takes the active game's name at activation and keeps it in memory. Correcting the
  database afterwards does not change what it shows.

`qr_menu` uses this. The guard sends it small UDP messages on 127.0.0.1:9135:

| Message | When | What `qr_menu` does |
|---|---|---|
| `clear` | a game's memory starts leaving (start of a switch) | takes "(Frozen)" off every name, so the game about to become active is plain when the menu takes its name |
| `run <pid>` | 3 s after a game is in | stamps the played-record (number from `played_index`), name plain in both fields |
| `frozen <pid>` | same moment, for the other kept game | appends " (Frozen)" to `titleName` |
| `gone <pid>` | a kept game was closed | name plain |

It only stamps titles that `tbl_contentinfo` marks as games (`categoryType` 0, `appType` 1). At
start it takes every leftover mark off.

What did not refresh the switcher menu's remembered name: changing the played order twice, raising
`tbl_version.table_access_index`, cleaning `primaryTitleName` afterwards.

## Rest mode

- Rest mode with one game frozen and one running: both survive; the running one continues.
- After a rest-mode wake the changed kernel code is still in place and still runs, and kernel data
  is still writable.
- After a rest-mode wake, reading kernel code from a payload (`kernel_copyout` of 16 bytes at
  `850396d4`) stops the system. Seen twice. The kernel itself does not re-protect its code at wake;
  whatever enforces this sits below the kernel and was not analysed.

That is why the numbers live in kernel data. An earlier guard rewrote the number in the code at
every switch; it worked until the first rest mode and then froze the system at the next switch.

## What went wrong along the way

| Symptom | Cause |
|---|---|
| Console off when game A wakes after game B was started | Wall 3, stale ACM wave 1 table |
| Console off seconds after the second game starts | Wall 2, second buffer not loaded |
| Game shows for 1 second after a rest-mode wake, then freeze | Guard read kernel code after the wake |
| Console off right after a rest-mode wake during a check | A read-only tool read kernel code after the wake |
| Byepervisor ends with blue light, then off | kstuff was loaded before it in that start, even if ended |

## Address table for porting

| What | 13.40 |
|---|---|
| Reference kernel base | `84390000` |
| SceShellCore jump | pattern search, `72 12` after `cmp eax, 0x10000` |
| A53MM pool `app_bufs[0]` | `87d51cb8` |
| Game list head | `87de8438`, buffer at context `+0x3120` |
| A53MM buffer size | `0x88ffe8` |
| ACM current-buffer global | `87a464d8` |
| ACM wave table | `87ecc090`, wave 1 at `+0x220`, lists `+0x78/+0x80 + k*0x88` |
| ACM list offsets in the buffer | `+0xb848 + k*0x800`, 0x100 entries |
| `sceSblTmrEncAmmPt` number store | `850396d4`, frame offset `-0x1b0` |
| `sceSblTmrDecAmmPt` number store | `850397f5`, frame offset `-0x1a0` |
| Spare data for the numbers | `87c9c340`, `87c9c348` (stack-protector array `87c9c310`, elements 6, 7) |

Useful anchors in the kernel image: the strings `sceSblTmrEncAmmPt`, `sceSblTmrDecAmmPt`,
`ERROR: %s(%d) SecReg(enc AMM PT TMR) failed: %d`, `a53mm.c`, and the `[ACM] sceAcvHwStartWave`
log lines.

## Open

- *Close Game* for the frozen game in the switcher menu's Options, and asking which game to close when a
  third is started. Both need code inside SceShellUI (Mono/C# with React Native); etaHEN's "Custom
  Game Options Menu" is the nearest existing work. Not started.
- A third game: third A53MM buffer and number 2.
- FPKG-installed games: APR keeps per-game globals (`87b663f8`, `87b66480`-`87b664c0`) and one
  `g_proc` (`87b5d320`) that a second game overwrites. Not fixed.
- Why a swapped-out game's ACM buffer is unmapped at its kernel address.
- Switching sooner than 3 seconds after the previous switch.
