/*
 * Runs every instruction class of nopac_isa.h for real, the way the kernel would meet it: the CPU raises "undefined
 * instruction", the handler rewrites the word in place or emulates it, and the program goes on.
 *
 *   exec_test native SEED COUNT   no handler: the CPU has to execute everything itself
 *   exec_test handler SEED COUNT  with the handler
 *
 * run_tests.sh compares the results of "native" on QEMU's -cpu max, which has the instructions, with "handler" on
 * -cpu cortex-a76, which does not. QEMU's own implementation is the reference, not this code.
 *
 * One exception: QEMU 8.2 takes the offset of ldapur and stlur as unsigned, so a negative one reaches 512 bytes too far.
 * The architecture gives them the offset of ldur and stur, so "native" runs that instruction for negative offsets.
 */
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/mman.h>
#include <ucontext.h>
#include <unistd.h>
#include "nopac_emul.h"

extern void np_run(struct np_regs *r, void *code);
__asm__(
"	.text\n	.global np_run\nnp_run:\n"
"	stp	x29, x30, [sp, #-160]!\n	stp	x19, x20, [sp, #16]\n	stp	d8, d9, [sp, #32]\n	stp	d10, d11, [sp, #48]\n"
"	stp	d12, d13, [sp, #64]\n	stp	d14, d15, [sp, #80]\n	mrs	x9, fpcr\n	str	x9, [sp, #96]\n"
"	mov	x19, x0\n	mov	x20, x1\n	add	x9, x19, #272\n"
"	ld1	{v0.2d-v3.2d}, [x9], #64\n	ld1	{v4.2d-v7.2d}, [x9], #64\n	ld1	{v8.2d-v11.2d}, [x9], #64\n	ld1	{v12.2d-v15.2d}, [x9], #64\n"
"	ld1	{v16.2d-v19.2d}, [x9], #64\n	ld1	{v20.2d-v23.2d}, [x9], #64\n	ld1	{v24.2d-v27.2d}, [x9], #64\n	ld1	{v28.2d-v31.2d}, [x9]\n"
"	ldr	w9, [x19, #264]\n	ldr	w10, [x19, #268]\n	msr	nzcv, x9\n	msr	fpcr, x10\n"
"	ldp	x0, x1, [x19]\n	ldp	x2, x3, [x19, #16]\n	ldp	x4, x5, [x19, #32]\n	ldp	x6, x7, [x19, #48]\n"
"	ldp	x8, x9, [x19, #64]\n	ldp	x10, x11, [x19, #80]\n	ldp	x12, x13, [x19, #96]\n	ldp	x14, x15, [x19, #112]\n"
"	blr	x20\n"
"	stp	x0, x1, [x19]\n	stp	x2, x3, [x19, #16]\n	stp	x4, x5, [x19, #32]\n	stp	x6, x7, [x19, #48]\n"
"	stp	x8, x9, [x19, #64]\n	stp	x10, x11, [x19, #80]\n	stp	x12, x13, [x19, #96]\n	stp	x14, x15, [x19, #112]\n"
"	mrs	x9, nzcv\n	str	w9, [x19, #264]\n	add	x9, x19, #272\n"
"	st1	{v0.2d-v3.2d}, [x9], #64\n	st1	{v4.2d-v7.2d}, [x9], #64\n	st1	{v8.2d-v11.2d}, [x9], #64\n	st1	{v12.2d-v15.2d}, [x9], #64\n"
"	st1	{v16.2d-v19.2d}, [x9], #64\n	st1	{v20.2d-v23.2d}, [x9], #64\n	st1	{v24.2d-v27.2d}, [x9], #64\n	st1	{v28.2d-v31.2d}, [x9]\n"
"	ldr	x9, [sp, #96]\n	msr	fpcr, x9\n"
"	ldp	d14, d15, [sp, #80]\n	ldp	d12, d13, [sp, #64]\n	ldp	d10, d11, [sp, #48]\n	ldp	d8, d9, [sp, #32]\n"
"	ldp	x19, x20, [sp, #16]\n	ldp	x29, x30, [sp], #160\n	ret\n");
_Static_assert(__builtin_offsetof(struct np_regs, pstate) == 264 && __builtin_offsetof(struct np_regs, v) == 272, "np_run layout");

