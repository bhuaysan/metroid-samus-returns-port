# Inventory of the game image

All numbers below were printed by:

```sh
python3 tools/inventory.py build/import
```

The script reads `build/import/code.elf` and `build/import/romfs.bin`, and the
ExHeader from the dump. Every entry is static analysis, marked `read`; nothing
here was taken from a live run.

## 1. Kernel calls (`read`)

Every unconditional `svc` in `.text` (A32), by kernel call number and site
count. Conditional `svc` sites are counted separately: **0**.

| number | name | sites |
| --- | --- | ---: |
| 0x01 | ControlMemory | 1 |
| 0x02 | QueryMemory | 1 |
| 0x03 | ExitProcess | 1 |
| 0x08 | CreateThread | 1 |
| 0x09 | ExitThread | 1 |
| 0x0a | SleepThread | 1 |
| 0x13 | CreateMutex | 1 |
| 0x14 | ReleaseMutex | 1 |
| 0x17 | CreateEvent | 1 |
| 0x18 | SignalEvent | 6 |
| 0x19 | ClearEvent | 7 |
| 0x1e | CreateMemoryBlock | 1 |
| 0x1f | MapMemoryBlock | 1 |
| 0x20 | UnmapMemoryBlock | 2 |
| 0x21 | CreateAddressArbiter | 1 |
| 0x22 | ArbitrateAddress | 1 |
| 0x23 | CloseHandle | 49 |
| 0x24 | WaitSynchronization1 | 14 |
| 0x25 | WaitSynchronizationN | 1 |
| 0x27 | DuplicateHandle | 1 |
| 0x28 | GetSystemTick | 13 |
| 0x2b | GetProcessInfo | 1 |
| 0x2d | ConnectToPort | 1 |
| 0x32 | SendSyncRequest | 51 |
| 0x35 | GetProcessId | 1 |
| 0x37 | GetThreadId | 1 |
| 0x38 | GetResourceLimit | 1 |
| 0x3a | GetResourceLimitCurrentValues | 1 |
| 0x3c | Break | 1 |

Total unconditional sites: **164**.

The names come from Okarina-RGDS `runtime/hle/svc_list.inc`; the image itself
carries no symbol names for kernel calls. A number missing from that table is
printed as `not sourced` instead of a guessed name; every number above is
present there.

## 2. Threads (`read`)

Every site calling CreateThread (`svc 0x08`):

| site | svc | processor id in r4 |
| --- | --- | --- |
| 0x0015b934 | 0x08 | not a constant |

No constant is loaded into r4 before the call; r4 is loaded from the stack.

## 3. Floating point (`read`)

Every write to FPSCR (`vmsr fpscr, rX`):

| address | register | value |
| --- | --- | --- |
| 0x00142214 | r0 | 0x03000000 |

The value is a constant loaded before the write.

## 4. ExHeader (`read`)

