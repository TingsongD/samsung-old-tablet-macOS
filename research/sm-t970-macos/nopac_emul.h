/*
 * Emulation of the instructions np_rewrite() has no one-for-one ARMv8.2 replacement for (see nopac_isa.h).
 *
 * np_emulate() works on a plain register file, so a kernel trap handler can point it at the saved user state and the
 * host test at a signal frame. It only uses ARMv8.2-A itself. The floating point cases run NEON equivalents under the
 * user's FPCR: the caller must own the FP registers (XNU has already saved the user's when a trap from EL0 arrives).
 * FPSR's cumulative flags are not updated.
 */
#ifndef NOPAC_EMUL_H
#define NOPAC_EMUL_H

#include <arm_neon.h>
#include "nopac_isa.h"

typedef union {
	uint64_t d[2];
	uint32_t s[4];
	uint16_t h[8];
	uint8_t b[16];
} np_vreg;

struct np_regs {
	uint64_t x[31];
	uint64_t sp;
	uint64_t pc;
	uint32_t pstate;        /* NZCV in bits 31:28 */
	uint32_t fpcr;
	np_vreg v[32];
};

/* User memory: size is 1, 2, 4 or 8. Each access is one single-copy atomic access. Nonzero means it faulted. */
struct np_memory {
	int (*load)(void *context, uint64_t address, unsigned size, uint64_t *value);
	int (*store)(void *context, uint64_t address, unsigned size, uint64_t value);
	void *context;
};

enum np_result { NP_DONE, NP_FAULT, NP_UNKNOWN };

#define NP_N 0x80000000U
#define NP_Z 0x40000000U
#define NP_C 0x20000000U
#define NP_V 0x10000000U

static inline uint64_t np_ror(uint64_t x, unsigned n) { return n ? x >> n | x << (64 - n) : x; }
static inline uint64_t np_x(const struct np_regs *r, unsigned n) { return n == 31 ? 0 : r->x[n]; }
static inline uint64_t np_xsp(const struct np_regs *r, unsigned n) { return n == 31 ? r->sp : r->x[n]; }
static inline void np_setx(struct np_regs *r, unsigned n, uint64_t value) { if (n != 31) { r->x[n] = value; } }

/*
 * ECMAScript ToInt32 of a double. Z says the double was exactly that integer; -0 is not, and neither is a denormal, also
 * under FPCR.FZ (where QEMU says it is): "not exact" only sends the caller down its slow path.
 */
static inline uint32_t
np_fjcvtzs(uint64_t bits, uint32_t *flags)
{
	const uint64_t mantissa = (bits & 0xfffffffffffffULL) | 1ULL << 52;
	const int exponent = (int)(bits >> 52 & 0x7ff) - 1075;
	uint64_t integer = 0;
	int exact = 0;

	if ((bits << 1) == 0) {
		exact = (bits >> 63) == 0;
	} else if (exponent >= 0) {
		integer = exponent < 32 ? mantissa << exponent : 0;     /* only the low 32 bits count; NaN and infinity give 0 */
	} else if (exponent > -53) {
		integer = mantissa >> -exponent;
		exact = (integer << -exponent) == mantissa && integer <= 0x7fffffffULL + (bits >> 63);
	}
	*flags = exact ? NP_Z : 0;
	return (uint32_t)(bits >> 63 ? 0 - integer : integer);
}

static inline void
np_flagm(struct np_regs *r, uint32_t i)
{
	const uint32_t f = r->pstate;
	const int c = (f & NP_C) != 0, z = (f & NP_Z) != 0, v = (f & NP_V) != 0;
	uint32_t out;

	if (i == 0xd500401fU) {                                         /* cfinv */
		out = f ^ NP_C;
	} else if (i == 0xd500403fU) {                                  /* xaflag */
		out = (f & 0x0fffffffU) | (!c && !z ? NP_N : 0) | (z && c ? NP_Z : 0) | (c || z ? NP_C : 0) | (!c && z ? NP_V : 0);
	} else if (i == 0xd500405fU) {                                  /* axflag */
		out = (f & 0x0fffffffU) | (z || v ? NP_Z : 0) | (c && !v ? NP_C : 0);
	} else if ((i & 0xffe07c10U) == 0xba000400U) {                  /* rmif xn, #shift, #mask */
		const uint32_t mask = (i & 15U) << 28;
		const uint32_t bits = (uint32_t)(np_ror(np_x(r, (i >> 5) & 31U), (i >> 15) & 63U) & 15U) << 28;
		out = (f & ~mask) | (bits & mask);
	} else {                                                        /* setf8 setf16 */
		const unsigned top = i & 0x4000U ? 15 : 7;
		const uint64_t x = np_x(r, (i >> 5) & 31U);
		out = (f & ~(NP_N | NP_Z | NP_V)) | (x >> top & 1U ? NP_N : 0) |
		    ((x & ((2ULL << top) - 1)) == 0 ? NP_Z : 0) | (((x >> (top + 1)) ^ (x >> top)) & 1U ? NP_V : 0);
	}
	r->pstate = out;
}

