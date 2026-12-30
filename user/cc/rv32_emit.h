#ifndef _CC_RV32_EMIT_H_
#define _CC_RV32_EMIT_H_

#include <stdint.h>
#include <types.h>

/* RISC-V 32 Register Numbers */
enum {
	RV_ZERO = 0,
	RV_RA   = 1,
	RV_SP   = 2,
	RV_GP   = 3,
	RV_TP   = 4,
	RV_T0   = 5,
	RV_T1   = 6,
	RV_T2   = 7,
	RV_S0   = 8,  /* Frame pointer (fp) */
	RV_S1   = 9,
	RV_A0   = 10, /* Expression accumulator & return value */
	RV_A1   = 11,
	RV_A2   = 12,
	RV_A3   = 13,
	RV_A4   = 14,
	RV_A5   = 15,
	RV_A6   = 16,
	RV_A7   = 17,
};

#define CC_MAX_CODE  65536  /* 64K instructions = 256 KiB .text */
#define CC_MAX_DATA  65536  /* 64 KiB .rodata + .data */
#define CC_MAX_RELOC 8192

struct DataReloc {
	int code_idx; /* index of LUI instruction (followed by ADDI at code_idx + 1) */
	int offset;   /* byte offset within .data or .bss */
	int is_bss;   /* 0 = .data, 1 = .bss */
};

struct CallReloc {
	int code_idx; /* index of JAL instruction */
	int sym_idx;  /* target function symbol index */
};

static uint32_t *cc_code;
static int cc_code_len;

static u_char *cc_data;
static int cc_data_len;
static int cc_bss_len;

static struct DataReloc *cc_drelocs;
static int cc_dreloc_len;

static struct CallReloc *cc_crelocs;
static int cc_creloc_len;

static inline int emit32(uint32_t inst) {
	if (cc_code_len >= CC_MAX_CODE) {
		user_panic("cc: code buffer overflow");
	}
	int idx = cc_code_len++;
	cc_code[idx] = inst;
	return idx;
}

/* Instruction format encoders */
static inline uint32_t rv_r(u_int f7, u_int rs2, u_int rs1, u_int f3, u_int rd, u_int op) {
	return ((f7 & 0x7FU) << 25) | ((rs2 & 0x1FU) << 20) | ((rs1 & 0x1FU) << 15) |
	       ((f3 & 0x7U) << 12) | ((rd & 0x1FU) << 7) | (op & 0x7FU);
}

static inline uint32_t rv_i(int imm, u_int rs1, u_int f3, u_int rd, u_int op) {
	return (((uint32_t)imm & 0xFFFU) << 20) | ((rs1 & 0x1FU) << 15) |
	       ((f3 & 0x7U) << 12) | ((rd & 0x1FU) << 7) | (op & 0x7FU);
}

static inline uint32_t rv_s(int imm, u_int rs2, u_int rs1, u_int f3, u_int op) {
	uint32_t u = (uint32_t)imm & 0xFFFU;
	return (((u >> 5) & 0x7FU) << 25) | ((rs2 & 0x1FU) << 20) | ((rs1 & 0x1FU) << 15) |
	       ((f3 & 0x7U) << 12) | ((u & 0x1FU) << 7) | (op & 0x7FU);
}

static inline uint32_t rv_b(int off, u_int rs2, u_int rs1, u_int f3, u_int op) {
	uint32_t u = (uint32_t)off;
	uint32_t b12   = (u >> 12) & 0x1U;
	uint32_t b11   = (u >> 11) & 0x1U;
	uint32_t b10_5 = (u >> 5)  & 0x3FU;
	uint32_t b4_1  = (u >> 1)  & 0xFU;
	return (b12 << 31) | (b10_5 << 25) | ((rs2 & 0x1FU) << 20) | ((rs1 & 0x1FU) << 15) |
	       ((f3 & 0x7U) << 12) | (b4_1 << 8) | (b11 << 7) | (op & 0x7FU);
}

static inline uint32_t rv_u(uint32_t imm20, u_int rd, u_int op) {
	return ((imm20 & 0xFFFFFU) << 12) | ((rd & 0x1FU) << 7) | (op & 0x7FU);
}

static inline uint32_t rv_j(int off, u_int rd, u_int op) {
	uint32_t u = (uint32_t)off;
	uint32_t b20    = (u >> 20) & 0x1U;
	uint32_t b19_12 = (u >> 12) & 0xFFU;
	uint32_t b11    = (u >> 11) & 0x1U;
	uint32_t b10_1  = (u >> 1)  & 0x3FFU;
	return (b20 << 31) | (b10_1 << 21) | (b11 << 20) | (b19_12 << 12) |
	       ((rd & 0x1FU) << 7) | (op & 0x7FU);
}