The ACI begins at `0x200`; its ARM11 local system capabilities hold Flag1 at
`+0xC`, Flag2 at `+0xD`, Flag0 at `+0xE` and the resource limit descriptors at
`+0x10`, whose first byte controls the maximum CpuTime (3dbrew "NCCH/Extended
Header").

| field | offset | value |
| --- | --- | --- |
| Flag1 | `0x20C` | `0x03`: bit 0 L2 cache, bit 1 804 MHz, both New3DS only |
| Flag2 | `0x20D` | `0x01`: New3DS system mode 1, 124 MB for the application |
| Flag0 | `0x20E` | `0x04` |
| ideal processor | `0x20E` bits 0-1 | 0 |
| affinity mask | `0x20E` bits 2-3 | 1 |
| Old3DS system mode | `0x20E` bits 4-7 | 0 |
| maximum CpuTime | `0x210` | `0x9E`: 30 in bits 0-6, and bit 7, which no saved page explains |
| `.code` compressed | `0x0D` bit 0 | yes |
| kernel release version | a word of the 28 at `0x370`, bits 0-15 | `0x0234` (2.52) |

The kernel maps the LINEAR memory of a process at `0x30000000`-`0x38000000`
when this version is `0x022c` or later, and at `0x14000000` before that
(3dbrew "Memory Management"). This title's is at `0x30000000`. Ocarina's was
at `0x14000000`: a place in imported code that names `0x14000000`,
`0x1C000000` or the distance `0x0C000000` to the physical address is wrong
here.

## 5. RomFS files per extension (`read`)

| extension | files |
| --- | ---: |
| pkg | 368 |
| bctex | 152 |
| bcwav | 148 |
| bshdat | 55 |
| lc | 53 |
| bmsmsd | 16 |
| txt | 12 |
| bpsi | 2 |
| blsnd | 1 |
| bmdefs | 1 |
| bmsmd | 1 |
| toc | 1 |

Total files: **810**.

## 6. Callers of the CreateThread wrapper (`read`)

The function containing `0x0015b934` is `0x0015b928` (body
`0x0015b928`–`0x0015b94b`). It takes the processor id from the second stack
word (caller `[sp+4]`, loaded into `r4` from `[sp,#0xc]` after its own
`stmdb`), then issues `svc 0x08`.

The callers of `0x0015b928` are wrappers `0x0018bce8` (call site
`0x0018bd8c`) and `0x002fd0e4` (call site `0x002fd19c`). The first chain
passes the processor id through `0x001695a0`, `0x00169770` and `0x0013c7d8`;
the latter derives `r5` as 0 or 1 from `r3` (stored at `[r4,#0x3c]`), and
all four callers of `0x0013c7d8` pass `r3 = 0`. The second chain passes the
processor id through `0x002fd0e4`; `0x00426014` forwards it unchanged from
its caller's stack.

| call site | processor id | source |
| --- | --- | --- |
| 0x00100188 | -2 (`0xFFFFFFFE`) | constant, `r5` |
| 0x001005fa | -2 (`0xFFFFFFFE`) | constant, `r3` |
| 0x00106080 | -2 (`0xFFFFFFFE`) | constant, `r3` |
| 0x0011fc40 | 0 | constant, `r3` |
| 0x00127ce8 | 0 | constant, `r3` |
| 0x00127d84 | 0 | constant, `r3` |
| 0x0013eab4 | 0 | constant, `r3` |
| 0x001521a8 | -2 (`0xFFFFFFFE`) | constant, `r1` |
| 0x001c9c00 | -2 (`0xFFFFFFFE`) | constant, `r1` |
| 0x00598c08 | 0 | constant, `r5` |
| 0x0059aff0 | 1 | constant, `r12` |
| 0x0059b038 | 1 | constant, `r3` |

## 7. Thumb code (`read`)

Ghidra 12.2 through the `rea` MCP server on `build/import/code.elf` resolves
`0x001005fa` to the Thumb function `0x00100584`–`0x00100609` (134 bytes,
TMode `1` at entry). The instruction at `0x001005fa` is a 4-byte Thumb `blx`
to `0x002fd0e4`; it is a real call site, and section 6's address is not a
mistake. Thumb uses 16-bit opcodes, with long branches and calls occupying two
halfwords (32 bits), so Thumb code is halfword-aligned; bit 0 of a code value
selects the Thumb state (problemkaputt.de, GBATEK, "ARM 16bit Instruction Set
(THUMB Code)", "THUMB.5", "THUMB.19": <https://problemkaputt.de/gbatek.htm>,
saved in `docs/reference/SOURCES.md`).

Ghidra marks 1,023 function entries in `.text` as Thumb (TMode `1`). They are
concentrated in two ranges: `0x00100048`–`0x00108d42` (611 entries) and
`0x002fcee8`–`0x00308cde` (303 entries). The other 109 entries are scattered
in small groups across `0x001203d8`–`0x006ad148`: prologue-shaped halfword
seeds outside those ranges (literal pools and data), not a contiguous Thumb
code region.

The two ranges are not alike for the patcher (`runtime/guest/patch.cpp`),
which looks at every word of the segment (measured on 2026-12-17 with
`tools/run-guest.sh`):

| | `0x00100048`–`0x00108d49` | `0x002fcee8`–`0x00308cde` |
| --- | --- | --- |
| what it holds | Thumb functions and their data; the last one ends at `0x00108d49` | Thumb and A32 code mixed |
| unconditional `svc` | 0 | 9, among them SendSyncRequest at `0x002fd750` |
| thread-register reads, barriers | 0, 0 | 3, 1 |
| Thumb code that looks like a conditional `svc` | 3: `0x00104278`, `0x00104b9c`, `0x00105498` | 0 |

So the title row names the first range only. With it the patcher rewrites 164
service calls, the number of section 1. Without a range it rewrites 167 and
damages three places in Thumb code. With both it rewrites 155, and the game
ends with an illegal instruction before it asks for `APT:A`.

Ghidra decodes two Thumb `svc` words at `0x0065aa88` (`0x84`) and
`0x0065aa8c` (`0x44`); both are inside a data block, not in Thumb code, and
are not call sites. No `svc` exists in Thumb code:

| number | name | sites |
| --- | --- | ---: |
| — | none | 0 |

There are no Thumb `svc` sites, so `tools/inventory.py` keeps its A32-only
kernel-call scan.

## 8. Values that imported code may have wrong (`read`)

The runtime comes from a project for another game. Its code can be copied
without a fault and still be wrong here, where a value depends on the title.
Read this before importing or reviewing such code.

| what | this title | where it comes from |
| --- | --- | --- |
| kernel release | `0x0234` | section 4; a page that says "since 8.0.0" or "for newer titles" means `0x022c` and later, so this title |
| LINEAR memory | `0x30000000`-`0x38000000` | 3dbrew "Memory Management", by the kernel release |
| application memory on an Old3DS | 64 MB | section 4, system mode 0 |
| application memory on a New3DS | 124 MB | section 4, Flag2; the port shows the game an Old3DS |
| image | `0x00100000`-`0x007CEE10` | the segments of `code.elf` |
| main stack | `0x20000` bytes | ExHeader `0x1C`, and `code.elf` |
| processor ids of threads | -2, 0, 1 | section 6 |
| FPSCR | `0x03000000` | section 3 |
| VRAM permission | not measured; assumed read-only in `runtime/hle/ipc_gsp.cpp` | no ExHeader dump in this tree; 3dbrew "Memory layout" gives only `0x1F000000`, `0x600000` and "access to this is specified by the exheader" |
| kernel calls the reference leaves out and this title has | `QueryMemory`, `CreateMutex`, `CreateMemoryBlock`, `UnmapMemoryBlock`, `WaitSynchronization1`, `GetProcessInfo`, `GetThreadId`, `Break` | section 1, against `svc_list.inc` at Okarina-RGDS `6fb560d253cab814765f3bec71058ef5c8ed8950` |
| syscore CPU time | the game asks for 30 %; a higher value is not known to be allowed | section 4, maximum CpuTime |
| HID shared memory | size `0x2B0`, mapped as one `0x1000` page with permission 1; sections at `+0xA8`, `+0x108`, `+0x158`, `+0x238` | section 12; 3dbrew "HID Shared Memory" (in `docs/reference/SOURCES.md`) gives the layout for System-version v4.4 - 9.0.0-20, and this title's image uses the same size and offsets |
| region | EUR, 2 | section 9 |
| languages | `en` 1, `fr` 2, `de` 3, `it` 4, `es` 5, `nl` 8 | section 9 |

A value that is missing here is not known to be the same. Find it in the
ExHeader or in `code.elf` and add it, or mark it as an `ASSUMPTION`.

## 9. Region and languages (`read`)

The dump's NCCH header holds the program id `0x00040000001bfb00` (`+0x118`) and
the product code `CTR-P-A9AP` (`+0x150`). This is the European release, so the
console's region is 2 (3dbrew "Nandrw/sys/SecureInfo A", "SecureInfo Region
Values"). The language values are those of 3dbrew "Config Savegame",
"Languages".

| address | what it does |
| --- | --- |
| `0x00101076` | reads the one byte of cfg block `0x000A0002`, the language |
| `0x00100fb6` | gets the region |
| `0x0010109c` | checks the language against the region: for EUR it accepts 1 to 5, 8, 9 and 10 |
| `0x00100fca` | the region's default language, for one that is not accepted; EUR: 1 |
| `0x0011f844` | turns the language into the text file the game loads; the call is at `0x0011f864`, the jump table at `0x0011f874` |

EN 1, FR 2, DE 3, IT 4, ES 5 and NL 8 have a text file of their own. PT 9 has a
case of its own, but it ends at the English file. RU 10 and every other value
take the English file too.

## 10. Kernel call sites for WaitSynchronization1 and GetThreadId (`read`)

Read from `build/import/code.elf` at the addresses below.

- WaitSynchronization1 (svc 0x24): the wrapper at `0x002fd720` is `svc #0x24; bx lr`.
  It is called from `lr` `0x00100409` with `r0` = the handle and `r2-r3` = timeout `-1`
  (`0xFFFFFFFFFFFFFFFF`). This agrees with 3dbrew "Kernel ABI" row 0x24 (`r0`
  handle, `r2-r3` s64 timeout, `r0` result); the game reads only `r0`.
- GetThreadId (svc 0x37): the wrapper `0x0017e338`-`0x0017e34c` saves `r0` on the stack,
  issues `svc #0x37` with `r1` = the thread handle, then stores the returned `r1` into the
  saved `r0` and returns `r0`. It is called from `0x00137c6c`, and the caller stores the
  value at `[r4, #0x24]`. The register contract is therefore `r1` in = handle, `r0` out =
  result, `r1` out = thread ID. The saved 3dbrew "SVC" page lists
  `GetThreadId(u32* threadId, Handle thread)`; its "Kernel ABI" page has no 0x37 register
  row.

## 11. Kernel call site for CreateMutex (`read`)

Read from `build/import/code.elf` at the addresses below.

- CreateMutex (svc 0x13): the wrapper `0x0021f914`-`0x0021f928` saves `r0` on the stack,
  issues `svc #0x13` at `0x0021f918`, then stores the returned `r1` into the saved `r0` and
  returns `r0`. Its caller passes `r0` = a stack output word (`0x00425f4c` moves `sp` into
  `r0`) and `r1 = 0` (`0x00425f2c` sets `r1` to 0); the call is at `0x00425f50`, returning to
  `0x00425f54`. The register contract is therefore `r1` in = initially locked,
  `r0` out = result, `r1` out = mutex handle; `r0` is the caller's output pointer, not a
  handle to write. The saved 3dbrew "SVC" page lists
  `CreateMutex(Handle* mutex, bool initialLocked)`; its "Kernel ABI" page has no 0x13
  register row.

## 12. HID shared memory (`read`)

Read from `build/import/code.elf` at the addresses below.

- The game's GetIPCHandles wrapper at `0x0014eab0` writes command `0x000A0000`
  (`0x0014ead0`) and sends it with `SendSyncRequest` (`0x0014eae0`).
- Its caller at `0x00137f34` calls it at `0x00137fc8`. After success it calls the
  helper at `0x001c90c8` (`0x00137fd8`-`0x00137fe4`) with the block handle, size
  `0x2B0` and permission 1. The helper rounds the size up to `0x1000`
  (`0x001c90c8`-`0x001c90e0`), allocates the mapping address for that rounded size
  through `0x001adc50` at `0x001c9128`, and issues `MapMemoryBlock` (`svc 0x1f`) at
  `0x001c9150` with the block handle, that returned address, permission 1 and
  DONTCARE `0x10000000`.
- The caller then loads the mapped block base (`0x00137fe8`) and stores pointers
  to block `+0xA8`, `+0x108`, `+0x158` and `+0x238` (`0x00137fe8`-`0x0013800c`).

The `0x2B0` size and these offsets match 3dbrew "HID Shared Memory"
(`docs/reference/SOURCES.md`), whose size and offsets are noted for System-version
v4.4 - 9.0.0-20; this title's image shows the same layout.

## 13. Directory commands (`read`)

Read from `build/import/code.elf` at the addresses below.

- FS:OpenDirectory: the wrapper at `0x00423a2c` writes header literal `0x080b0102`
  (`0x00423a8c`) and sends it with `SendSyncRequest` (`0x00423a70`); the caller
  `0x00423268` calls it at `0x004232b8`.
- The game's higher-level OpenDirectory caller at `0x00520690`, through `0x00422f2c`, only
  checks the sign of the result (`result >> 31`), reading any failure as "not there" (Ghidra on
  `build/import/code.elf`).
- FSDir:Read: the wrapper at `0x00423df0` writes header literal `0x08010042`
  (`0x00423e40`) and sends it with `SendSyncRequest` (`0x00423e24`). It computes
  word 2 as `((Entry Count * 0x228) << 4) | 0xC`: `0x00423e14` multiplies r3 by
  `0x228` and `0x00423e18` combines it shifted left by 4 with `0xC`.
- FSDir:Close: the wrapper at `0x00423e44` writes header literal `0x08020000`
  (`0x00423e6c`) and sends it with `SendSyncRequest` (`0x00423e58`).

## 14. SendSyncRequest wrappers (`read`)

Read from `build/import/code.elf` at the addresses below. Each thread is given a `0x200`-byte
thread-local-storage block by the kernel (3dbrew "Thread Local Storage", listed in
`docs/reference/SOURCES.md`), so a command-buffer address at TLS `+0x80` has the low nine bits
`0x80`; the request and reply travel there (3dbrew "IPC"). There are 51 unconditional
`svc 0x32` sites, and their wrappers reach TLS `+0x80` in three ways:

- 47 sites reach it with a pre-indexed store with writeback, `str rX, [r4, #0x80]!`, after
  `mrc p15, 0, r4, c13, c0, 3`. The writeback changes `r4` to TLS `+0x80`, so at the `svc`
  `r4` is the command-buffer address, not the TLS base. The sites are `0x00137b4c`,
  `0x0014e8b4`, `0x0014eae0`, `0x00169458`, `0x00169a5c`, `0x0018be98`, `0x0018c488`,
  `0x0018c4b0`, `0x001ad220`, `0x001ade4c`, `0x001ade84`, `0x001ae460`, `0x001ae4a0`,
  `0x001ae4e8`, `0x001c9ce0`, `0x001c9d0c`, `0x001c9d34`, `0x001c9d90`, `0x001c9dbc`,
  `0x001e2eac`, `0x001e2f0c`, `0x0020f95c`, `0x00423984`, `0x004239d8`, `0x00423a70`,
  `0x00423ae4`, `0x00423b3c`, `0x00423b90`, `0x00423be0`, `0x00423c4c`, `0x00423c84`,
  `0x00423cb4`, `0x00423d0c`, `0x00423d40`, `0x00423d98`, `0x00423dd0`, `0x00423e58`,
  `0x00426680`, `0x004266bc`, `0x004266fc`, `0x00426748`, `0x004267a4`, `0x004267e0`,
  `0x00426820`, `0x00426854`, `0x00426894`, `0x0042afd8`. The `GetIPCHandles` wrapper
  `0x0014eab0` is one: `0x0014eacc` reads TLS into `r4`, `0x0014ead4` is
  `str r0, [r4, #0x80]!` (command `0x000A0000`), and `0x0014eae0` issues the `svc`.
- 2 sites read TLS into `r4` and add `0x80` explicitly: `0x00423a14` (`add r4, r4, #0x80`
  at `0x00423a08`) and `0x00423e24` (`add r4, r4, #0x80` at `0x00423e00`).
- 1 site, `0x001e2e78` in wrapper `0x001e2e40`, reads TLS into `r5` and writes with
  `str r4, [r5, #0x80]!` at `0x001e2e50`, then reads TLS again into `r1` and computes
  `r4 = r1 + 0x180` at `0x001e2e5c`-`0x001e2e60`. At the `svc`, the command-buffer address
  is in `r5`, while `r4` is TLS `+0x180`.
- The remaining site, `0x002fd750`, is a bare A32 leaf `svc #0x32; bx lr` (`0x002fd754` is
  `bx lr`) with no register setup. The image has 79 Thumb `blx` callers of it; each reads the
  TLS base through `0x002fd728` (`mrc p15, 0, r0, c13, c0, 3; bx lr`), adds `0x80`, and stores
  the pointer at `[sp, #4]` before the call (for example `0x00100424` at `0x0010042c`, and
  `0x002febb4` at `0x002febc6`). The leaf does not change `sp`, so at the `svc` `[sp, #4]`
  holds TLS `+0x80`. Of the 79 callers, 12 load that pointer into `r1` after the store and
  leave `r1` unchanged until the call, so `r1` holds TLS `+0x80` at the `svc` (the leaf does
  not touch `r1`): `0x00100448` (load `0x0010043e`), `0x00100734` (`0x0010072a`),
  `0x00101ef4` (`0x00101eea`), `0x00102c9c` (`0x00102c94`), `0x00102f5a` (`0x00102f52`),
  `0x001034d4` (`0x001034ca`), `0x0010384c` (`0x00103844`), `0x00103884` (`0x0010387c`),
  `0x001066d0` (`0x001066c6`), `0x002febe4` (`0x002febda`), `0x002ffaa8` (`0x002ffa9e`) and
  `0x002ffae4` (`0x002ffada`). The other 67 callers leave no register holding TLS `+0x80` at
  the `svc`; the pointer remains at `[sp, #4]`.

At the 50 sites other than `0x002fd750`, the instruction after `svc #0x32` is `and r1, r0, #...`
(31 sites), `ands r1, r0, #...` (18 sites) or `stm r5, {r6, r8}` (`0x004267a8`, after the site
at `0x004267a4`); none of them branches or writes `r0` or `r4`. At `0x002fd750` the following
instruction is `bx lr`, so `site + 8` (`0x002fd758`) lies in the next function. A site followed
by `bx lr` stops by name in `tools/azahar-svctrace.py` instead of placing a return breakpoint
at `site + 8` or at the caller's `lr`: at the 12 callers that leave TLS `+0x80` in `r1`, the
script locates the command buffer in `r1` and stops because the caller's `lr` return breakpoint
is not implemented; at the other 67 callers it finds no register holding TLS `+0x80` and stops
for that reason. It never reads a reply through `0x002fd750`.