/* What the kernel would do with the word at the faulting pc. */
static unsigned long rewritten, emulated;
static int mem_load(void *c, uint64_t a, unsigned n, uint64_t *v)
{
	(void)c;
	*v = n == 1 ? *(volatile uint8_t *)a : n == 2 ? *(volatile uint16_t *)a : n == 4 ? *(volatile uint32_t *)a : *(volatile uint64_t *)a;
	return 0;
}
static int mem_store(void *c, uint64_t a, unsigned n, uint64_t v)
{
	(void)c;
	if (n == 1) *(volatile uint8_t *)a = (uint8_t)v;
	else if (n == 2) *(volatile uint16_t *)a = (uint16_t)v;
	else if (n == 4) *(volatile uint32_t *)a = (uint32_t)v;
	else *(volatile uint64_t *)a = v;
	return 0;
}
static const struct np_memory memory = { mem_load, mem_store, 0 };

static void on_sigill(int s, siginfo_t *info, void *context)
{
	(void)s; (void)info;
	ucontext_t *u = context;
	uint32_t *pc = (uint32_t *)u->uc_mcontext.pc, w = *pc, r = np_rewrite(w);
	if (r) {
		*pc = r;
		__builtin___clear_cache((char *)pc, (char *)(pc + 1));
		rewritten++;
		return;
	}
	struct fpsimd_context *f = (void *)u->uc_mcontext.__reserved;
	while (f->head.magic != FPSIMD_MAGIC) f = (void *)((char *)f + f->head.size);
	static struct np_regs n;
	memcpy(n.x, u->uc_mcontext.regs, sizeof(n.x));
	n.sp = u->uc_mcontext.sp; n.pc = u->uc_mcontext.pc; n.pstate = (uint32_t)u->uc_mcontext.pstate; n.fpcr = f->fpcr;
	memcpy(n.v, f->vregs, sizeof(n.v));
	if (np_emulate(&n, w, &memory) != NP_DONE) {
		fprintf(stderr, "no answer for %08x (%s) at %p\n", w, np_class_name[np_classify(w)], (void *)pc);
		_exit(3);
	}
	memcpy(u->uc_mcontext.regs, n.x, sizeof(n.x));
	u->uc_mcontext.sp = n.sp; u->uc_mcontext.pc = n.pc; u->uc_mcontext.pstate = n.pstate;
	memcpy(f->vregs, n.v, sizeof(n.v));
	emulated++;
}

static uint64_t state;
static uint64_t rnd(void) { state ^= state << 13; state ^= state >> 7; state ^= state << 17; return state; }
static uint64_t digest;
static void mix(uint64_t v) { digest = (digest ^ v) * 0x100000001b3ULL; digest ^= digest >> 29; }

/* Register contents that reach the corners: special values of all three float sizes, integers near the limits, noise. */
static uint64_t value(void)
{
	static const double d[] = { 0.0, -0.0, 1.0, -1.0, 0.5, -0.5, 1.5, 2.5, 2147483647.0, 2147483648.0, -2147483648.0, -2147483649.0, 4294967296.5,
		9223372036854775808.0, -9223372036854775808.0, 9007199254740993.0, 1e300, -1e300, 4.9e-324, 2147483647.5, -0.99999 };
	uint64_t v = rnd();
	switch (rnd() % 7) {
	case 0: memcpy(&v, &d[rnd() % (sizeof(d) / sizeof(d[0]))], 8); return v;
	case 1: { float f[2]; f[0] = (float)d[rnd() % 21]; f[1] = (float)d[rnd() % 21]; memcpy(&v, f, 8); return v; }
	case 2: { static const uint16_t h[] = { 0, 0x8000, 0x3c00, 0xbc00, 0x7bff, 0x7c00, 0xfc00, 0x7e00, 0x7d01, 1, 0x3ff, 0x400, 0x4248 };
		for (int k = 0; k < 4; k++) { v = v << 16 | h[rnd() % 13]; }
		return v; }
	case 3: { double x = (double)(int64_t)rnd() / (double)(1ULL << (rnd() % 63)); memcpy(&v, &x, 8); return v; }
	case 4: return rnd() & 1 ? 0x7ff0000000000001ULL | (v & 1) << 63 : 0x7f8000017fc00000ULL;
	case 5: return (v & 0x800fffffffffffffULL) | (1023ULL + rnd() % 90) << 52;
	default: return v;
	}
}