static inline np_vreg
np_crypto3(const struct np_regs *r, uint32_t i)
{
	const np_vreg w = r->v[i & 31U], x = r->v[(i >> 5) & 31U], y = r->v[(i >> 16) & 31U], a = r->v[(i >> 10) & 31U];
	np_vreg o;
	uint64_t t;

#define NP_S1(q) (np_ror(q, 14) ^ np_ror(q, 18) ^ np_ror(q, 41))
#define NP_S0(q) (np_ror(q, 28) ^ np_ror(q, 34) ^ np_ror(q, 39))
#define NP_G0(q) (np_ror(q, 1) ^ np_ror(q, 8) ^ (q) >> 7)
#define NP_G1(q) (np_ror(q, 19) ^ np_ror(q, 61) ^ (q) >> 6)
	if ((i & 0xfffffc00U) == 0xcec08000U) {                         /* sha512su0 */
		o.d[0] = w.d[0] + NP_G0(w.d[1]);
		o.d[1] = w.d[1] + NP_G0(x.d[0]);
	} else if ((i & 0xffe08000U) == 0xce000000U) {                  /* eor3 */
		o.d[0] = x.d[0] ^ y.d[0] ^ a.d[0];
		o.d[1] = x.d[1] ^ y.d[1] ^ a.d[1];
	} else if ((i & 0xffe08000U) == 0xce200000U) {                  /* bcax */
		o.d[0] = x.d[0] ^ (y.d[0] & ~a.d[0]);
		o.d[1] = x.d[1] ^ (y.d[1] & ~a.d[1]);
	} else if ((i & 0xffe00000U) == 0xce800000U) {                  /* xar */
		o.d[0] = np_ror(x.d[0] ^ y.d[0], (i >> 10) & 63U);
		o.d[1] = np_ror(x.d[1] ^ y.d[1], (i >> 10) & 63U);
	} else {
		switch ((i >> 10) & 3U) {
		case 0:                                                 /* sha512h */
			o.d[1] = ((y.d[1] & x.d[0]) ^ (~y.d[1] & x.d[1])) + NP_S1(y.d[1]) + w.d[1];
			t = o.d[1] + y.d[0];
			o.d[0] = ((t & y.d[1]) ^ (~t & x.d[0])) + NP_S1(t) + w.d[0];
			break;
		case 1:                                                 /* sha512h2 */
			o.d[1] = ((x.d[0] & y.d[1]) ^ (x.d[0] & y.d[0]) ^ (y.d[1] & y.d[0])) + NP_S0(y.d[0]) + w.d[1];
			t = o.d[1];
			o.d[0] = ((t & y.d[0]) ^ (t & y.d[1]) ^ (y.d[1] & y.d[0])) + NP_S0(t) + w.d[0];
			break;
		case 2:                                                 /* sha512su1 */
			o.d[1] = w.d[1] + NP_G1(x.d[1]) + y.d[1];
			o.d[0] = w.d[0] + NP_G1(x.d[0]) + y.d[0];
			break;
		default:                                                /* rax1 */
			o.d[0] = x.d[0] ^ np_ror(y.d[0], 63);
			o.d[1] = x.d[1] ^ np_ror(y.d[1], 63);
			break;
		}
	}
#undef NP_S1
#undef NP_S0
#undef NP_G0
#undef NP_G1
	return o;
}

