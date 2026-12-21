# Can macOS 27.3 run on a Galaxy Tab S7+ (SM-T970)?

Research, not a port. Nothing here has run on the tablet, and nothing here is part of the OPPO Pad Mini build.
**Do not boot this repository's image on a Samsung tablet**: its drivers and memory map are for another chip.

## Short answer

The missing CPU features are not a dead end. The system libraries, programs and kernel extensions of macOS 27.3 (26C5035r) were checked, and the instructions a
Snapdragon 865+ lacks can be replaced or emulated. Apple's own library code gives right answers on an emulated CPU
without pointer authentication (PAC). What is unproven is everything above that: no macOS kernel has booted this way yet.

## The problem

The SM-T970 has a Snapdragon 865+ (SM8250: Cortex-A77 and Cortex-A55, ARMv8.2-A). macOS on Apple silicon is built for the
M1 as its oldest CPU, and 26C5035r still lists the 2020 M1 Macs as supported. Two groups of instructions are therefore
undefined on the tablet:

1. **PAC**, which every arm64e binary uses for calls, returns and pointers.
2. **Other M1 features**, such as three-way XOR (`eor3`) and complex arithmetic (`fcmla`).

iOS 27 has been started without PAC on a phone ([UniXNU-penang](https://github.com/Peticali/UniXNU-penang)). That solves
the first group only. The second is new with macOS, because iOS is built for older CPUs.

## What was measured

Source: the IPSW named in `profiles/os/macos-27.3-26C5035r/profile.toml` of UniXNU. All 439,851 signed pages of the shared
cache matched Apple's hashes before anything was counted. A second, independent parser gave the same totals for the cache.
The separate Safari and Rosetta images were not checked.

| Code | Instructions | One-for-one replacement | Has to be emulated |
| --- | ---: | ---: | ---: |
| System libraries (4,142, of which 4,017 hold code) | 936,574,797 | 32,693,083 | 429,259 |
| ...of those, Apple's AMX | | | 398,613 |
| ...of those, everything else | | | 30,646 |
| Programs and plug-ins on the system volume (5,077) | 296,869,511 | 10,548,348 | 4,290 |
| Kernel extensions UniXNU loads (72) | 4,464,768 | 222,696 | 397 |

AMX does not count against this tablet: no Qualcomm chip has it, so every macOS port to one already lives without it.

The remaining 30,646 sit in 88 of the 4,017 libraries:

| Instructions | Count | Images |
| --- | ---: | --- |
| `fcadd` `fcmla` | 25,270 | 25,037 of them in libBLAS |
| `fjcvtzs` | 2,113 | JavaScriptCore, WebCore |
| `eor3` `bcax` `rax1` `xar` | 1,919 | 82 images, mostly crypto and vector math |
| `sha512*` | 1,152 | crypto libraries; libcorecrypto checks the CPU first |
| `fmlal` `fmlsl` | 180 | libBNNS |
| `ldapur` `stlur`, `ldraa` with a large offset | 12 | libsystem_m, libwebrtc, CryptexServer |

Of the programs, 28 need emulation, most of it in Apple's copy protection (CoreFP, fairplayd, lskdd). launchd,
WindowServer, loginwindow, Finder, Dock and System Settings need none. Apple's own prebuilt kernels do use `ldapur`, but
UniXNU builds its kernel from source.

In the kernel, `eor3` is used without a check in EndpointSecurity (8), IO80211Family (1) and FairPlayIOKit (108). One of
those in the kernel is a panic, so they need patching before the first boot. The 7 hits in Libm look like
constants, not code.

## What was tested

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

UniXNU's patches, applied with `git apply` to `xnu-12377.121.6`:

- All 173 patches of the arm64e, SM8550 and macOS 27.3 series apply.
- On top of them, 9 of 10 no-PAC patches of UniXNU-penang apply. The tenth numbers that phone's cores.
- Of the 18 kernel patches of the [SM-T970 iPadOS port](https://github.com/rui12366B/UniXNU-gts7xlwifi), 8 apply, 2 apply
  with an offset, and 8 have to be redone. Applying is not the same as working.

## What this does not show

- No macOS kernel has been built or booted this way. Threads, dyld, launchd and the window server are untested.
- QEMU has no Cortex-A77. The Cortex-A76 has the same relevant gaps, but QEMU does not model timing or weak memory order.
- The cost of emulation is not measured. Each emulated instruction is a trap, so software that leans on `libBLAS` complex
  math or JavaScript number conversion will be slower until those spots get real replacements.
- Unaligned atomics, which the M1 allows inside 16 bytes and this CPU does not, cannot be found by scanning.
- FPSR exception flags are not emulated.

QEMU 8.2 reads `ldapur`/`stlur` with a negative offset from the wrong address. `exec_test.c` works around it.

## Next steps, each with a reason to stop

1. **Kernel in QEMU, no tablet needed.** Build the macOS 27.3 kernel, remove PAC as UniXNU-penang does, patch the 117
   unchecked `eor3`, add `nopac_emul.h` to the undefined-instruction handler, and boot with `-cpu cortex-a76` until launchd
   runs. *Stop if launchd cannot be reached.*
2. **A system image without PAC.** Use the rewritten cache, put its new CDHashes in the owner trust cache, and rebuild the
   signed root. Rewriting at rest matters: the cache is stored compressed, and changing its pages in memory breaks the
   check of their neighbours, a problem UniXNU-penang already met. *Stop if the login window cannot be reached in QEMU.*
3. **First boot on the tablet**: one core, text console. Samsung has no `fastboot boot`, so this is the first step that
   needs an unlocked bootloader, which erases the tablet.
4. **Drivers**: storage, display and touch from the iPadOS port, moved from its arm64 kernel to this arm64e one.
5. **Graphics**: UniXNU's current Metal driver supports Adreno 740 and 750 only. The older AdrenoMetal has a macOS 27
   build target and goes through Turnip, which supports the Adreno 650. Nobody has combined the two.

The iPadOS port assumes 8 GB of memory. A 6 GB tablet would need its own memory map, and macOS would be tight.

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

Prior art for the PAC rules: [IOS-26-Hot](https://github.com/nithinyadavamaraboina-online/IOS-26-Hot) and UniXNU-penang.
No code was taken from either.