/* A random word of class c whose general registers are x0-x15 or xzr, the ones np_run() carries. */
static uint32_t word(enum np_class c)
{
	static const struct { enum np_class c; uint32_t bits, fixed; int gd, gn, gm; } f[] = {
		{ NP_RCPC2, 0x19000000, 0x3f200c00, 1, 1, 0 }, { NP_JSCVT, 0x1e7e0000, 0xfffffc00, 1, 0, 0 },
		{ NP_FCMA, 0x2e00e400, 0xbf20ec00, 0, 0, 0 }, { NP_FCMA, 0x2e00c400, 0xbf20e400, 0, 0, 0 }, { NP_FCMA, 0x2f001000, 0xbf009400, 0, 0, 0 },
		{ NP_FLAGM, 0xd500401f, 0xffffffff, 0, 0, 0 }, { NP_FLAGM, 0xba000400, 0xffe07c10, 0, 1, 0 }, { NP_FLAGM, 0x3a00080d, 0xffffbc1f, 0, 1, 0 },
		{ NP_FLAGM2, 0xd500401f, 0xffffff9f, 0, 0, 0 }, { NP_FRINTTS, 0x1e284000, 0xffbe7c00, 0, 0, 0 }, { NP_FRINTTS, 0x0e21e800, 0x9fbfec00, 0, 0, 0 },
		{ NP_SHA512, 0xce608000, 0xffe0f000, 0, 0, 0 }, { NP_SHA512, 0xcec08000, 0xfffffc00, 0, 0, 0 }, { NP_SHA3, 0xce000000, 0xff000000, 0, 0, 0 },
		{ NP_FHM, 0x0e20cc00, 0x9f20cc00, 0, 0, 0 }, { NP_FHM, 0x0f800000, 0x9fc03400, 0, 0, 0 },
	};
	for (;;) {
		unsigned k = rnd() % (sizeof(f) / sizeof(f[0]));
		uint32_t w = f[k].bits | ((uint32_t)rnd() & ~f[k].fixed), g;
		if (f[k].c != c) continue;
		if (f[k].gd) { g = rnd() & 15; w = (w & ~31U) | (rnd() % 9 ? g : 31); }
		if (f[k].gn) { g = rnd() & 15; w = (w & ~(31U << 5)) | (c != NP_RCPC2 && rnd() % 9 == 0 ? 31 : g) << 5; }
		if (np_classify(w) == c) return w;
	}
}

/*
 * PAC as compilers emit it. A signature is only ever checked or thrown away here, never printed: its value is the one
 * thing that legitimately differs between the two CPUs.
 */
