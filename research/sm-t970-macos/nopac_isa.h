/*
 * Instructions an Apple M1 has and an SM8250 (Cortex-A77 + Cortex-A55, ARMv8.2-A) does not, and what to do with each one.
 *
 * macOS on Apple silicon is built for the M1 as its oldest CPU. On the Galaxy Tab S7+ (SM-T970, Snapdragon 865+) every
 * instruction below is UNDEFINED. np_classify() names it; np_rewrite() returns the ARMv8.2 instruction that takes its
 * place one for one, or 0 when there is none and the kernel has to emulate it (nopac_emul.h).
 *
 * Plain C with no kernel or libc dependency, so an XNU trap handler, a page-in hook, the scanner and the host tests all
 * compile this same file. Encodings are from the Arm Architecture Reference Manual; llvm_check.c compares every one of
 * them with LLVM's own apple-m1, cortex-a77 and cortex-a55 decoders.
 *
 * Prior art for the PAC rules (none of their code is used): IOS-26-Hot tools/de-pac-arm64e.py and UniXNU-penang
 * penang-user-pac-trap-and-patch.patch, which boot iOS 26 and 27 on ARMv8.2 phones this way.
 */
#ifndef NOPAC_ISA_H
#define NOPAC_ISA_H

#include <stdint.h>

enum np_class {
	NP_NATIVE = 0,  /* the SM8250 runs it, or it is no instruction the M1 has either */
	/* FEAT_PAuth, outside the hint space (paciasp and friends are hints: NOPs on this CPU) */
	NP_RETA,        /* retaa retab */
	NP_ERETA,       /* eretaa eretab (kernel only) */
	NP_BRA,         /* braa brab braaz brabz */
	NP_BLRA,        /* blraa blrab blraaz blrabz */
	NP_PACAUT,      /* pacia..autdzb xpaci xpacd */
	NP_PACGA,
	NP_LDRA,        /* ldraa ldrab */
	/* ARMv8.3 to ARMv8.5 features of the M1 */
	NP_RCPC2,       /* FEAT_LRCPC2: ldapur* stlur* */
	NP_JSCVT,       /* fjcvtzs */
	NP_FCMA,        /* fcadd fcmla */
	NP_FLAGM,       /* cfinv rmif setf8 setf16 */
	NP_FLAGM2,      /* axflag xaflag */
	NP_FRINTTS,     /* frint32x/z frint64x/z */
	NP_SHA512,
	NP_SHA3,        /* eor3 bcax rax1 xar */
	NP_FHM,         /* fmlal fmlsl and their "2" forms */
	NP_SB,
	NP_DIT,         /* mrs/msr of PSTATE.DIT */
	NP_SSBS,        /* mrs/msr of PSTATE.SSBS: the A77 has it, the A55 does not, and a thread moves between them */
	NP_CNTSS,       /* mrs of cntvctss_el0 / cntpctss_el0 (FEAT_ECV) */
	NP_CVADP,       /* dc cvadp */
	NP_SPECCTL,     /* speculation controls: cfp/dvp/cpp rctx, scxtnum_el0 */
	NP_AMX,         /* Apple's undocumented matrix unit: no non-Apple CPU has it */
	NP_CLASSES
};

static const char *const np_class_name[NP_CLASSES] = {
	"native", "retaa/b", "eretaa/b", "braa/b", "blraa/b", "pac/aut/xpac", "pacga", "ldraa/b",
	"ldapur/stlur", "fjcvtzs", "fcadd/fcmla", "cfinv/rmif/setf", "axflag/xaflag", "frint32/64", "sha512",
	"sha3", "fmlal/fmlsl", "sb", "dit", "ssbs", "cntvctss", "dc cvadp", "speculation ctl", "amx"
};

#define NP_NOP 0xd503201fU