/* Split a 32-bit value into LUI hi20 + sign-extended 12-bit ADDI lo12 */
static inline void split_hi_lo(int32_t val, uint32_t *hi20, int32_t *lo12) {
	/* Split 32-bit 'val' for LUI (upper 20 bits) + ADDI (sign-extended 12 bits [-2048, +2047]):
	 * Remember ADDI sign-extends bit 11 (lo >= 0x800 becomes lo - 0x1000), so add 0x800U
	 * before shifting right by 12 to compensate!
	 */
	/* Exercise EL4.1: Your code here. (1/3) */
	(void)val;
	*hi20 = 0;
	*lo12 = 0;
}

/* Convenient RV32IM emitters */
static inline void emit_add(u_int rd, u_int rs1, u_int rs2)  { emit32(rv_r(0x00, rs2, rs1, 0x0, rd, 0x33)); }
static inline void emit_sub(u_int rd, u_int rs1, u_int rs2)  { emit32(rv_r(0x20, rs2, rs1, 0x0, rd, 0x33)); }
static inline void emit_sll(u_int rd, u_int rs1, u_int rs2)  { emit32(rv_r(0x00, rs2, rs1, 0x1, rd, 0x33)); }
static inline void emit_slt(u_int rd, u_int rs1, u_int rs2)  { emit32(rv_r(0x00, rs2, rs1, 0x2, rd, 0x33)); }
static inline void emit_sltu(u_int rd, u_int rs1, u_int rs2) { emit32(rv_r(0x00, rs2, rs1, 0x3, rd, 0x33)); }
static inline void emit_xor(u_int rd, u_int rs1, u_int rs2)  { emit32(rv_r(0x00, rs2, rs1, 0x4, rd, 0x33)); }
static inline void emit_sra(u_int rd, u_int rs1, u_int rs2)  { emit32(rv_r(0x20, rs2, rs1, 0x5, rd, 0x33)); }
static inline void emit_or(u_int rd, u_int rs1, u_int rs2)   { emit32(rv_r(0x00, rs2, rs1, 0x6, rd, 0x33)); }
static inline void emit_and(u_int rd, u_int rs1, u_int rs2)  { emit32(rv_r(0x00, rs2, rs1, 0x7, rd, 0x33)); }

/* RV32M multiply / divide / remainder */
static inline void emit_mul(u_int rd, u_int rs1, u_int rs2)  { emit32(rv_r(0x01, rs2, rs1, 0x0, rd, 0x33)); }
static inline void emit_div(u_int rd, u_int rs1, u_int rs2)  { emit32(rv_r(0x01, rs2, rs1, 0x4, rd, 0x33)); }
static inline void emit_rem(u_int rd, u_int rs1, u_int rs2)  { emit32(rv_r(0x01, rs2, rs1, 0x6, rd, 0x33)); }

static inline void emit_addi(u_int rd, u_int rs1, int imm)   { emit32(rv_i(imm, rs1, 0x0, rd, 0x13)); }
static inline void emit_sltiu(u_int rd, u_int rs1, int imm)  { emit32(rv_i(imm, rs1, 0x3, rd, 0x13)); }
static inline void emit_xori(u_int rd, u_int rs1, int imm)   { emit32(rv_i(imm, rs1, 0x4, rd, 0x13)); }
static inline void emit_andi(u_int rd, u_int rs1, int imm)   { emit32(rv_i(imm, rs1, 0x7, rd, 0x13)); }
static inline void emit_slli(u_int rd, u_int rs1, u_int sh)  { emit32(rv_i((int)(sh & 0x1FU), rs1, 0x1, rd, 0x13)); }
static inline void emit_srai(u_int rd, u_int rs1, u_int sh)  { emit32(rv_i((int)(0x400U | (sh & 0x1FU)), rs1, 0x5, rd, 0x13)); }

static inline void emit_mv(u_int rd, u_int rs)               { emit_addi(rd, rs, 0); }
static inline void emit_seqz(u_int rd, u_int rs)             { emit_sltiu(rd, rs, 1); }
static inline void emit_snez(u_int rd, u_int rs)             { emit_sltu(rd, RV_ZERO, rs); }
static inline void emit_not(u_int rd, u_int rs)              { emit_xori(rd, rs, -1); }
static inline void emit_neg(u_int rd, u_int rs)              { emit_sub(rd, RV_ZERO, rs); }

static inline void emit_lbu(u_int rd, u_int rs1, int off)    { emit32(rv_i(off, rs1, 0x4, rd, 0x03)); }
static inline void emit_lw(u_int rd, u_int rs1, int off)     { emit32(rv_i(off, rs1, 0x2, rd, 0x03)); }
static inline void emit_sb(u_int rs2, u_int rs1, int off)    { emit32(rv_s(off, rs2, rs1, 0x0, 0x23)); }
static inline void emit_sw(u_int rs2, u_int rs1, int off)    { emit32(rv_s(off, rs2, rs1, 0x2, 0x23)); }

