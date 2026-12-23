# Can macOS run on a Galaxy Tab S7+ (SM-T970)?

Research, not a port. Nothing here has run on an SM-T970, and nothing here is part of the OPPO Pad Mini build.
**Do not boot this repository's image on a Samsung tablet**: its drivers and memory map are for another chip.

## Short answer

Probably yes. macOS already runs on other devices with the same chip (SM8250: Snapdragon 865, 865+ and 870, with the
Adreno 650), by two different routes. As of 22 December 2026 none of these projects has a report for the SM-T970 itself.

| | [iDroid](https://github.com/tiann/iDroid) | Native macOS |
| --- | --- | --- |
| What it is | An Android app. Its own small program stands in for Apple's kernel | macOS started instead of Android |
| Seen on this chip | macOS 27.2.1, which the app marks as an experiment. Desktop on a Lenovo Tab P12 Pro ([#3629](https://github.com/tiann/iDroid/issues/3629)) and a Xiaomi Pad 5 Pro 5G ([#4179](https://github.com/tiann/iDroid/issues/4179)) | macOS 27.3 on a Xiaomi Pad 6 ([UniXNU-pipa-macos27](https://github.com/DevEslam1/UniXNU-pipa-macos27)): display, graphics, touch, Bluetooth, Wi-Fi and speakers, with faults such as a blank Terminal window. macOS 13.4 on a Samsung Galaxy S20 Ultra ([macos-z3q](https://github.com/ch1tmdgus/macos-z3q)): Finder and Dock, without graphics acceleration and with touch off target |
| Cost to the tablet | None: no root, no unlocking, nothing erased | Unlocked bootloader, which erases it, and drivers for the SM-T970 that do not exist yet |

These are the projects' own reports. Nothing was reproduced here.

**Try iDroid first, and pick its Mac system.** Its setup checks the processor, kernel, memory, storage and graphics before
it downloads anything.

## iDroid on this chip

- **Pick the Mac, not the iPhone.** iDroid offers several Apple systems. On this chip, both reports about the Mac one come
  from a working desktop. The iPhone one is what fails: on a Galaxy Note20 Ultra
  ([#4394](https://github.com/tiann/iDroid/issues/4394)), a Galaxy S20 FE
  ([#3601](https://github.com/tiann/iDroid/issues/3601)) and a Xiaomi Mi 10T Pro
  ([#2748](https://github.com/tiann/iDroid/issues/2748)). A Galaxy S20+ ran it with v0.7.1 but not with v0.8
  ([#1851](https://github.com/tiann/iDroid/issues/1851)).
- **Samsung.** The Note20 Ultra is the closest match to the SM-T970: the same Snapdragon 865+, and Android 13. In all three
  starts it logged, the graphics process stopped after 7 to 32 seconds, for a reason nobody has found yet. No report was
  found of the Mac system on a Samsung with this chip. It does run on a Galaxy Z Fold3, whose chip also has no pointer
  authentication (PAC).
- **Use a beta build.** This chip lacks `ldapur`, `stlur` and `frint32z`, among others. iDroid has emulated these since
  21 December ([#3808](https://github.com/tiann/iDroid/pull/3808), [#4013](https://github.com/tiann/iDroid/pull/4013)),
  and v0.11.0, the latest release on 22 December, is older than that. The first change probably also ends a Safari crash
  loop that the Lenovo had with v0.10.
- **Processor.** iDroid accepts a chip without PAC if Android runs on Linux 4.19 or later. It does the missing instructions
  in software.
- **Graphics.** Qualcomm's driver is too old, so the app uses the Turnip driver it brings along. A change made for the
  Adreno 650 ([#1336](https://github.com/tiann/iDroid/pull/1336)) removed the feature that had ruled it out.
- **Needs.** About 14 GB to download, 65 GB free, and Android 11 or later. 8 GB of memory is recommended, and the project
  has tested 6 GB with the iPhone system only.

### Trying it on the SM-T970

These steps come from iDroid's README and source at `529c954`. They were not tried here.

1. Check that the tablet has Android 11 or later and 65 GB free.
2. Install the app from iDroid's [beta page](https://github.com/tiann/iDroid/releases/tag/beta).
3. On its first screen, choose macOS (MacBook Air).
4. Lift Android's limit on child processes when the app asks. Android 13 may not have the switch for it. The app then shows
   three commands to run from a computer.
5. Once macOS is installed, sign in as `darwin` with the password `darwin`.
6. If the picture goes black, set Settings > Display and graphics > Turnip GPU Mode to Sysmem Fallback and start again.
   This is a guess: no report says that it helps.
7. If it still fails, report it to iDroid with the file from Settings > Feedback and diagnostics > Share logs. The S20 FE
   report was closed because it had none.

## The native route

It would start from UniXNU-pipa-macos27, which has the macOS kernel, software PAC and Adreno 650 graphics for this chip.
What the SM-T970 still needs, and who has part of it:

1. **Its drivers.** The [SM-T970 iPadOS port](https://github.com/rui12366B/UniXNU-gts7xlwifi) has storage, display, touch,
   S Pen, sound and battery, for an older kernel without arm64e. Of its 18 kernel patches, 8 apply to the macOS 27.3
   kernel, 2 apply with an offset and 8 have to be redone. Applying is not the same as working. The port has no USB host
   mode, so no USB keyboard or hub. The [Galaxy Tab S8 port](https://github.com/Jakjjeong/UniXNU-gts8wifi) has that and
   charging on macOS 27.3, both through the MAX77705, the power chip that the SM-T970 uses too.
2. **Boot firmware.** Two public recipes build one for this tablet:
   [UniXNU-sm-t970](https://github.com/CakeAL/UniXNU-sm-t970), made for iPadOS, and
   [tab-s7plus-linux](https://github.com/denzi2406/tab-s7plus-linux), made for Linux.
3. **A way to test.** Samsung has no `fastboot boot`, but two projects work around that:
   - On the Galaxy S20, a loader is written to the boot partition once. Kernel and system then go over USB into memory,
     and nothing else is written. The S20 Ultra's desktop was started this way. The
     [loader](https://github.com/plniko1515/ios26-r8q) knows three S20 models, not the SM-T970, which has the same
     interrupt controller and screen addresses.
   - The SM-T970 iPadOS port keeps a boot menu in the boot partition. Each new kernel is a file copied over in the TWRP
     recovery, where the log is read back too.
4. **Memory.** The iPadOS port assumes 8 GB. A 6 GB tablet needs its own memory map. How much the S20 Ultra's run from
   memory takes is not published, and that phone has at least 12 GB. On a Galaxy S20 FE with 6 GB the same loader has
   started an iOS 26 kernel, but no full system yet.

## Other tablets with native macOS

These 13 have a native port. None has this chip. All have newer ones with PAC, so their kernels do not carry over.

| Chip | Tablets |
| --- | --- |
| Snapdragon 8 Gen 1, 8+ Gen 1 | [Galaxy Tab S8](https://github.com/Jakjjeong/UniXNU-gts8wifi), [Xiaomi Pad 6 Pro](https://github.com/verssionhack/UniXNU-liuqin), [Xiaomi Pad 6 Max 14](https://github.com/a414339491-source/xiaomi-pad6max-macos) |
| Snapdragon 8 Gen 2 | [Xiaomi Pad 6S Pro](https://github.com/UniXNU/UniXNU-sheng) |
| Snapdragon 8 Gen 3, 7+ Gen 3 | [OnePlus Pad Pro](https://github.com/breezeczz/UniXNU-caihong), [Lenovo Xiaoxin Pad Pro GT](https://github.com/limingerf/UniXNU-tb710fu), [Xiaomi Pad 7 / POCO Pad X1](https://github.com/TongHuaQWQ/macOS-ForUke) |
| Snapdragon 8 Elite | [OnePlus Pad 2 Pro](https://github.com/yzddmr6/onepluspad-2pro-macos), [OnePlus Pad 3](https://github.com/nadelacruz-00/oneplus-pad3-macos), [OPPO Pad 4 Pro](https://github.com/cescqh-cloud/pad4pro-macos), [Xiaomi Pad 8 Pro](https://github.com/lenzhang/UniXNU-xiaomipad8pro) |
| Snapdragon 8 Gen 5, 8 Elite Gen 5 | [OPPO Pad Mini](https://github.com/GuangYiDing/OPPO-Pad-Mini-macOS-Release), which this repository was forked from, [OnePlus Pad 3 Pro / Pad 4](https://github.com/mzakamin-hub/UniXNU-iceland) |

The Tab S8 shows what a native port on a Samsung tablet is like. Its author reports a working desktop with touch, Wi-Fi,
Bluetooth, speakers and charging. They also report about 4.5 GB of memory for macOS, 10 to 15 slow minutes after each
restart, YouTube stuttering even at 360p, and no Apple Account sign-in. The SM-T970 has an older chip and needs software PAC
on top.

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
