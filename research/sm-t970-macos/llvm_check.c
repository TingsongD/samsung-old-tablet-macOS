/*
 * Compares np_classify() with LLVM: a word has to be classified as missing exactly when LLVM's apple-m1 decoder accepts it
 * and its cortex-a77 or cortex-a55 decoder refuses it or only knows it by number (sb, cfinv, dit and the like sit in the
 * system instruction space, where LLVM prints S3_3_C4_C2_5 for a register the CPU lacks). Every rewrite has to decode
 * on both Cortex CPUs.
 *   cc -O2 llvm_check.c -lLLVM-20 -o llvm_check && ./llvm_check [MILLION_WORDS] [SEED]
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "nopac_isa.h"

typedef void *Ctx;
extern Ctx LLVMCreateDisasmCPUFeatures(const char *, const char *, const char *, void *, int, void *, void *);
extern size_t LLVMDisasmInstruction(Ctx, uint8_t *, uint64_t, uint64_t, char *, size_t);
extern void LLVMInitializeAArch64TargetInfo(void), LLVMInitializeAArch64TargetMC(void), LLVMInitializeAArch64Disassembler(void);

static Ctx m1, a77, a55;
static char text[256], other[256];
static int decode(Ctx c, uint32_t w, char *out) { out[0] = 0; return LLVMDisasmInstruction(c, (uint8_t *)&w, 4, 0, out, 256) == 4; }
static int dec(Ctx c, uint32_t w) { return decode(c, w, other); }
/* The Cortex CPU decodes the word to the instruction the M1 decodes it to (text). */
static int same(Ctx c, uint32_t w) { return decode(c, w, other) && strcmp(text, other) == 0; }
static uint64_t state;
static uint32_t rnd(void) { state ^= state << 13; state ^= state >> 7; state ^= state << 17; return (uint32_t)(state >> 16); }

/*
 * Nothing to compare: Apple's AMX, which LLVM does not know; ldraa/ldrab with writeback into their own base, which is
 * CONSTRAINED UNPREDICTABLE and refused by LLVM; cntvctss_el0, which M1 hardware reports (FEAT_ECV) and LLVM's apple-m1
 * leaves out; hints, which are NOPs where they mean nothing; and system registers EL0 does not use: op1 other than 3, and
 * the activity monitors (CRn 13, CRm 2 to 15).
 */
static int outside_llvm(uint32_t w, enum np_class c)
{
	return c == NP_AMX || c == NP_CNTSS || (c == NP_NATIVE && (w & 0xfffff01f) == 0xd503201f) || (c == NP_LDRA && (w & 0x800) && ((w >> 5) & 31) == (w & 31)) ||
	    (c == NP_NATIVE && (w & 0xffc00000) == 0xd5000000 && (((w >> 16) & 7) != 3 || (((w >> 12) & 15) == 13 && ((w >> 8) & 15) > 1)));
}

static uint64_t seen[NP_CLASSES], wrong, checked;
static void check(uint32_t w)
{
	enum np_class c = np_classify(w);
	checked++;
	seen[c]++;
	if (outside_llvm(w, c)) return;
	int missing = decode(m1, w, text) && !(same(a77, w) && same(a55, w));
	if (missing != (c != NP_NATIVE)) {
		if (wrong++ < 25) { decode(m1, w, text); same(a77, w); printf("MISMATCH %08x table=%s llvm-m1=%s llvm-a77=%s missing=%d\n", w, np_class_name[c], text, other, missing); }
	}
	uint32_t r = np_rewrite(w);
	if (r && !(dec(a77, r) && dec(a55, r))) { if (wrong++ < 25) printf("BAD REWRITE %08x -> %08x\n", w, r); }
}

int main(int argc, char **argv)
{
	uint64_t n = (argc > 1 ? strtoull(argv[1], 0, 0) : 10) * 1000000;
	state = argc > 2 ? strtoull(argv[2], 0, 0) * 0x9e3779b97f4a7c15ULL + 1 : 88172645463325252ULL;
	LLVMInitializeAArch64TargetInfo(); LLVMInitializeAArch64TargetMC(); LLVMInitializeAArch64Disassembler();
	m1 = LLVMCreateDisasmCPUFeatures("aarch64-apple-macosx", "apple-m1", "", 0, 0, 0, 0);
	a77 = LLVMCreateDisasmCPUFeatures("aarch64-apple-macosx", "cortex-a77", "", 0, 0, 0, 0);
	a55 = LLVMCreateDisasmCPUFeatures("aarch64-apple-macosx", "cortex-a55", "", 0, 0, 0, 0);
	if (!m1 || !a77 || !a55) return 2;
	/* Uniform words, then words near each family (its fixed bits, everything else random, plus one flipped bit). */
	static const uint32_t family[][2] = {
		{0xd65f0bff, 0xffffffff}, {0xd69f0bff, 0xffffffff}, {0xd71f0800, 0xfffff800}, {0xd61f0800, 0xfffff800}, {0xd73f0800, 0xfffff800},
		{0xd63f0800, 0xfffff800}, {0xd50330ff, 0xfffff0ff}, {0xd500401f, 0xfffff01f}, {0xdac10000, 0xffff0000}, {0x9ac03000, 0xffe0f000},
		{0xba000400, 0xffe07c00}, {0x3a000800, 0xffe03c00}, {0xf8200400, 0xff200400}, {0x19000000, 0x3f200c00}, {0x1e7e0000, 0xffff0000},
		{0x1e284000, 0xff3c7c00}, {0x0e21e800, 0x9f3eec00}, {0x2e00c400, 0x9f20c400}, {0x2f001000, 0x9f009400}, {0x0e20cc00, 0x9f20cc00},
		{0x0f000000, 0x9f003400}, {0xce000000, 0xff000000}, {0xd5000000, 0xffc00000},
		{0xd5034000, 0xfffff000}, {0xd51b4200, 0xffdfff00}, {0xd53be000, 0xffffff00}, {0xd50b7000, 0xfffff000},
	};
	const unsigned families = sizeof(family) / sizeof(family[0]);
	for (uint64_t k = 0; k < n; k++) check(rnd());
	for (uint64_t k = 0; k < n; k++) {
		const uint32_t *f = family[k % families];
		uint32_t w = f[0] | (rnd() & ~f[1]);
		if ((rnd() & 7) == 0) w ^= 1U << (rnd() & 31);
		check(w);
	}
	for (int c = 1; c < NP_CLASSES; c++) printf("%-16s %llu\n", np_class_name[c], (unsigned long long)seen[c]);
	printf("%llu words, %llu mismatches\n", (unsigned long long)checked, (unsigned long long)wrong);
	return wrong != 0;
}