/* d + n * m in one rounding, elements of size 1 (half), 2 (single) or 3 (double). */
static inline np_vreg
np_fma(np_vreg d, np_vreg n, np_vreg m, unsigned size)
{
	np_vreg o;
	if (size == 1) {
		vst1q_u16(o.h, vreinterpretq_u16_f16(vfmaq_f16(vreinterpretq_f16_u16(vld1q_u16(d.h)),
		    vreinterpretq_f16_u16(vld1q_u16(n.h)), vreinterpretq_f16_u16(vld1q_u16(m.h)))));
	} else if (size == 2) {
		vst1q_u32(o.s, vreinterpretq_u32_f32(vfmaq_f32(vreinterpretq_f32_u32(vld1q_u32(d.s)),
		    vreinterpretq_f32_u32(vld1q_u32(n.s)), vreinterpretq_f32_u32(vld1q_u32(m.s)))));
	} else {
		vst1q_u64(o.d, vreinterpretq_u64_f64(vfmaq_f64(vreinterpretq_f64_u64(vld1q_u64(d.d)),
		    vreinterpretq_f64_u64(vld1q_u64(n.d)), vreinterpretq_f64_u64(vld1q_u64(m.d)))));
	}
	return o;
}

static inline np_vreg
np_fadd(np_vreg n, np_vreg m, unsigned size)
{
	np_vreg o;
	if (size == 1) {
		vst1q_u16(o.h, vreinterpretq_u16_f16(vaddq_f16(vreinterpretq_f16_u16(vld1q_u16(n.h)), vreinterpretq_f16_u16(vld1q_u16(m.h)))));
	} else if (size == 2) {
		vst1q_u32(o.s, vreinterpretq_u32_f32(vaddq_f32(vreinterpretq_f32_u32(vld1q_u32(n.s)), vreinterpretq_f32_u32(vld1q_u32(m.s)))));
	} else {
		vst1q_u64(o.d, vreinterpretq_u64_f64(vaddq_f64(vreinterpretq_f64_u64(vld1q_u64(n.d)), vreinterpretq_f64_u64(vld1q_u64(m.d)))));
	}
	return o;
}

static inline uint64_t
np_lane(const np_vreg *v, unsigned size, unsigned index)
{
	return size == 1 ? v->h[index] : size == 2 ? v->s[index] : v->d[index];
}

static inline void
np_setlane(np_vreg *v, unsigned size, unsigned index, uint64_t value)
{
	if (size == 1) {
		v->h[index] = (uint16_t)value;
	} else if (size == 2) {
		v->s[index] = (uint32_t)value;
	} else {
		v->d[index] = value;
	}
}

/* fcadd and fcmla: the rotated operands are built as whole vectors, then added or multiplied in once. */
static inline np_vreg
np_fcma(const struct np_regs *r, uint32_t i)
{
	const np_vreg d = r->v[i & 31U], n = r->v[(i >> 5) & 31U];
	const unsigned size = (i >> 22) & 3U, lanes = 16U >> size;
	const uint64_t sign = 1ULL << ((8U << size) - 1);
	np_vreg o, a = { { 0, 0 } }, b = { { 0, 0 } }, m;

	if ((i & 0xbf20ec00U) == 0x2e00e400U) {                         /* fcadd, #90 or #270 */
		const int by270 = (i >> 12) & 1U;
		m = r->v[(i >> 16) & 31U];
		for (unsigned e = 0; e < lanes; e += 2) {
			np_setlane(&b, size, e, np_lane(&m, size, e + 1) ^ (by270 ? 0 : sign));
			np_setlane(&b, size, e + 1, np_lane(&m, size, e) ^ (by270 ? sign : 0));
		}
		o = np_fadd(n, b, size);
	} else {
		const int element = (i & 0xbf009400U) == 0x2f001000U;
		const unsigned rotation = element ? (i >> 13) & 3U : (i >> 11) & 3U;
		m = r->v[(i >> 16) & 31U];
		if (element) {
			const unsigned h = (i >> 11) & 1U, l = (i >> 21) & 1U, index = size == 1 ? h << 1 | l : h;
			const uint64_t re = np_lane(&m, size, 2 * index), im = np_lane(&m, size, 2 * index + 1);
			for (unsigned e = 0; e < lanes; e += 2) {
				np_setlane(&m, size, e, re);
				np_setlane(&m, size, e + 1, im);
			}
		}
		for (unsigned e = 0; e < lanes; e += 2) {
			const uint64_t re = np_lane(&m, size, e), im = np_lane(&m, size, e + 1);
			const uint64_t from = np_lane(&n, size, e + (rotation & 1U));
			np_setlane(&a, size, e, from);
			np_setlane(&a, size, e + 1, from);
			np_setlane(&b, size, e, (rotation & 1U ? im : re) ^ (rotation == 1 || rotation == 2 ? sign : 0));
			np_setlane(&b, size, e + 1, (rotation & 1U ? re : im) ^ (rotation >= 2 ? sign : 0));
		}
		o = np_fma(d, a, b, size);
	}
	if (!(i & 0x40000000U)) {
		o.d[1] = 0;
	}
	return o;
}