static inline enum np_class
np_classify(uint32_t i)
{
	/* Branches, system. */
	if ((i & 0xfffffbffU) == 0xd65f0bffU) {
		return NP_RETA;
	}
	if ((i & 0xfffffbffU) == 0xd69f0bffU) {
		return NP_ERETA;
	}
	if ((i & 0xfffff800U) == 0xd71f0800U || (i & 0xfffff81fU) == 0xd61f081fU) {
		return NP_BRA;
	}
	if ((i & 0xfffff800U) == 0xd73f0800U || (i & 0xfffff81fU) == 0xd63f081fU) {
		return NP_BLRA;
	}
	if (i == 0xd50330ffU) {
		return NP_SB;
	}
	if (i == 0xd500401fU) {
		return NP_FLAGM;        /* cfinv */
	}
	if (i == 0xd500403fU || i == 0xd500405fU) {
		return NP_FLAGM2;       /* xaflag axflag */
	}
	if ((i & 0xfffff0ffU) == 0xd503405fU || (i & 0xffdfffe0U) == 0xd51b42a0U) {
		return NP_DIT;          /* msr dit, #imm; msr dit, xt; mrs xt, dit */
	}
	if ((i & 0xfffff0ffU) == 0xd503403fU || (i & 0xffdfffe0U) == 0xd51b42c0U) {
		return NP_SSBS;
	}
	if ((i & 0xffffffe0U) == 0xd53be0c0U || (i & 0xffffffe0U) == 0xd53be0a0U) {
		return NP_CNTSS;
	}
	if ((i & 0xffffffe0U) == 0xd50b7d20U) {
		return NP_CVADP;
	}
	if ((i & 0xffffffe0U) == 0xd50b7380U || (i & 0xffffffa0U) == 0xd50b73a0U || (i & 0xffdfffe0U) == 0xd51bd0e0U) {
		return NP_SPECCTL;
	}
	/* Integer data processing. */
	if ((i & 0xffffe000U) == 0xdac10000U || (i & 0xffffe3e0U) == 0xdac123e0U || (i & 0xfffffbe0U) == 0xdac143e0U) {
		return NP_PACAUT;
	}
	if ((i & 0xffe0fc00U) == 0x9ac03000U) {
		return NP_PACGA;
	}
	if ((i & 0xffe07c10U) == 0xba000400U || (i & 0xffffbc1fU) == 0x3a00080dU) {
		return NP_FLAGM;        /* rmif; setf8 setf16 */
	}
	/* Loads and stores. */
	if ((i & 0xff200400U) == 0xf8200400U) {
		return NP_LDRA;
	}
	if ((i & 0x3f200c00U) == 0x19000000U) {
		const uint32_t size = i >> 30, opc = (i >> 22) & 3U;
		/* opc 2 (sign extend to 64 bits) exists up to words, opc 3 (to 32 bits) up to halfwords. */
		return (opc == 2U && size == 3U) || (opc == 3U && size >= 2U) ? NP_NATIVE : NP_RCPC2;
	}
	/* Scalar floating point. */
	if ((i & 0xfffffc00U) == 0x1e7e0000U) {
		return NP_JSCVT;
	}
	if ((i & 0xffbe7c00U) == 0x1e284000U) {
		return NP_FRINTTS;
	}
	/* Advanced SIMD. */
	if ((i & 0x9fbfec00U) == 0x0e21e800U) {
		return (i & 0x40400000U) == 0x00400000U ? NP_NATIVE : NP_FRINTTS;       /* no 1d arrangement */
	}
	if ((i & 0xbf20ec00U) == 0x2e00e400U || (i & 0xbf20e400U) == 0x2e00c400U) {
		const uint32_t size = (i >> 22) & 3U;                                  /* fcadd; fcmla (vector) */
		return size == 0U || (size == 3U && !(i & 0x40000000U)) ? NP_NATIVE : NP_FCMA;
	}
	if ((i & 0xbf009400U) == 0x2f001000U) {                                    /* fcmla (by element) */
		const uint32_t size = (i >> 22) & 3U, q = (i >> 30) & 1U, h = (i >> 11) & 1U, l = (i >> 21) & 1U;
		if (size == 1U) {
			return h && !q ? NP_NATIVE : NP_FCMA;
		}
		return size == 2U && q && !l ? NP_FCMA : NP_NATIVE;
	}
	if ((i & 0xbf60fc00U) == 0x0e20ec00U || (i & 0xbf60fc00U) == 0x2e20cc00U) {
		return NP_FHM;          /* fmlal fmlsl; fmlal2 fmlsl2 (vector) */
	}
	if ((i & 0xbfc0b400U) == 0x0f800000U || (i & 0xbfc0b400U) == 0x2f808000U) {
		return NP_FHM;          /* the same by element */
	}
	if ((i & 0xffe0f000U) == 0xce608000U) {
		return (i & 0xc00U) == 0xc00U ? NP_SHA3 : NP_SHA512;    /* sha512h sha512h2 sha512su1; rax1 */
	}
	if ((i & 0xfffffc00U) == 0xcec08000U) {
		return NP_SHA512;       /* sha512su0 */
	}
	if ((i & 0xffc08000U) == 0xce000000U && ((i >> 21) & 3U) < 2U) {
		return NP_SHA3;         /* eor3 bcax */
	}
	if ((i & 0xffe00000U) == 0xce800000U) {
		return NP_SHA3;         /* xar */
	}
	if ((i & 0xfffffc00U) == 0x00201000U) {
		return NP_AMX;
	}
	return NP_NATIVE;
}

