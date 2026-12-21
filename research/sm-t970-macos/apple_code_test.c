/*
 * Loads a macOS dyld shared cache at its own address in a Linux process and calls pure functions of Apple's libraries,
 * without a macOS kernel. apple_code_test.py builds the symbol list, runs this under qemu-aarch64 -cpu cortex-a76 and
 * compares the answers with ones that do not come from Apple's code or from this repository.
 *
 *   apple_code_test CACHE_FILES SYMBOLS SYSTEM_CODE none|handler TEXT PACKED PACKED_ZLIB_SIZE
 *
 * "none" lets an undefined instruction kill the process. "handler" does what the kernel would: rewrite or emulate it.
 */
#include <fcntl.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/mman.h>
#include <sys/wait.h>
#include <ucontext.h>
#include <unistd.h>
#include "nopac_emul.h"

static unsigned long rewritten, emulated, by_class[NP_CLASSES];
static int mem_load(void *c, uint64_t a, unsigned n, uint64_t *v) { (void)c; *v = 0; memcpy(v, (void *)a, n); return 0; }
static int mem_store(void *c, uint64_t a, unsigned n, uint64_t v) { (void)c; memcpy((void *)a, &v, n); return 0; }
static const struct np_memory memory = { mem_load, mem_store, 0 };

#define NO_KERNEL 0x00006d61U   /* udf: stands in for a function that needs the macOS kernel */

static void on_sigill(int s, siginfo_t *info, void *context)
{
	ucontext_t *u = context;
	uint32_t *pc = (uint32_t *)u->uc_mcontext.pc, w = *pc, r = np_rewrite(w);
	(void)s; (void)info;
	if (w == NO_KERNEL) {
		/* mach_vm_map(task, address, size, mask, ...): the one service of the macOS kernel these functions ask for. */
		const uint64_t size = (u->uc_mcontext.regs[2] + 0x3fff) & ~0x3fffULL;
		void *memory_at = mmap(0, size, PROT_READ | PROT_WRITE, MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);
		memcpy((void *)u->uc_mcontext.regs[1], &memory_at, 8);
		u->uc_mcontext.regs[0] = memory_at == MAP_FAILED ? 3 : 0;
		u->uc_mcontext.pc = u->uc_mcontext.regs[30];
		return;
	}
	by_class[np_classify(w)]++;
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
		dprintf(1, "no answer for %08x at %p\n", w, (void *)pc);
		_exit(3);
	}
	memcpy(u->uc_mcontext.regs, n.x, sizeof(n.x));
	u->uc_mcontext.sp = n.sp; u->uc_mcontext.pc = n.pc; u->uc_mcontext.pstate = n.pstate;
	memcpy(f->vregs, n.v, sizeof(n.v));
	emulated++;
}

static void on_fault(int s, siginfo_t *info, void *context)
{
	const ucontext_t *u = context;
	dprintf(1, "#fault signal %d address %p pc %llx lr %llx\n", s, info->si_addr, (unsigned long long)u->uc_mcontext.pc,
	    (unsigned long long)u->uc_mcontext.regs[30]);
	signal(s, SIG_DFL);
}

static uint64_t rd64(const void *p) { uint64_t v; memcpy(&v, p, 8); return v; }
static uint32_t rd32(const void *p) { uint32_t v; memcpy(&v, p, 4); return v; }