extern uint64_t pac_calls(uint64_t (*f)(uint64_t), uint64_t x), pac_data(uint64_t *table, uint64_t salt), pac_generic(uint64_t a, uint64_t b);
__asm__(
"	.arch armv8.5-a\n	.text\n"
"pac_calls:\n	pacibsp\n	stp	x29, x30, [sp, #-48]!\n	stp	x19, x20, [sp, #16]\n	str	x21, [sp, #32]\n"
"	mov	x19, x0\n	mov	x20, #0x4242\n	mov	x0, x1\n"
"	mov	x21, x19\n	pacia	x21, x20\n	blraa	x21, x20\n"             /* a function pointer with a discriminator */
"	mov	x21, x19\n	pacib	x21, x20\n	blrab	x21, x20\n"
"	mov	x21, x19\n	paciza	x21\n	blraaz	x21\n"
"	mov	x21, x19\n	pacizb	x21\n	blrabz	x21\n"
"	mov	x21, x19\n	pacia	x21, x20\n	autia	x21, x20\n	mov	x17, x21\n	xpaci	x17\n	cmp	x17, x21\n	b.eq	1f\n	brk	#0xc471\n"
"1:	bl	2f\n	b	3f\n"
"2:	mov	x16, x19\n	pacia	x16, x20\n	braa	x16, x20\n"           /* tail call: returns behind the bl */
"3:	adr	x16, 4f\n	paciza	x16\n	braaz	x16\n	brk	#1\n"
"4:	ldr	x21, [sp, #32]\n	ldp	x19, x20, [sp, #16]\n	ldp	x29, x30, [sp], #48\n	retab\n"
"pac_data:\n	paciasp\n	mov	x9, x0\n"
"	pacda	x9, x1\n	autda	x9, x1\n	ldr	x2, [x9]\n"
"	mov	x9, x0\n	pacdza	x9\n	ldraa	x3, [x9]\n	ldraa	x4, [x9, #4088]\n	ldraa	x5, [x9, #-8]\n	ldraa	x6, [x9, #-4096]\n"
"	ldraa	x7, [x9, #16]!\n	ldr	x8, [x9]\n	eor	x7, x7, x8, lsl #1\n"
"	mov	x9, x0\n	pacdzb	x9\n	ldrab	x8, [x9, #-2048]!\n	ldr	x10, [x9, #8]\n"
"	mov	x9, x0\n	pacdza	x9\n	ldraa	x9, [x9, #24]\n"
"	mov	x11, x0\n	pacdb	x11, x1\n	xpacd	x11\n	sub	x11, x11, x0\n"
"	eor	x0, x2, x3, ror #7\n	eor	x0, x0, x4, ror #13\n	eor	x0, x0, x5, ror #19\n	eor	x0, x0, x6, ror #23\n	eor	x0, x0, x7, ror #29\n"
"	eor	x0, x0, x8, ror #31\n	eor	x0, x0, x10, ror #37\n	eor	x0, x0, x9, ror #41\n	add	x0, x0, x11\n	retaa\n"
"pac_generic:\n	pacga	x2, x0, x1\n	pacga	x3, x0, x1\n	cmp	x2, x3\n	cset	x0, eq\n	sb\n	ret\n"
"	.arch armv8.2-a+fp16\n");

static uint64_t leaf(uint64_t x) { return x * 3 + 1; }