/* A half as a single, bit by bit: fcvtl would quiet a signaling NaN, which changes the NaN the multiply-add returns. */
static inline uint32_t
np_widen(uint32_t h, uint32_t fpcr)
{
	const uint32_t sign = (h & 0x8000U) << 16, exponent = (h >> 10) & 31U;
	uint32_t mantissa = h & 0x3ffU, e = 113;

	if (exponent == 31) {
		return sign | 0x7f800000U | mantissa << 13;
	}
	if (exponent != 0) {
		return sign | (exponent + 112) << 23 | mantissa << 13;
	}
	if (mantissa == 0 || (fpcr & 1U << 19)) {                       /* FPCR.FZ16 */
		return sign;
	}
	while (!(mantissa & 0x400U)) {
		mantissa <<= 1;
		e--;
	}
	return sign | e << 23 | (mantissa & 0x3ffU) << 13;
}

/* fmlal fmlsl fmlal2 fmlsl2: halves widen to singles exactly, so one fused single multiply-add rounds the same once. */
static inline np_vreg
np_fmlal(const struct np_regs *r, uint32_t i)
{
	const int element = (i & 0x0f000000U) == 0x0f000000U, q = (i >> 30) & 1U;
	const int upper = (i >> 29) & 1U, subtract = element ? (i >> 14) & 1U : (i >> 23) & 1U;
	const np_vreg n = r->v[(i >> 5) & 31U], m = r->v[(i >> 16) & (element ? 15U : 31U)];
	const unsigned index = ((i >> 11) & 1U) << 2 | ((i >> 21) & 1U) << 1 | ((i >> 20) & 1U), first = upper ? (q ? 4 : 2) : 0;
	np_vreg x, y, o;

	for (unsigned e = 0; e < 4; e++) {
		x.s[e] = np_widen(n.h[(first + e) & 7U] ^ (subtract ? 0x8000U : 0), r->fpcr);
		y.s[e] = np_widen(m.h[element ? index : (first + e) & 7U], r->fpcr);
	}
	o = np_fma(r->v[i & 31U], x, y, 2);
	if (!q) {
		o.d[1] = 0;
	}
	return o;
}

/* frint32x/z frint64x/z: round to an integral value; what does not fit the signed integer becomes its minimum. */
static inline np_vreg
np_frintts(const struct np_regs *r, uint32_t i)
{
	const int vector = (i & 0x9f000000U) == 0x0e000000U, dbl = (i >> 22) & 1U, q = (i >> 30) & 1U;
	const int to64 = vector ? (i >> 12) & 1U : (i >> 16) & 1U, exact = vector ? (i >> 29) & 1U : (i >> 15) & 1U;
	const np_vreg n = r->v[(i >> 5) & 31U];
	np_vreg o;

	if (dbl) {
		const float64x2_t in = vreinterpretq_f64_u64(vld1q_u64(n.d)), limit = vdupq_n_f64(to64 ? 0x1p63 : 0x1p31);
		const float64x2_t value = exact ? vrndxq_f64(in) : vrndq_f64(in);
		const uint64x2_t fits = vandq_u64(vcgeq_f64(value, vnegq_f64(limit)), vcltq_f64(value, limit));
		vst1q_u64(o.d, vreinterpretq_u64_f64(vbslq_f64(fits, value, vnegq_f64(limit))));
	} else {
		const float32x4_t in = vreinterpretq_f32_u32(vld1q_u32(n.s)), limit = vdupq_n_f32(to64 ? 0x1p63f : 0x1p31f);
		const float32x4_t value = exact ? vrndxq_f32(in) : vrndq_f32(in);
		const uint32x4_t fits = vandq_u32(vcgeq_f32(value, vnegq_f32(limit)), vcltq_f32(value, limit));
		vst1q_u32(o.s, vreinterpretq_u32_f32(vbslq_f32(fits, value, vnegq_f32(limit))));
	}
	if (!vector || !q) {
		o.d[1] = 0;
	}
	if (!vector && !dbl) {
		o.s[1] = 0;
	}
	return o;
}