/* Maps one cache file and, as dyld would, turns its packed pointers into plain ones (slide info version 5, slide 0). */
static void map_file(const char *path)
{
	static uint8_t head[0x4000];
	int fd = open(path, O_RDONLY);
	if (fd < 0 || pread(fd, head, sizeof(head), 0) != sizeof(head)) { perror(path); exit(2); }
	uint32_t table = rd32(head + 0x138), count = rd32(head + 0x13c);
	for (uint32_t k = 0; k < count; k++) {
		const uint8_t *m = head + table + 56 * k;
		uint64_t address = rd64(m), size = rd64(m + 8), offset = rd64(m + 16), slide = rd64(m + 24), slide_size = rd64(m + 32);
		if (mmap((void *)address, size, PROT_READ | PROT_WRITE | PROT_EXEC, MAP_PRIVATE | MAP_FIXED | MAP_NORESERVE, fd, (off_t)offset) == MAP_FAILED) {
			perror("mmap"); exit(2);
		}
		if (!slide_size) continue;
		uint8_t *info = malloc(slide_size);
		if (pread(fd, info, slide_size, (off_t)slide) != (ssize_t)slide_size || rd32(info) != 5) { fprintf(stderr, "slide info\n"); exit(2); }
		uint32_t page_size = rd32(info + 4), pages = rd32(info + 8);
		uint64_t base = rd64(info + 16);
		for (uint32_t p = 0; p < pages; p++) {
			uint16_t start;
			memcpy(&start, info + 24 + 2 * p, 2);
			if (start == 0xffff) continue;
			uint8_t *at = (uint8_t *)address + (uint64_t)p * page_size + start;
			for (;;) {
				uint64_t raw = rd64(at), value = base + (raw & 0x3ffffffffULL), next = raw >> 52 & 0x7ff;
				if (!(raw >> 63)) value |= (raw >> 34 & 0xff) << 56;    /* a plain pointer can carry a tag byte */
				memcpy(at, &value, 8);
				if (!next) break;
				at += next * 8;
			}
		}
		free(info);
	}
	close(fd);
}

static struct { char name[96]; uint64_t address; } symbols[256];
static unsigned symbol_count;
static void *sym(const char *name)
{
	for (unsigned k = 0; k < symbol_count; k++) if (!strcmp(symbols[k].name, name)) return (void *)symbols[k].address;
	fprintf(stderr, "no symbol %s\n", name);
	exit(2);
}

static void hex(const char *name, const uint8_t *p, unsigned n)
{
	printf("%s ", name);
	for (unsigned k = 0; k < n; k++) printf("%02x", p[k]);
	putchar('\n');
}
static int by_value(const void *a, const void *b) { int32_t x = *(const int32_t *)a, y = *(const int32_t *)b; return (x > y) - (x < y); }

/* Each test runs in its own process: one crash does not hide the others. */
static void run(const char *name, void (*test)(void))
{
	fflush(stdout);
	pid_t pid = fork();
	if (pid == 0) {
		test();
		printf("#%s rewritten %lu emulated %lu:", name, rewritten, emulated);
		for (int c = 1; c < NP_CLASSES; c++) if (by_class[c]) printf(" %s=%lu", np_class_name[c], by_class[c]);
		putchar('\n');
		fflush(stdout);
		_exit(0);
	}
	int status;
	waitpid(pid, &status, 0);
	if (WIFSIGNALED(status)) printf("%s KILLED by signal %d\n", name, WTERMSIG(status));
	else if (WEXITSTATUS(status)) printf("%s EXIT %d\n", name, WEXITSTATUS(status));
}

