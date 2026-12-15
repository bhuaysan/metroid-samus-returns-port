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

| field | offset | value |
| --- | --- | --- |
| system mode | `0x3FF` | 3 — ASSUMPTION: `0x3FF` is the ExHeader "system mode" field and value `3` means system mode 3; flips if a saved ExHeader description places the field at another offset or defines value `3` differently |
| CPU speed flag | `0x0D` bit 1 | set |
| L2 cache flag | `0x0D` bit 2 | clear |
| ideal processor | `0x3F4` | 0 |
| affinity mask | `0x3F5` | 0 |
| `.code` compressed | `0x0D` bit 0 | yes |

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
