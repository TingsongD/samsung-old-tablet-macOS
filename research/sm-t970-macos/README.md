# Can macOS run on a Galaxy Tab S7+ (SM-T970)?

Research, not a port. Nothing here has run on an SM-T970, and nothing here is part of the OPPO Pad Mini build.
**Do not boot this repository's image on a Samsung tablet**: its drivers and memory map are for another chip.

## Short answer

Probably yes. macOS already runs on other tablets with the same chip (SM8250: Snapdragon 865, 865+ and 870, with the
Adreno 650), by two different routes. As of 22 December 2026 neither project has a report for the SM-T970 itself.

| | [iDroid](https://github.com/tiann/iDroid) | [UniXNU-pipa-macos27](https://github.com/DevEslam1/UniXNU-pipa-macos27) |
| --- | --- | --- |
| What it is | An Android app. Its own small program stands in for Apple's kernel | macOS started instead of Android |
| macOS | 27.2.1, marked as an experiment | 27.3 |
| Seen on this chip | Desktop on a Lenovo Tab P12 Pro ([#3629](https://github.com/tiann/iDroid/issues/3629)) and a Xiaomi Pad 5 Pro 5G ([#4179](https://github.com/tiann/iDroid/issues/4179)) | Xiaomi Pad 6: display, graphics, touch, Bluetooth, Wi-Fi and speakers, with faults such as a blank Terminal window |
| Cost to the tablet | None: no root, no unlocking, nothing erased | Unlocked bootloader, which erases it, and drivers for the SM-T970 that do not exist yet |

These are the projects' own reports. Nothing was reproduced here.

**Try iDroid first.** Its setup checks the processor, kernel, memory, storage and graphics before it downloads anything.

## iDroid on this chip

- **Processor.** The chip has no pointer authentication (PAC). iDroid accepts that with Linux 4.19 or later and does the
  missing instructions in software.
- **Graphics.** Qualcomm's driver is too old, so the app uses the Turnip driver it brings along. A change made for the
  Adreno 650 ([#1336](https://github.com/tiann/iDroid/pull/1336)) removed the feature that had ruled it out.
- **Needs.** About 14 GB to download and 65 GB free. 8 GB of memory is recommended, and the project has tested 6 GB with
  the iPhone system only.
- **Safari.** It crashed in a loop on the Lenovo with v0.10. A fix for what is probably the same fault, found on a
  Galaxy Z Fold3 ([#3808](https://github.com/tiann/iDroid/pull/3808)), came after v0.11.0, the latest release on
  22 December. Until the next release, only the beta builds have it.
- **Samsung.** Two Samsung phones whose chips also lack PAC run it: the Fold3 loads pages in macOS Safari with that fix,
  and a Galaxy A52s reached the iOS Home Screen ([#899](https://github.com/tiann/iDroid/discussions/899)). But the owner
  of a Galaxy S20 FE with a Snapdragon 865 wrote that the device restarts while starting iOS
  ([#3601](https://github.com/tiann/iDroid/issues/3601)). That was closed without logs, so the cause is unknown.

## The native route

It would start from UniXNU-pipa-macos27, which has the macOS kernel, software PAC and Adreno 650 graphics for this chip.
Missing for the SM-T970:

1. **Its drivers.** The [SM-T970 iPadOS port](https://github.com/rui12366B/UniXNU-gts7xlwifi) has storage, display, touch,
   S Pen, sound and battery, for an older kernel without arm64e. Of its 18 kernel patches, 8 apply to the macOS 27.3
   kernel, 2 apply with an offset and 8 have to be redone. Applying is not the same as working.
2. **Boot firmware.** Two public recipes build one for this tablet:
   [UniXNU-sm-t970](https://github.com/CakeAL/UniXNU-sm-t970), made for iPadOS, and
   [tab-s7plus-linux](https://github.com/denzi2406/tab-s7plus-linux), made for Linux.
3. **A way to test.** Samsung has no `fastboot boot`, so every attempt is written to the tablet.
4. **Memory.** The iPadOS port assumes 8 GB. A 6 GB tablet needs its own memory map.

## What this folder adds

macOS on Apple silicon is built for the M1 as its oldest CPU, and 26C5035r still lists the 2020 M1 Macs as supported. An
SM8250 (Cortex-A77 and Cortex-A55, ARMv8.2-A) lacks PAC and several other M1 instructions. The tools here count them in
Apple's files, replace what has a one-for-one equivalent, and emulate the rest.

### Counted in macOS 27.3 (26C5035r)

All 439,851 signed pages of the shared cache matched Apple's hashes before anything was counted, and a second, independent
parser gave the same totals for the cache. The separate Safari and Rosetta images were not checked.

| Code | Instructions | One-for-one replacement | Has to be emulated |
| --- | ---: | ---: | ---: |
| System libraries (4,142, of which 4,017 hold code) | 936,574,797 | 32,693,083 | 429,259 |
| ...of those, Apple's AMX | | | 398,613 |
| ...of those, everything else | | | 30,646 |
| Programs and plug-ins on the system volume (5,077) | 296,869,511 | 10,548,348 | 4,290 |
| Kernel extensions UniXNU loads (72) | 4,464,768 | 222,696 | 397 |

AMX does not count against this tablet: no Qualcomm chip has it, so every macOS port to one already lives without it. The
other 30,646 sit in 88 libraries. launchd, WindowServer, loginwindow, Finder, Dock and System Settings need no emulation.

In the kernel, `eor3` is used without a check in EndpointSecurity (8), IO80211Family (1) and FairPlayIOKit (108). One of
those is a panic unless the kernel handles it.

### Which of them each project handles

From reading iDroid at `215a3b8` and UniXNU-pipa-macos27 at `3f37f3c`, not from running them.

| Instructions | Where macOS has them | iDroid | pipa |
| --- | --- | --- | --- |
| PAC | everywhere | yes | yes |
| `eor3` `bcax` `rax1` `xar` | 82 libraries, FairPlay | yes | yes |
| `fjcvtzs` | JavaScriptCore, WebCore | yes | yes |
| `ldapur` `stlur` | a few libraries, some apps | after v0.11.0 | yes |
| `sha512*` | crypto; libcorecrypto checks the CPU first | no | yes |
| `fcadd` `fcmla` | 25,037 of 25,270 in libBLAS | **no** | yes |
| `fmlal` `fmlsl` | 180 in libBNNS | **no** | **no** |
| `frint32*` `frint64*` | made by Safari's JavaScript engine while it runs | after v0.11.0 | **no** |

A "no" can end a program that reaches the instruction. Simple complex-number routines of libBLAS ran without `fcmla` on
an emulated CPU that lacks it. Its larger ones were not reached.

### Tested here

`run_tests.sh`, on Linux, no Apple files needed:

- `nopac_isa.h` agrees with LLVM's `apple-m1`, `cortex-a77` and `cortex-a55` decoders on 30 million instruction words.
- Every emulated instruction gives the same result on QEMU's Cortex-A76 (which lacks them) as on a CPU that has them,
  under random inputs, rounding modes and flags. Without the handler the same program dies at the first PAC instruction.

`apple_code_test.py`, with a shared cache you supply: functions of Apple's libraries on QEMU's Cortex-A76, compared with
Python's answers.

| Function | Untouched, no handler | Untouched, with handler | Rewritten cache |
| --- | --- | --- | --- |
| `qsort` | illegal instruction | right, 20 rewritten | right, no traps |
| SHA-256, SHA-512 | illegal instruction | right, 25 rewritten | right, no traps |
| zlib and LZFSE decoding | illegal instruction | right, 60 rewritten | right, no traps |
| vector `sin`, `exp` | illegal instruction | right, 20 emulated | right, 20 emulated |
| `strlen`, `memcmp`, CRC-32, `sin` `exp` `tgamma` and others, `zdotu`, Unicode | right | right | right |

### Limits

- No kernel was built or booted here.
- A scan of files cannot see code a program makes while it runs, such as Safari's JavaScript, or unaligned atomics, which
  the M1 allows inside 16 bytes and this CPU does not.
- QEMU has no Cortex-A77. The Cortex-A76 has the same relevant gaps, but QEMU does not model timing or weak memory order.
- The cost of emulation was not measured, and FPSR exception flags are not emulated.
- QEMU 8.2 reads `ldapur` and `stlur` with a negative offset from the wrong address. `exec_test.c` works around it.

## Using the tools

```sh
./run_tests.sh
```

```sh
python3 nopac_cache.py scan /path/to/dyld_shared_cache_arm64e
```

```sh
python3 nopac_cache.py rewrite /path/to/dyld_shared_cache_arm64e /path/to/output
```

```sh
python3 apple_code_test.py /path/to/dyld_shared_cache_arm64e /path/to/output/dyld_shared_cache_arm64e
```

Needs Ubuntu 24.04 packages `clang-20 llvm-20-dev gcc-aarch64-linux-gnu qemu-user`. Apple's files are inputs only: never
commit them or the rewritten copies.

| File | Content |
| --- | --- |
| `nopac_isa.h` | Which instructions are missing, and their one-for-one replacements |
| `nopac_emul.h` | Emulation of the rest, for a kernel trap handler |
| `llvm_check.c`, `exec_test.c` | The two checks behind `run_tests.sh` |
| `nopac_cache.py`, `nopac_words.c` | Scan or rewrite a shared cache, Mach-O files or a kernel collection |
| `apple_code_test.py`, `apple_code_test.c` | Apple's functions on a CPU without PAC |

The method was used before on phones without PAC by [IOS-26-Hot](https://github.com/nithinyadavamaraboina-online/IOS-26-Hot)
and [UniXNU-penang](https://github.com/Peticali/UniXNU-penang). No code was taken from any project named here.