static uint8_t text[100000];
static void t_string(void)
{
	size_t (*len)(const char *) = sym("__platform_strlen");
	int (*cmp)(const void *, const void *, size_t) = sym("__platform_memcmp");
	void *(*move)(void *, const void *, size_t) = sym("__platform_memmove");
	static char a[70000], b[70000];
	memset(a, 'x', 65537);
	move(b, a, 65538);
	b[65000] = 'y';
	printf("string %zu %d %d\n", len(a + 3), cmp(a, b, 65000), cmp(a, b, 65537) < 0);
}
static void t_qsort(void)
{
	void (*sort)(void *, size_t, size_t, int (*)(const void *, const void *)) = sym("_qsort");
	static int32_t v[5000];
	uint32_t x = 1;
	for (int k = 0; k < 5000; k++) { x = x * 1103515245 + 12345; v[k] = (int32_t)x; }
	sort(v, 5000, 4, by_value);
	hex("qsort", (uint8_t *)v, sizeof(v));
}
static void t_sha256(void) { uint8_t d[32]; ((void *(*)(const void *, uint32_t, uint8_t *))sym("_CC_SHA256"))(text, sizeof(text), d); hex("sha256", d, 32); }
static void t_sha512(void) { uint8_t d[64]; ((void *(*)(const void *, uint32_t, uint8_t *))sym("_CC_SHA512"))(text, sizeof(text), d); hex("sha512", d, 64); }
static void t_crc(void)
{
	printf("zlib %lx %lx\n", ((unsigned long (*)(unsigned long, const void *, unsigned))sym("_crc32"))(0, text, sizeof(text)),
	    ((unsigned long (*)(unsigned long, const void *, unsigned))sym("_adler32"))(1, text, sizeof(text)));
}
static void t_math(void)
{
	static const char *const names[] = { "_sin", "_cos", "_exp", "_log", "_tgamma", "_cbrt" };
	for (int f = 0; f < 6; f++) {
		double (*g)(double) = sym(names[f]);
		for (int k = 1; k <= 5; k++) printf("math %s %a %a\n", names[f] + 1, k * 1.37, g(k * 1.37));
	}
}
static void t_vsin(void)
{
	void (*vvsin)(double *, const double *, const int *) = sym("_vvsin"), (*vvexp)(double *, const double *, const int *) = sym("_vvexp");
	void (*vvsinf)(float *, const float *, const int *) = sym("_vvsinf");
	double x[37], y[37], z[37];
	float xf[37], yf[37];
	const int n = 37;
	for (int k = 0; k < n; k++) { x[k] = k * 0.731 - 9; xf[k] = (float)x[k]; }
	vvsin(y, x, &n);
	vvexp(z, x, &n);
	vvsinf(yf, xf, &n);
	for (int k = 0; k < n; k++) printf("vforce %a %a %a %a %a\n", x[k], y[k], z[k], (double)xf[k], (double)yf[k]);
}
static void t_blas(void)
{
	double a[2 * 33], b[2 * 33], c[2];
	for (int k = 0; k < 66; k++) { a[k] = (k * 7 % 23) - 11; b[k] = (k * 5 % 19) - 9; }
	((void (*)(int, const void *, int, const void *, int, void *))sym("_cblas_zdotu_sub"))(33, a, 1, b, 1, c);
	printf("zdotu %g %g\n", c[0], c[1]);
}
static void t_unicode(void)
{
	int32_t (*upper)(int32_t) = sym("_u_toupper");
	printf("icu %x %x %x\n", upper('a'), upper(0x3b1), upper(0x10437));
}
static uint8_t packed[200000];
static size_t packed_size[2];
static void t_unpack(void)
{
	size_t (*need)(int) = sym("_compression_decode_scratch_buffer_size");
	size_t (*decode)(uint8_t *, size_t, const uint8_t *, size_t, void *, int) = sym("_compression_decode_buffer");
	static uint8_t out[sizeof(text) + 64], scratch[1 << 20];
	const uint8_t *in = packed;
	for (int k = 0; k < 2; k++) {
		const int algorithm = k ? 0x801 : 0x205;        /* LZFSE : ZLIB */
		if (need(algorithm) > sizeof(scratch)) { puts("scratch"); return; }
		size_t n = decode(out, sizeof(out), in, packed_size[k], scratch, algorithm);
		printf("unpack %s %zu %s\n", k ? "lzfse" : "zlib", n, n == sizeof(text) && !memcmp(out, text, n) ? "same" : "DIFFERENT");
		in += packed_size[k];
	}
}