static inline enum np_result
np_memory_access(struct np_regs *r, uint32_t i, enum np_class c, const struct np_memory *memory)
{
	const unsigned rt = i & 31U, rn = (i >> 5) & 31U;
	uint64_t address, value = 0;

	if (c == NP_LDRA) {                                             /* ldraa ldrab */
		address = np_xsp(r, rn) + (uint64_t)(int64_t)np_ldra_offset(i);
		if (memory->load(memory->context, address, 8, &value)) {
			return NP_FAULT;
		}
		if (i & 0x800U) {
			if (rn == 31) {
				r->sp = address;
			} else {
				r->x[rn] = address;
			}
		}
		np_setx(r, rt, value);
		return NP_DONE;
	}

	const unsigned size = 1U << (i >> 30), opc = (i >> 22) & 3U;
	const int32_t raw = (int32_t)((i >> 12) & 0x1ffU);
	address = np_xsp(r, rn) + (uint64_t)(int64_t)(raw & 0x100 ? raw - 0x200 : raw);
	if (opc == 0) {                                                 /* stlur* */
		__asm__ volatile ("dmb ish" ::: "memory");
		return memory->store(memory->context, address, size, np_x(r, rt)) ? NP_FAULT : NP_DONE;
	}
	if (memory->load(memory->context, address, size, &value)) {     /* ldapur* ldapurs* */
		return NP_FAULT;
	}
	__asm__ volatile ("dmb ishld" ::: "memory");
	if (opc >= 2) {
		const unsigned shift = 64 - 8 * size;
		value = (uint64_t)((int64_t)(value << shift) >> shift);
		if (opc == 3) {
			value = (uint32_t)value;
		}
	}
	np_setx(r, rt, value);
	return NP_DONE;
}

/* Not inlined: the compiler must not move the arithmetic past the FPCR writes around the call. */
static __attribute__((noinline)) np_vreg
np_fp(const struct np_regs *r, uint32_t i, enum np_class c)
{
	return c == NP_FCMA ? np_fcma(r, i) : c == NP_FHM ? np_fmlal(r, i) : np_frintts(r, i);
}

/* Executes one instruction of a class np_rewrite() answers 0 for and moves pc past it. Nothing changes on a fault. */
static inline enum np_result
np_emulate(struct np_regs *r, uint32_t i, const struct np_memory *memory)
{
	const enum np_class c = np_classify(i);
	const unsigned rd = i & 31U;
	enum np_result result = NP_DONE;
	uint64_t mine;

	switch (c) {
	case NP_LDRA:
	case NP_RCPC2:
		result = np_memory_access(r, i, c, memory);
		break;
	case NP_FLAGM:
	case NP_FLAGM2:
		np_flagm(r, i);
		break;
	case NP_JSCVT: {
		uint32_t flags;
		np_setx(r, rd, np_fjcvtzs(r->v[(i >> 5) & 31U].d[0], &flags));
		r->pstate = (r->pstate & 0x0fffffffU) | flags;
		break;
	}
	case NP_SHA512:
	case NP_SHA3:
		r->v[rd] = np_crypto3(r, i);
		break;
	case NP_FCMA:
	case NP_FHM:
	case NP_FRINTTS: {
		np_vreg o;
		__asm__ volatile ("mrs %0, fpcr" : "=r"(mine));
		__asm__ volatile ("msr fpcr, %0\n\tisb" :: "r"((uint64_t)r->fpcr) : "memory");
		o = np_fp(r, i, c);
		__asm__ volatile ("msr fpcr, %0\n\tisb" :: "r"(mine) : "memory");
		r->v[rd] = o;
		break;
	}
	default:
		return NP_UNKNOWN;
	}
	if (result == NP_DONE) {
		r->pc += 4;
	}
	return result;
}

#endif