/* Byte offset of ldraa/ldrab: S:imm9, signed, scaled by 8. */
static inline int32_t
np_ldra_offset(uint32_t i)
{
	const int32_t raw = (int32_t)(((i >> 12) & 0x1ffU) | ((i >> 22) & 1U) << 9);
	return (raw & 0x200 ? raw - 0x400 : raw) * 8;
}

/*
 * The one ARMv8.2 instruction with the same effect when no pointer is ever signed, or 0. Signing and authenticating
 * become no-ops, authenticated branches become plain ones and every generic signature is 0, so a check of a signature
 * against itself still passes. What this gives up is the protection PAC adds, on a CPU that never had it.
 */
static inline uint32_t
np_rewrite(uint32_t i)
{
	const uint32_t rn = (i >> 5) & 31U, rt = i & 31U;

	switch (np_classify(i)) {
	case NP_RETA:
		return 0xd65f03c0U;                             /* ret */
	case NP_ERETA:
		return 0xd69f03e0U;                             /* eret */
	case NP_BRA:
		return 0xd61f0000U | rn << 5;                   /* br xn */
	case NP_BLRA:
		return 0xd63f0000U | rn << 5;                   /* blr xn */
	case NP_PACAUT:
		return NP_NOP;
	case NP_PACGA:
		return 0xaa1f03e0U | rt;                        /* mov xd, xzr */
	case NP_LDRA: {
		const int32_t offset = np_ldra_offset(i);
		const uint32_t writeback = (i >> 11) & 1U;
		if (!writeback && offset >= 0) {
			return 0xf9400000U | (uint32_t)(offset / 8) << 10 | rn << 5 | rt;               /* ldr xt, [xn, #o] */
		}
		if (offset < -256 || offset > 255 || (writeback && rt == rn && rn != 31U)) {
			return 0;                               /* out of ldur's range, or the base is also the target */
		}
		return (writeback ? 0xf8400c00U : 0xf8400000U) | ((uint32_t)offset & 0x1ffU) << 12 | rn << 5 | rt;
	}
	case NP_RCPC2:
		if ((i >> 12) & 0x1ffU) {
			return 0;                               /* no ARMv8.2 acquire/release form takes an offset */
		}
		if (((i >> 22) & 3U) == 0U) {
			return (i & 0xc0000000U) | 0x089ffc00U | rn << 5 | rt;                          /* stlr* rt, [xn] */
		}
		if (((i >> 22) & 3U) == 1U) {
			return (i & 0xc0000000U) | 0x38bfc000U | rn << 5 | rt;                          /* ldapr* rt, [xn] */
		}
		return 0;
	case NP_SB:
		return 0xd5033fdfU;                             /* isb: stronger, never weaker */
	case NP_DIT:
	case NP_SSBS:
	case NP_SPECCTL:
		return i & 0x00200000U ? 0xaa1f03e0U | rt : NP_NOP;     /* reads as 0; there is no such mode to set */
	case NP_CNTSS:
		/* The plain counter, without the ordering the self-synchronized one has: callers that need it want an isb first. */
		return ((i & 0xe0U) == 0xc0U ? 0xd53be040U : 0xd53be020U) | rt;         /* cntvct_el0 : cntpct_el0 */
	case NP_CVADP:
		return 0xd50b7c20U | rt;                        /* dc cvap */
	default:
		return 0;
	}
}

#endif
