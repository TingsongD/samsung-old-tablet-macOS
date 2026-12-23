#!/bin/sh
# Checks nopac_isa.h and nopac_emul.h on a Linux host. Needs LLVM 20, aarch64-linux-gnu-gcc and qemu-user 8.2 or later
# (Ubuntu 24.04: llvm-20 clang-20 gcc-aarch64-linux-gnu qemu-user). About a minute; nothing is written outside a temporary folder.
set -eu
cd "$(dirname "$0")"
out=$(mktemp -d)
trap 'rm -rf "$out"' EXIT
llvm=$(llvm-config-20 --libdir)

clang-20 -O2 -Wall -Wextra -Werror llvm_check.c -o "$out/llvm_check" -L"$llvm" -lLLVM-20 -Wl,-rpath,"$llvm"
aarch64-linux-gnu-gcc -O2 -static -Wall -Wextra -Werror -march=armv8.2-a+fp16 exec_test.c -o "$out/exec_test"

for seed in 1 2 3; do "$out/llvm_check" "${WORDS:-5}" $seed > "$out/llvm.$seed" & done
for seed in 1 2; do
	qemu-aarch64 -cpu max "$out/exec_test" native $seed "${COUNT:-8000}" > "$out/native.$seed" 2> /dev/null &
	qemu-aarch64 -cpu cortex-a76 "$out/exec_test" handler $seed "${COUNT:-8000}" > "$out/handler.$seed" 2> "$out/log.$seed" &
done
wait

failed=0
echo "1. Encodings against LLVM's apple-m1, cortex-a77 and cortex-a55"
for seed in 1 2 3; do
	tail -n 1 "$out/llvm.$seed"
	case $(tail -n 1 "$out/llvm.$seed") in *", 0 mismatches") ;; *) grep -E 'MISMATCH|BAD' "$out/llvm.$seed" | head -n 5; failed=1 ;; esac
done
echo "2. Cortex-A76 without the handler has to stop at the first PAC instruction"
code=0; (qemu-aarch64 -cpu cortex-a76 "$out/exec_test" native 1 1) > /dev/null 2>&1 || code=$?
if [ "$code" = 132 ]; then echo "illegal instruction, as expected"; else echo "UNEXPECTED exit $code"; failed=1; fi
echo "3. Cortex-A76 with the handler against a CPU that has the instructions"
for seed in 1 2; do
	cat "$out/log.$seed"
	if [ "$(wc -l < "$out/native.$seed")" = 11 ] && cmp -s "$out/native.$seed" "$out/handler.$seed"; then
		echo "seed $seed: all 11 results identical"
	else
		echo "seed $seed: DIFFERENT"; diff "$out/native.$seed" "$out/handler.$seed" || true; failed=1
	fi
done
exit $failed