static inline void emit_ret(void)                            { emit32(rv_i(0, RV_RA, 0x0, RV_ZERO, 0x67)); }
static inline void emit_ecall(void)                          { emit32(0x00000073U); }

static inline void emit_li(u_int rd, int32_t val) {
	if (val >= -2048 && val <= 2047) {
		emit_addi(rd, RV_ZERO, val);
	} else {
		uint32_t hi;
		int32_t lo;
		split_hi_lo(val, &hi, &lo);
		emit32(rv_u(hi, rd, 0x37));
		if (lo != 0) {
			emit_addi(rd, rd, lo);
		}
	}
}

/* Fixed 2-instruction LUI+ADDI load (for patchable frame sizes & data relocations) */
static inline int emit_li_fixed2(u_int rd, int32_t val) {
	uint32_t hi;
	int32_t lo;
	split_hi_lo(val, &hi, &lo);
	int idx = emit32(rv_u(hi, rd, 0x37));
	emit_addi(rd, rd, lo);
	return idx;
}

static inline void patch_li_fixed2(int idx, u_int rd, int32_t val) {
	uint32_t hi;
	int32_t lo;
	split_hi_lo(val, &hi, &lo);
	cc_code[idx]     = rv_u(hi, rd, 0x37);
	cc_code[idx + 1] = rv_i(lo, rd, 0x0, rd, 0x13);
}

static inline void emit_push(u_int reg) {
	emit_addi(RV_SP, RV_SP, -4);
	emit_sw(reg, RV_SP, 0);
}

static inline void emit_pop(u_int reg) {
	emit_lw(reg, RV_SP, 0);
	emit_addi(RV_SP, RV_SP, 4);
}

/* Compute s0 + offset into rd for arbitrary 32-bit signed offset */
static inline void emit_fp_addr(u_int rd, int offset) {
	if (offset >= -2048 && offset <= 2047) {
		emit_addi(rd, RV_S0, offset);
	} else {
		emit_li(RV_T0, offset);
		emit_add(rd, RV_S0, RV_T0);
	}
}

/* Long-range (+/- 1 MiB) jumps and conditional branches on RV_A0 */
static inline int emit_jmp(void) {
	return emit32(rv_j(0, RV_ZERO, 0x6F));
}

static inline int emit_jz(void) {
	/* Emit long conditional jump when a0 == 0:
	 *   1. bne a0, zero, +8  (skip next instruction if a0 != 0)
	 *   2. jal zero, 0       (patchable +/- 1 MiB jump; return its cc_code index!)
	 * Hint: Compare with emit_jnz() below.
	 */
	/* Exercise EL4.1: Your code here. (2/3) */
	return emit32(rv_j(0, RV_ZERO, 0x6F));
}

static inline int emit_jnz(void) {
	/* if (a0 == 0) skip next instruction; else jal zero, target */
	emit32(rv_b(8, RV_ZERO, RV_A0, 0x0 /* BEQ */, 0x63));
	return emit32(rv_j(0, RV_ZERO, 0x6F));
}

static inline void patch_jmp(int jal_idx, int target_idx) {
	/* Backpatch J-type instruction at cc_code[jal_idx] to jump to target_idx:
	 * compute byte_off = (target_idx - jal_idx) * 4, preserve original rd ((inst >> 7) & 0x1F),
	 * and overwrite cc_code[jal_idx] using rv_j(byte_off, rd, 0x6F).
	 */
	/* Exercise EL4.1: Your code here. (2/3) */
	(void)jal_idx;
	(void)target_idx;
}

static inline void emit_data_addr(int offset, int is_bss) {
	if (cc_dreloc_len >= CC_MAX_RELOC) {
		user_panic("cc: data relocation overflow");
	}
	int idx = emit_li_fixed2(RV_A0, 0);
	cc_drelocs[cc_dreloc_len].code_idx = idx;
	cc_drelocs[cc_dreloc_len].offset   = offset;
	cc_drelocs[cc_dreloc_len].is_bss    = is_bss;
	cc_dreloc_len++;
}

static inline void emit_call_sym(int sym_idx) {
	if (cc_creloc_len >= CC_MAX_RELOC) {
		user_panic("cc: call relocation overflow");
	}
	int idx = emit32(rv_j(0, RV_RA, 0x6F));
	cc_crelocs[cc_creloc_len].code_idx = idx;
	cc_crelocs[cc_creloc_len].sym_idx  = sym_idx;
	cc_creloc_len++;
}

#endif