int main(int argc, char **argv)
{
	if (argc < 4) return 2;
	const int handler = strcmp(argv[1], "handler") == 0;
	const unsigned long count = strtoul(argv[3], 0, 0);
	state = strtoull(argv[2], 0, 0) * 0x9e3779b97f4a7c15ULL + 1;
	setvbuf(stdout, 0, _IOLBF, 0);

	uintptr_t text = (uintptr_t)pac_calls & ~0xffffUL;
	mprotect((void *)text, 0x20000, PROT_READ | PROT_WRITE | PROT_EXEC);
	uint32_t *code = mmap(0, 65536, PROT_READ | PROT_WRITE | PROT_EXEC, MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);
	if (handler) {
		static char stack[262144];
		stack_t alternate = { .ss_sp = stack, .ss_size = sizeof(stack) };
		struct sigaction a = { .sa_sigaction = on_sigill, .sa_flags = SA_SIGINFO | SA_ONSTACK };
		sigaltstack(&alternate, 0);
		sigaction(SIGILL, &a, 0);
	}

	static uint64_t table[1536];
	for (unsigned k = 0; k < 1536; k++) table[k] = rnd();
	digest = 0;
	for (unsigned k = 0; k < 100; k++) {
		mix(pac_calls(leaf, k));
		mix(pac_data(table + 512, k));
		mix(pac_generic(k, digest));
	}
	printf("pac %016llx\n", (unsigned long long)digest);

	static uint8_t data[4096] __attribute__((aligned(16)));
	static const enum np_class classes[] = { NP_RCPC2, NP_JSCVT, NP_FCMA, NP_FLAGM, NP_FLAGM2, NP_FRINTTS, NP_SHA512, NP_SHA3, NP_FHM };
	for (unsigned k = 0; k < sizeof(classes) / sizeof(classes[0]); k++) {
		const enum np_class c = classes[k];
		digest = 0;
		for (unsigned long n = 0; n < count; n++) {
			struct np_regs r;
			const uint32_t w = word(c);
			memset(&r, 0, sizeof(r));
			for (unsigned x = 0; x < 16; x++) r.x[x] = value();
			for (unsigned v = 0; v < 32; v++) { r.v[v].d[0] = value(); r.v[v].d[1] = value(); }
			r.pstate = (uint32_t)rnd() & 0xf0000000U;
			r.fpcr = (uint32_t)rnd() & 0x03c80000U;         /* DN FZ RMode FZ16 */
			if (c == NP_JSCVT) r.fpcr &= ~(1U << 24);       /* see np_fjcvtzs() */
			uint64_t base = 0;
			const unsigned rn = (w >> 5) & 31, rt = w & 31;
			if (c == NP_RCPC2) {
				for (unsigned b = 0; b < sizeof(data); b += 8) { uint64_t v = rnd(); memcpy(data + b, &v, 8); }
				const int32_t raw = (w >> 12) & 0x1ff, offset = raw & 0x100 ? raw - 0x200 : raw;
				base = (uint64_t)data + 2048 + (rnd() % 64) * 8 - (uint64_t)(int64_t)offset;
				r.x[rn] = base;
			}
			/* 256 slots, each used once before the page is written again, so no slot depends on an earlier rewrite. */
			uint32_t *slot = code + (n % 256) * 2;
			slot[0] = !handler && c == NP_RCPC2 && (w & 0x100000U) ? (w & ~0x3f000000U) | 0x38000000U : w;
			slot[1] = 0xd65f03c0U;
			__builtin___clear_cache((char *)slot, (char *)(slot + 2));
			np_run(&r, slot);
			if (base && rn != rt) { mix(r.x[rn] - base); r.x[rn] = 0; }        /* addresses differ between runs */
			if (base && rn == rt && ((w >> 22) & 3) == 0) { mix(r.x[rn] - base); r.x[rn] = 0; memset(data, 0, sizeof(data)); }
			uint64_t before = digest;
			mix(w);
			for (unsigned x = 0; x < 16; x++) mix(r.x[x]);
			mix(r.pstate);
			for (unsigned v = 0; v < 32; v++) { mix(r.v[v].d[0]); mix(r.v[v].d[1]); }
			if (c == NP_RCPC2) for (unsigned b = 0; b < sizeof(data); b += 8) { uint64_t v; memcpy(&v, data + b, 8); mix(v); }
			if (argc > 4 && (unsigned)atoi(argv[4]) == c)
				printf("  %lu %08x %016llx d %016llx %016llx nzcv %x %016llx\n", n, w, (unsigned long long)before,
				    (unsigned long long)r.v[w & 31].d[1], (unsigned long long)r.v[w & 31].d[0], r.pstate >> 28, (unsigned long long)(rt < 16 ? r.x[rt] : 0));
		}
		printf("%s %016llx\n", np_class_name[c], (unsigned long long)digest);
	}

	/* The stack pointer as a base, which np_run() cannot carry: by hand, expected values written out. */
	uint64_t frame[4] = { 0x1111, 0x8000000000000222ULL, 0x3333, 0x4444 };
	struct np_regs r = { .sp = (uint64_t)&frame[2], .pc = 0x1000 };
	int ok = np_emulate(&r, 0xd95f83e1U, &memory) == NP_DONE && r.x[1] == 0x8000000000000222ULL && r.pc == 0x1004;      /* ldapur x1, [sp, #-8] */
	ok &= np_emulate(&r, 0xd90083e1U, &memory) == NP_DONE && frame[3] == 0x8000000000000222ULL;                         /* stlur x1, [sp, #8] */
	printf("sp-base %s\n", ok ? "ok" : "WRONG");
	fprintf(stderr, "%s: %lu rewritten, %lu emulated\n", argv[1], rewritten, emulated);
	return !ok;
}