int main(int argc, char **argv)
{
	char line[2048];
	if (argc < 8) return 2;
	FILE *f = fopen(argv[1], "r");
	while (f && fgets(line, sizeof(line), f)) { line[strcspn(line, "\n")] = 0; map_file(line); }
	if (f) fclose(f);
	f = fopen(argv[2], "r");
	while (f && symbol_count < 256 && fscanf(f, "%95s %lx", symbols[symbol_count].name, &symbols[symbol_count].address) == 2) symbol_count++;
	if (f) fclose(f);
	int fd = open(argv[5], O_RDONLY);
	if (read(fd, text, sizeof(text)) != sizeof(text)) return 2;
	fd = open(argv[6], O_RDONLY);
	packed_size[0] = strtoul(argv[7], 0, 0);
	packed_size[1] = (size_t)read(fd, packed, sizeof(packed)) - packed_size[0];

	/* The page XNU shares with every process, filled in as UniXNU would on this CPU: only what a Cortex-A77 has. */
	uint8_t *page = mmap((void *)0xfffffc000UL, 0x4000, PROT_READ | PROT_WRITE, MAP_PRIVATE | MAP_ANONYMOUS | MAP_FIXED, -1, 0);
	if (page == MAP_FAILED) return 2;
	const uint64_t capabilities = 0x3f08 | 0x07000000 | 0x0001040000000000 | 0x0000080000000000 | 0x0010000000000000;
	memcpy(page, "commpage 64-bit", 15);
	memcpy(page + 0x10, &capabilities, 8);
	memcpy(page + 0x20, &(uint32_t){ (uint32_t)capabilities }, 4);
	page[0x22] = page[0x34] = page[0x35] = page[0x36] = 8;
	page[0x26] = 64;

	/*
	 * Thread-specific data. Apple's code finds it through TPIDRRO_EL0, which only a kernel can set, so in the system
	 * libraries that instruction becomes a move of this area's fixed address. Slot 0 is the thread itself, 1 where errno is, 3 the
	 * thread port (the owner value of a lock); just below are the limits of the stack.
	 */
	const uint64_t area = (uint64_t)mmap((void *)0x6fff8000, 0x10000, PROT_READ | PROT_WRITE, MAP_PRIVATE | MAP_ANONYMOUS | MAP_FIXED, -1, 0);
	if (area != 0x6fff8000) return 2;
	uint64_t *thread = (uint64_t *)area + 0x1000;           /* 0x70000000 */
	thread[0] = (uint64_t)thread - 0xe0;
	static int32_t error_number;
	thread[1] = (uint64_t)&error_number;
	thread[3] = 0x103;
	*(uint64_t *)(area + 0x8000 - 48) = 1ULL << 62;
	*(uint64_t *)(area + 0x8000 - 40) = 0;
	unsigned long start, end;
	f = fopen(argv[3], "r");
	while (f && fscanf(f, "%lx %lx", &start, &end) == 2) {
		for (uint32_t *w = (uint32_t *)start; w < (uint32_t *)end; w++) {
			if ((*w & ~31U) == 0xd53bd060U) *w = 0xd2ae0000U | (*w & 31U);          /* mrs xN, tpidrro_el0 -> mov xN, #0x70000000 */
		}
	}
	if (f) fclose(f);

	if (!strcmp(argv[4], "handler")) {
		static char stack[262144];
		stack_t alternate = { .ss_sp = stack, .ss_size = sizeof(stack) };
		struct sigaction a = { .sa_sigaction = on_sigill, .sa_flags = SA_SIGINFO | SA_ONSTACK };
		sigaltstack(&alternate, 0);
		sigaction(SIGILL, &a, 0);
		a.sa_sigaction = on_fault;
		sigaction(SIGSEGV, &a, 0);
		sigaction(SIGBUS, &a, 0);
		sigaction(SIGTRAP, &a, 0);
		memcpy(sym("_mach_vm_map"), &(uint32_t){ NO_KERNEL }, 4);
		*(uint64_t *)sym("_vm_page_size") = 0x4000;     /* libsystem_kernel's initializer would set these */
		*(uint64_t *)sym("_vm_page_mask") = 0x3fff;
		*(int32_t *)sym("_vm_page_shift") = 14;
	}
	run("string", t_string); run("qsort", t_qsort); run("sha256", t_sha256); run("sha512", t_sha512); run("zlib", t_crc);
	run("math", t_math); run("vforce", t_vsin); run("zdotu", t_blas); run("icu", t_unicode); run("unpack", t_unpack);
	return 0;
}
