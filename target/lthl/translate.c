/*
 * LTHLv2 instruction translation
 */

#include "qemu/osdep.h"
#include "qemu/log.h"
#include "cpu.h"

#include "exec/translator.h"
#include "exec/translation-block.h"

#include "helper.h"

#define HELPER_H "helper-defs.h"
#include "exec/helper-info.c.inc"
#undef HELPER_H
 
#include "tcg/tcg-op.h"
#include "tcg/tcg.h"

/*
 * TCG globals representing architectural registers.
 *
 * r0 is hardwired to zero, so it does not need
 * a writable TCG global.
 */
static TCGv_i32 cpu_regs[LTHL_REG_COUNT];

#define DISAS_LTHL_PC_WRITE DISAS_TARGET_0

/*
 * Translation context.
 */
typedef struct DisasContext {
    DisasContextBase base;

    int mmu_idx;
} DisasContext;

/*
 * Initialize TCB register mappings.
 */
void lthl_translate_init(void)
{
    static char reg_names[LTHL_REG_COUNT][16];

    for (int i = 1; i < LTHL_REG_COUNT; i++) {
        snprintf(
            reg_names[i],
            sizeof(reg_names[i]),
            "r%d",
            i
        );

        cpu_regs[i] = tcg_global_mem_new_i32(
            tcg_env,
            offsetof(CPULTHLState, regs) +
                i * sizeof(uint32_t),
            reg_names[i]
        );
    }
}


/*
 * Read an architectural register.
 */
static TCGv_i32 lthl_tcg_get_reg(unsigned reg)
{
    if (reg == LTHL_REG_ZERO) {
        return tcg_constant_i32(0);
    }

    return cpu_regs[reg];
}

/*
 * Write an architectural register.
 */
static void lthl_tcg_set_reg(
    unsigned reg,
    TCGv_i32 value
)
{
    if (reg == LTHL_REG_ZERO) {
        return;
    }

    tcg_gen_mov_i32(cpu_regs[reg], value);
}

/*
 * Initialize the disassembly context.
 */
static void lthl_tr_init_disas_context(
    DisasContextBase *db,
    CPUState *cs
)
{
    DisasContext *ctx = container_of(
        db,
        DisasContext,
        base
        );
    /* No additional translation state yet. */
    ctx->mmu_idx = db->tb->flags & 1;
}

/*
 * Translation block start.
 */
static void lthl_tr_tb_start(
    DisasContextBase *db,
    CPUState *cs
)
{
}

/*
 * Record the start of an instruction.
 */
static void lthl_tr_insn_start(
    DisasContextBase *db,
    CPUState *cs
)
{
    tcg_gen_insn_start(db->pc_next, 0, 0);
}

static bool lthl_tcg_jump_condition(
    unsigned condition,
    TCGv_i32 result
)
{
    uint32_t mask;

    switch (condition) {
    case 0:
        tcg_gen_movi_i32(result, 1);
        return true;

    case 1:
        mask = LTHL_FLAG_ZERO;
        break;

    case 2:
        mask = LTHL_FLAG_CARRY;
        break;

    case 3:
        mask = LTHL_FLAG_OVERFLOW;
        break;

    case 4:
        mask = LTHL_FLAG_NEGATIVE;
        break;

    default:
        return false;
    }

    TCGv_i32 flags = tcg_temp_new_i32();

    tcg_gen_ld_i32(
        flags,
        tcg_env,
        offsetof(CPULTHLState, flags)
    );

    tcg_gen_andi_i32(result, flags, mask);

    return true;
}


/*
 * Update arithmetic flags while preserving
 * all non-arithmetic processor flags.
 */
static void lthl_tcg_update_arith_flags(
    TCGv_i32 new_flags
)
{
    TCGv_i32 old_flags = tcg_temp_new_i32();
    TCGv_i32 preserved = tcg_temp_new_i32();
    TCGv_i32 arithmetic = tcg_temp_new_i32();
    TCGv_i32 combined = tcg_temp_new_i32();

    /*
     * Load current FLAGS.
     */
    tcg_gen_ld_i32(
        old_flags,
        tcg_env,
        offsetof(CPULTHLState, flags)
    );

    /*
     * Preserve everything except bits 0-3.
     */
    tcg_gen_andi_i32(
        preserved,
        old_flags,
        ~LTHL_FLAGS_ARITH_MASK
    );

    /*
     * Keep only the new arithmetic flags.
     */
    tcg_gen_andi_i32(
        arithmetic,
        new_flags,
        LTHL_FLAGS_ARITH_MASK
    );

    /*
     * Combine preserved and updated flags.
     */
    tcg_gen_or_i32(
        combined,
        preserved,
        arithmetic
    );

    /*
     * Store updated FLAGS.
     */
    tcg_gen_st_i32(
        combined,
        tcg_env,
        offsetof(CPULTHLState, flags)
    );
}

static void lthl_translate_add(
    unsigned areg,
    unsigned breg,
    unsigned outreg,
    bool negb,
    bool carryin
)
{
    TCGv_i32 a = lthl_tcg_get_reg(areg);
    TCGv_i32 b = lthl_tcg_get_reg(breg);

    TCGv_i32 b_effective = tcg_temp_new_i32();
    TCGv_i32 result = tcg_temp_new_i32();

    TCGv_i64 a64 = tcg_temp_new_i64();
    TCGv_i64 b64 = tcg_temp_new_i64();
    TCGv_i64 sum64 = tcg_temp_new_i64();
    TCGv_i64 carry64 = tcg_temp_new_i64();

    TCGv_i32 carry = tcg_temp_new_i32();
    TCGv_i32 zero = tcg_temp_new_i32();
    TCGv_i32 negative = tcg_temp_new_i32();
    TCGv_i32 overflow = tcg_temp_new_i32();

    TCGv_i32 temp1 = tcg_temp_new_i32();
    TCGv_i32 temp2 = tcg_temp_new_i32();
    TCGv_i32 flags = tcg_temp_new_i32();

    /*
     * Apply NEGB.
     */
    if (negb) {
        tcg_gen_not_i32(b_effective, b);
    } else {
        tcg_gen_mov_i32(b_effective, b);
    }

    /*
     * Zero-extend operands to 64 bits so
     * we can preserve the carry-out.
     */
    tcg_gen_extu_i32_i64(a64, a);
    tcg_gen_extu_i32_i64(b64, b_effective);

    /*
     * Perform the full addition.
     */
    tcg_gen_add_i64(sum64, a64, b64);

    if (carryin) {
        tcg_gen_addi_i64(sum64, sum64, 1);
    }

    /*
     * Extract the 32-bit result.
     */
    tcg_gen_extrl_i64_i32(result, sum64);

    /*
     * Carry = bit 32 of the full sum.
     */
    tcg_gen_shri_i64(carry64, sum64, 32);
    tcg_gen_extrl_i64_i32(carry, carry64);

    /*
     * Zero = result == 0.
     */
    tcg_gen_setcondi_i32(
        TCG_COND_EQ,
        zero,
        result,
        0
    );

    /*
     * Negative = result bit 31.
     */
    tcg_gen_shri_i32(negative, result, 31);

    /*
     * Signed overflow:
     *
     * V = (~(A ^ B') & (A ^ R)) >> 31
     */
    tcg_gen_xor_i32(temp1, a, b_effective);
    tcg_gen_not_i32(temp1, temp1);

    tcg_gen_xor_i32(temp2, a, result);

    tcg_gen_and_i32(overflow, temp1, temp2);
    tcg_gen_shri_i32(overflow, overflow, 31);

    /*
     * Assemble the flags register.
     *
     * C = bit 0
     * Z = bit 1
     * V = bit 2
     * N = bit 3
     */
    tcg_gen_shli_i32(zero, zero, 1);
    tcg_gen_shli_i32(overflow, overflow, 2);
    tcg_gen_shli_i32(negative, negative, 3);

    tcg_gen_or_i32(flags, carry, zero);
    tcg_gen_or_i32(flags, flags, overflow);
    tcg_gen_or_i32(flags, flags, negative);
    /*
     * Update arithmetic flags.
     * Preserve extension-defined flags.
     */
    lthl_tcg_update_arith_flags(flags);

    /*
     * Store the arithmetic result.
     */
    lthl_tcg_set_reg(outreg, result);
}

static void lthl_translate_logic(
    unsigned areg,
    unsigned breg,
    unsigned outreg,
    unsigned aluop
)
{
    TCGv_i32 a = lthl_tcg_get_reg(areg);
    TCGv_i32 b = lthl_tcg_get_reg(breg);

    TCGv_i32 result = tcg_temp_new_i32();
    TCGv_i32 zero = tcg_temp_new_i32();
    TCGv_i32 negative = tcg_temp_new_i32();
    TCGv_i32 flags = tcg_temp_new_i32();

    /*
     * Perform the selected logical operation.
     */
    switch (aluop) {
    case 0b001:
        tcg_gen_and_i32(result, a, b);
        break;

    case 0b010:
        tcg_gen_or_i32(result, a, b);
        break;

    case 0b011:
        tcg_gen_xor_i32(result, a, b);
        break;

    default:
        g_assert_not_reached();
    }

    /*
     * Zero flag: result == 0.
     */
    tcg_gen_setcondi_i32(
        TCG_COND_EQ,
        zero,
        result,
        0
    );

    /*
     * Negative flag: result bit 31.
     */
    tcg_gen_shri_i32(negative, result, 31);

    /*
     * Construct flags.
     *
     * Carry = 0
     * Zero = bit 1
     * Overflow = 0 (provisional)
     * Negative = bit 3
     */
    tcg_gen_shli_i32(zero, zero, 1);
    tcg_gen_shli_i32(negative, negative, 3);

    tcg_gen_or_i32(flags, zero, negative);

    /*
     * Update arithmetic flags.
     * Preserve extension-defined flags.
     */
    lthl_tcg_update_arith_flags(flags);

    /*
     * Write result to destination register.
     */
    lthl_tcg_set_reg(outreg, result);
}

static void lthl_translate_rotate(
    unsigned areg,
    unsigned outreg,
    unsigned aluop
)
{
    TCGv_i32 a = lthl_tcg_get_reg(areg);

    TCGv_i32 old_flags = tcg_temp_new_i32();
    TCGv_i32 old_carry = tcg_temp_new_i32();

    TCGv_i32 result = tcg_temp_new_i32();
    TCGv_i32 carry = tcg_temp_new_i32();
    TCGv_i32 zero = tcg_temp_new_i32();
    TCGv_i32 negative = tcg_temp_new_i32();
    TCGv_i32 overflow = tcg_temp_new_i32();
    TCGv_i32 flags = tcg_temp_new_i32();

    /*
     * Read old flags and extract Carry.
     */
    tcg_gen_ld_i32(
        old_flags,
        tcg_env,
        offsetof(CPULTHLState, flags)
    );

    tcg_gen_andi_i32(
        old_carry,
        old_flags,
        LTHL_FLAG_CARRY
    );

    /*
     * Rotate through Carry.
     */
    switch (aluop) {
    case 0b100:
        /*
         * ROR:
         * Carry out = old bit 0.
         * Old Carry enters bit 31.
         */
        tcg_gen_andi_i32(carry, a, 1);

        tcg_gen_shri_i32(result, a, 1);

        tcg_gen_shli_i32(old_carry, old_carry, 31);

        tcg_gen_or_i32(result, result, old_carry);
        break;

    case 0b101:
        /*
         * ROL:
         * Carry out = old bit 31.
         * Old Carry enters bit 0.
         */
        tcg_gen_shri_i32(carry, a, 31);

        tcg_gen_shli_i32(result, a, 1);

        tcg_gen_or_i32(result, result, old_carry);
        break;

    default:
        g_assert_not_reached();
    }

    /*
     * Zero = result == 0.
     */
    tcg_gen_setcondi_i32(
        TCG_COND_EQ,
        zero,
        result,
        0
    );

    /*
     * Negative = result bit 31.
     */
    tcg_gen_shri_i32(negative, result, 31);

    /*
     * Provisional overflow:
     * V = result[31] XOR new Carry.
     */
    tcg_gen_xor_i32(overflow, negative, carry);

    /*
     * Assemble flags:
     * C = bit 0
     * Z = bit 1
     * V = bit 2
     * N = bit 3
     */
    tcg_gen_shli_i32(zero, zero, 1);
    tcg_gen_shli_i32(overflow, overflow, 2);
    tcg_gen_shli_i32(negative, negative, 3);

    tcg_gen_or_i32(flags, carry, zero);
    tcg_gen_or_i32(flags, flags, overflow);
    tcg_gen_or_i32(flags, flags, negative);

    /*
     * Update arithmetic flags.
     * Preserve extension-defined flags.
     */
    lthl_tcg_update_arith_flags(flags);

    /*
     * Store result.
     */
    lthl_tcg_set_reg(outreg, result);
}

/*
 * R-Type
 * Encoding:
 *
 * 000 NEGB CARRYIN aluop areg breg outreg
 *
 * tyoe: 3 bits
 * negb: 1 bit
 * carryin: 1 bit
 * aluop: 3 bits
 * areg: 8 bits
 * breg: 8 bits
 * outreg: 8 bits
 */
static bool lthl_translate_rtype(
    DisasContextBase *db,
    uint32_t insn
)
{
    unsigned negb = (insn >> 28) & 1;
    unsigned carryin = (insn >> 27) & 1;
    unsigned aluop = (insn >> 24) & 7;

    unsigned areg = (insn >> 16) & 0xff;
    unsigned breg = (insn >> 8) & 0xff;
    unsigned outreg = insn & 0xff;

    /*
     * Validate register indices.
     */
    if (areg >= LTHL_REG_COUNT ||
        breg >= LTHL_REG_COUNT ||
        outreg >= LTHL_REG_COUNT) {
        return false;
    }

    switch (aluop) {
    case 0b000:
        lthl_translate_add(
            areg,
            breg,
            outreg,
            negb,
            carryin
            );
        break;

    case 0b001:
    case 0b010:
    case 0b011:
        lthl_translate_logic(
            areg,
            breg,
            outreg,
            aluop
            );
        break;
    case 0b100:
    case 0b101:
        lthl_translate_rotate(
            areg,
            outreg,
            aluop
            );
        break;

    default:
        return false;
    }
    /*
     * Writing r31 changes control flow.
     */
    if (outreg == LTHL_REG_PC) {
        db->is_jmp = DISAS_LTHL_PC_WRITE;
    }

    return true;
}

/*
 * IMM_TYPE
 *
 * Encoding:
 *
 * 001 reg data
 *
 * type: 3 bits
 * reg:  5 bits
 * data: 24 bits
 */
static void lthl_translate_imm(
    DisasContextBase *db,
    uint32_t insn
)
{
    unsigned reg = (insn >> 24) & 0x1f;
    int32_t imm = (int32_t)(insn << 8) >> 8;

    lthl_tcg_set_reg(reg, tcg_constant_i32(imm));

    if (reg == LTHL_REG_PC) {
        db->is_jmp = DISAS_LTHL_PC_WRITE;
    }
}

static bool lthl_translate_memory(
    DisasContextBase *db,
    uint32_t insn,
    bool is_write
)
{

    DisasContext *ctx = container_of(
        db,
        DisasContext,
        base
        );
    unsigned mode = (insn >> 24) & 3;
    unsigned addr_reg = (insn >> 16) & 0xff;

    unsigned data_reg;

    TCGv_i32 addr;
    TCGv_i32 data;

    MemOp memop;

    /*
     * Decode data register.
     */
    if (is_write) {
        data_reg = (insn >> 8) & 0xff;
    } else {
        data_reg = insn & 0xff;
    }

    /*
     * Validate register indices.
     */
    if (addr_reg >= LTHL_REG_COUNT ||
        data_reg >= LTHL_REG_COUNT) {
        return false;
    }

    /*
     * Determine transfer size.
     */
    switch (mode) {
    case 0b00:
        memop = MO_LEUL;
        break;

    case 0b01:
        memop = MO_LEUW;
        break;

    case 0b10:
        memop = MO_UB;
        break;

    default:
        return false;
    }

    /*
     * Fetch memory address.
     */
    addr = lthl_tcg_get_reg(addr_reg);

    if (is_write) {
        /*
         * MEMWRITE
         */
        data = lthl_tcg_get_reg(data_reg);

        tcg_gen_qemu_st_i32(
            data,
            addr,
            ctx->mmu_idx,
            memop
        );
    } else {
        /*
         * MEMREAD:
         * Preserve destination bits outside the transfer width.
         */
        TCGv_i32 loaded = tcg_temp_new_i32();

        tcg_gen_qemu_ld_i32(
            loaded,
            addr,
            ctx->mmu_idx,
            memop
            );

        if (mode == 0b00) {
            /*
             * 32-bit read replaces the entire register.
             */
            lthl_tcg_set_reg(data_reg, loaded);
        } else {
            TCGv_i32 old_value = lthl_tcg_get_reg(data_reg);
            TCGv_i32 preserved = tcg_temp_new_i32();
            TCGv_i32 result = tcg_temp_new_i32();

            if (mode == 0b01) {
                /*
                 * 16-bit read:
                 * Preserve bits 31:16.
                 */
                tcg_gen_andi_i32(
                    preserved,
                    old_value,
                    0xFFFF0000u
                    );
            } else {
                /*
                 * 8-bit read:
                 * Preserve bits 31:8.
                 */
                tcg_gen_andi_i32(
                    preserved,
                    old_value,
                    0xFFFFFF00u
                    );
            }

            tcg_gen_or_i32(result, preserved, loaded);

            lthl_tcg_set_reg(data_reg, result);
        }
    }
    return true;
}

static bool lthl_translate_jmprel(
    DisasContextBase *db,
    uint32_t insn,
    uint32_t pc
)
{
    unsigned condition = (insn >> 24) & 0x1f;
    int32_t offset = (int16_t)(insn & 0xffff);

    uint32_t target = pc + (uint32_t)(offset);
    uint32_t next_pc = pc + 4;

    TCGv_i32 cond = tcg_temp_new_i32();
    TCGv_i32 new_pc = tcg_temp_new_i32();

    if (!lthl_tcg_jump_condition(condition, cond)) {
        return false;
    }

    /*
     * Default: continue to next instruction.
     */
    tcg_gen_movi_i32(new_pc, next_pc);

    /*
     * If condition is true, select jump target.
     */
    TCGv_i32 jump_pc = tcg_constant_i32(target);

    tcg_gen_movcond_i32(
        TCG_COND_NE,
        new_pc,
        cond,
        tcg_constant_i32(0),
        jump_pc,
        new_pc
    );

    tcg_gen_mov_i32(
        cpu_regs[LTHL_REG_PC],
        new_pc
    );

    db->is_jmp = DISAS_LTHL_PC_WRITE;

    return true;
}

static bool lthl_translate_jmpreg(
    DisasContextBase *db,
    uint32_t insn,
    uint32_t pc
)
{
    unsigned condition = (insn >> 24) & 0x1f;
    unsigned addrreg = (insn >> 16) & 0xff;

    if (addrreg >= LTHL_REG_COUNT) {
        return false;
    }

    TCGv_i32 cond = tcg_temp_new_i32();
    TCGv_i32 target = lthl_tcg_get_reg(addrreg);
    TCGv_i32 new_pc = tcg_temp_new_i32();

    if (!lthl_tcg_jump_condition(condition, cond)) {
        return false;
    }

    tcg_gen_movi_i32(new_pc, pc + 4);

    tcg_gen_movcond_i32(
        TCG_COND_NE,
        new_pc,
        cond,
        tcg_constant_i32(0),
        target,
        new_pc
    );

    tcg_gen_mov_i32(
        cpu_regs[LTHL_REG_PC],
        new_pc
    );

    db->is_jmp = DISAS_LTHL_PC_WRITE;

    return true;
}

static void lthl_translate_mtsr_flags(
    TCGv_i32 value
    )
{
    TCGv_i32 invalid = tcg_temp_new_i32();
    
    TCGLabel *valid = gen_new_label();
    
    /*
     * Check whether any reserved bits are set.
     */
    tcg_gen_andi_i32(
        invalid,
        value,
        ~LTHL_STATUS_WRITABLE_MASK
    );

    /*
     * Continue if all reserved bits are zero.
     */
    tcg_gen_brcondi_i32(
        TCG_COND_EQ,
        invalid,
        0,
        valid
    );

    /*
     * Invalid FLAGS write.
     */
    gen_helper_lthl_illegal_instruction(tcg_env);

    /*
     * The illegal-instruction helper must not return.
     */
    gen_set_label(valid);

    /*
     * Write FLAGS.
     */
    tcg_gen_st_i32(
        value,
        tcg_env,
        offsetof(CPULTHLState, flags)
    );
}

static bool lthl_translate_enteru(
    DisasContextBase *db,
    unsigned reg
)
{
    /*
     * Validate register index at translation time.
     */
    if (reg >= LTHL_REG_COUNT) {
        return false;
    }

    /*
     * Read target register.
     */
    TCGv_i32 target = lthl_tcg_get_reg(reg);

    /*
     * Runtime privilege check.
     */
    gen_helper_lthl_require_supervisor(tcg_env);

    /*
     * Runtime alignment check.
     */
    gen_helper_lthl_check_enteru_target(
        tcg_env,
        target
    );

    /*
     * Enter user mode.
     */
    tcg_gen_st_i32(
        tcg_constant_i32(LTHL_MODE_USER),
        tcg_env,
        offsetof(CPULTHLState, mode)
    );

    /*
     * Jump to target.
     */
    tcg_gen_mov_i32(
        cpu_regs[LTHL_REG_PC],
        target
    );

    /*
     * End translation block.
     */
    db->is_jmp = DISAS_LTHL_PC_WRITE;

    return true;
}

static bool lthl_translate_int(
    DisasContextBase *db,
    uint32_t insn
)
{
    unsigned vector = insn & 0xff;

    /*
     * Reserved bits must be zero.
     */
    if ((insn & 0x00ffff00u) != 0) {
        return false;
    }

    /*
     * Software interrupts return to the
     * instruction following INT.
     */
    uint32_t return_pc = (uint32_t)db->pc_next;

    gen_helper_lthl_int(
        tcg_env,
        tcg_constant_i32(vector),
        tcg_constant_i32(return_pc)
    );

    /*
     * The helper updates r31.
     *
     * Exit this translation block without
     * overwriting the new PC.
     */
    db->is_jmp = DISAS_LTHL_PC_WRITE;

    return true;
}

/*
 * EXT_INTERRUPT: IRET
 *
 * Encoding:
 *
 * 110 00101 000000000000000000000000
 */
static bool lthl_translate_iret(
    DisasContextBase *db,
    uint32_t insn
)
{
    /*
     * All payload bits are reserved.
     */
    if ((insn & 0x00ffffffu) != 0) {
        return false;
    }

    gen_helper_lthl_iret(tcg_env);

    /*
     * IRET updates r31 directly.
     *
     * Exit the translation block without
     * overwriting the restored PC.
     */
    db->is_jmp = DISAS_LTHL_PC_WRITE;

    return true;
}

/*
 * EXT_MMU: TLBFLUSH
 *
 * Encoding:
 * 110 00110 000000000000000000000000
 */
static bool lthl_translate_tlbflush(
    DisasContextBase *db,
    uint32_t insn
)
{
    /*
     * All payload bits are reserved.
     */
    if ((insn & 0x00ffffffu) != 0) {
        return false;
    }

    /*
     * Flush the processor's TLB.
     */
    gen_helper_lthl_tlbflush(tcg_env);

    return true;
}

/*
 * EXT1
 *
 * Encoding:
 *
 * 110 CMD PAYLOAD
 *
 * type: 3 bits
 * cmd: 5 bits
 * payload: 24 bits
 */
static bool lthl_translate_ext1(
    DisasContextBase *db,
    uint32_t insn
)
{
    unsigned cmd = (insn >> 24) & 0x1f;

    unsigned srid = (insn >> 16) & 0xff;
    unsigned reserved = (insn >> 8) & 0xff;
    unsigned reg = insn & 0xff;

    TCGv_i32 value;


    switch (cmd) {
    case LTHL_EXT_GET_SUPPORTED:
        /*
         * Validate general-purpose register.
         */
        if (reg >= LTHL_REG_COUNT) {
            return false;
        }

        /*
         * GET_SUPPORTED
         *
         * 110 00000 IGNORE(16) OUTREG(8)
         *
         * The middle 16 bits are ignored.
         */
        lthl_tcg_set_reg(
            reg,
            tcg_constant_i32(LTHL_SUPPORTED_EXTENSIONS)
        );

        return true;

    case LTHL_EXT_MFSR:
        /*
         * Validate general-purpose register.
         */
        if (reg >= LTHL_REG_COUNT) {
            return false;
        }

        /*
         * MFSR
         *
         * 110 00001 SRID(8) 00000000 OUTREG(8)
         */
        if (reserved != 0) {
            return false;
        }

        switch (srid) {
        case LTHL_SR_FLAGS:
            value = tcg_temp_new_i32();

            tcg_gen_ld_i32(
                value,
                tcg_env,
                offsetof(CPULTHLState, flags)
            );

            lthl_tcg_set_reg(reg, value);
            return true;

        case LTHL_SR_EXTENSIONS:
            lthl_tcg_set_reg(
                reg,
                tcg_constant_i32(LTHL_EXTENSION_STATUS)
            );

            return true;

        case LTHL_SR_ARCHID:
            /*
             * Provisional architecture identifier.
             * Replace with the finalized ARCHID value.
             */
            lthl_tcg_set_reg(
                reg,
                tcg_constant_i32(2)
                );

            return true;
        case LTHL_SR_MODE:
            /*
             * EXT_PRIV mode
             */
            value = tcg_temp_new_i32();
 
            tcg_gen_ld_i32(
                value,
                tcg_env,
                offsetof(CPULTHLState, mode)
                );
 
            lthl_tcg_set_reg(reg, value);
 
            return true;
        case LTHL_SR_ISP:
            gen_helper_lthl_require_supervisor(tcg_env);

            value = tcg_temp_new_i32();

            tcg_gen_ld_i32(
                value,
                tcg_env,
                offsetof(CPULTHLState, isp)
                );

            lthl_tcg_set_reg(reg, value);
            return true;
        case LTHL_SR_IVT:
            gen_helper_lthl_require_supervisor(tcg_env);

            value = tcg_temp_new_i32();

            tcg_gen_ld_i32(
                value,
                tcg_env,
                offsetof(CPULTHLState, ivt)
                );

            lthl_tcg_set_reg(reg, value);
            return true;
        case LTHL_SR_EPC:
            gen_helper_lthl_require_supervisor(tcg_env);

            value = tcg_temp_new_i32();

            tcg_gen_ld_i32(
                value,
                tcg_env,
                offsetof(CPULTHLState, epc)
                );

            lthl_tcg_set_reg(reg, value);
            return true;
        case LTHL_SR_EFLAGS:
            gen_helper_lthl_require_supervisor(tcg_env);

            value = tcg_temp_new_i32();

            tcg_gen_ld_i32(
                value,
                tcg_env,
                offsetof(CPULTHLState, eflags)
                );

            lthl_tcg_set_reg(reg, value);
            return true;
        case LTHL_SR_CAUSE:
            gen_helper_lthl_require_supervisor(tcg_env);

            value = tcg_temp_new_i32();

            tcg_gen_ld_i32(
                value,
                tcg_env,
                offsetof(CPULTHLState, cause)
                );

            lthl_tcg_set_reg(reg, value);
            return true;
        case LTHL_SR_MMU_CTRL:
            gen_helper_lthl_require_supervisor(tcg_env);

            value = tcg_temp_new_i32();

            tcg_gen_ld_i32(
                value,
                tcg_env,
                offsetof(CPULTHLState, mmu_ctrl)
                );

            lthl_tcg_set_reg(reg, value);
            return true;

        case LTHL_SR_MMU_ROOT:
            gen_helper_lthl_require_supervisor(tcg_env);

            value = tcg_temp_new_i32();

            tcg_gen_ld_i32(
                value,
                tcg_env,
                offsetof(CPULTHLState, mmu_root)
                );

            lthl_tcg_set_reg(reg, value);
            return true;

        case LTHL_SR_MMU_FAULT_ADDR:
            gen_helper_lthl_require_supervisor(tcg_env);

            value = tcg_temp_new_i32();

            tcg_gen_ld_i32(
                value,
                tcg_env,
                offsetof(CPULTHLState, mmu_fault_addr)
                );

            lthl_tcg_set_reg(reg, value);
            return true;

        case LTHL_SR_MMU_FAULT_INFO:
            gen_helper_lthl_require_supervisor(tcg_env);

            value = tcg_temp_new_i32();

            tcg_gen_ld_i32(
                value,
                tcg_env,
                offsetof(CPULTHLState, mmu_fault_info)
                );

            lthl_tcg_set_reg(reg, value);
            return true;
        default:
            return false;
        }

    case LTHL_EXT_MTSR:
        /*
         * MTSR
         *
         * 110 00010 SRID(8) 00000000 INREG(8)
         */
        /*
         * Validate general-purpose register.
         */
        if (reg >= LTHL_REG_COUNT) {
            return false;
        }

        if (reserved != 0) {
            return false;
        }

        switch (srid) {
        case LTHL_SR_FLAGS:
            gen_helper_lthl_require_supervisor(tcg_env);

            /*
             * Store the source register into FLAGS.
             *
             * Reject writes to reserved bits.
             */
            value = lthl_tcg_get_reg(reg);
            lthl_translate_mtsr_flags(value);
            return true;

            /*
             * Runtime validation is added below.
             */
            break;
        case LTHL_SR_ISP:
            gen_helper_lthl_require_supervisor(tcg_env);

            value = lthl_tcg_get_reg(reg);

            tcg_gen_st_i32(
                value,
                tcg_env,
                offsetof(CPULTHLState, isp)
                );

            tcg_gen_st8_i32(
                tcg_constant_i32(1),
                tcg_env,
                offsetof(CPULTHLState, isp_configured)
                );
            return true;
        case LTHL_SR_IVT:
            gen_helper_lthl_require_supervisor(tcg_env);

            value = lthl_tcg_get_reg(reg);

            tcg_gen_st_i32(
                value,
                tcg_env,
                offsetof(CPULTHLState, ivt)
                );

            tcg_gen_st8_i32(
                tcg_constant_i32(1),
                tcg_env,
                offsetof(CPULTHLState, ivt_configured)
                );

            return true;
        case LTHL_SR_EPC:
            /*
             * MTSR EPC, rN
             *
             * Updates the active interrupt frame's
             * saved return PC.
             */
            gen_helper_lthl_require_supervisor(tcg_env);

            value = lthl_tcg_get_reg(reg);

            gen_helper_lthl_write_epc(
                tcg_env,
                value
                );

            return true;
        case LTHL_SR_MMU_CTRL:
        case LTHL_SR_MMU_ROOT:
            gen_helper_lthl_require_supervisor(tcg_env);

            value = lthl_tcg_get_reg(reg);

            gen_helper_lthl_mmu_write(
                tcg_env,
                tcg_constant_i32(srid),
                value
                );

            return true;
        default:
            /*
             * ARCHID and EXTENSIONS are read-only.
             */
            return false;
        }
        return false;
    case LTHL_EXT_ENTERU:
        /*
         * ENTERU
         *
         * 110 00011 00000000 00000000 ADDRREG(8)
         */

        /*
         * Validate general-purpose register.
         */
        if (reg >= LTHL_REG_COUNT) {
            return false;
        }

        if ((insn & 0x00FFFF00u) != 0) {
            fprintf(stderr, "ENTERU: invalid reserved bits\n");
            return false;
        }

        return lthl_translate_enteru(db, reg);
    case LTHL_EXT_INT:
        return lthl_translate_int(db, insn);
    case LTHL_EXT_IRET:
        return lthl_translate_iret(db, insn);
    case LTHL_EXT_TLBFLUSH:
        return lthl_translate_tlbflush(db, insn);
    default:
        return false;
    }
}


/*
 * Translate one LTHL instruction.
 */
static void lthl_tr_translate_insn(
    DisasContextBase *db,
    CPUState *cs
)
{
    uint32_t insn;
    uint32_t type;
    uint32_t pc = db->pc_next;

    /*
     * Fetch a 32-bit little-endian instruction.
     */
    insn = translator_ldl(cpu_env(cs), db, pc);

    type = insn >> 29;

    /*
     * Advance to the following instruction.
     */
    db->pc_next = (uint32_t)(pc + 4);

    switch (type) {
    case 0b000:
        if (!lthl_translate_rtype(db, insn)) {
            goto illegal_instruction;
        }
        break;
    case 0b001:
        lthl_translate_imm(db, insn);
        break;
    case 0b010:
        if (!lthl_translate_memory(db, insn, false)) {
            goto illegal_instruction;
        }
        break;

    case 0b011:
        if (!lthl_translate_memory(db, insn, true)) {
            goto illegal_instruction;
        }
        break;
    case 0b100:
        if (!lthl_translate_jmprel(db, insn, pc)) {
            goto illegal_instruction;
        }
        break;
        
    case 0b101:
        if (!lthl_translate_jmpreg(db, insn, pc)) {
            goto illegal_instruction;
        }
        break;
    case 0b110:
        if (!lthl_translate_ext1(db, insn)) {
            goto illegal_instruction;
        }
        break;

    default:
        /*
         * Preserve the address of the
         * unsupported instruction.
         */
        goto illegal_instruction;
        break;
    }

    /*
     * For now, stop after every instruction.
     *
     * This simplifies PC handling while
     * developing the initial translator.
     */
    if (db->is_jmp == DISAS_NEXT) {
        db->is_jmp = DISAS_TOO_MANY;
    }
    return;
 illegal_instruction:
    tcg_gen_movi_i32(
        cpu_regs[LTHL_REG_PC],
        pc
        );
    
    /*
     * Generate a runtime helper call.
     */
    gen_helper_lthl_illegal_instruction(tcg_env);
    
    db->is_jmp = DISAS_NORETURN;
    
}

/*
 * Translation block end.
 */
static void lthl_tr_tb_stop(
    DisasContextBase *db,
    CPUState *cs
)
{
    switch (db->is_jmp) {
    case DISAS_TOO_MANY:
        tcg_gen_movi_i32(
            cpu_regs[LTHL_REG_PC],
            (uint32_t)db->pc_next
        );

        tcg_gen_exit_tb(NULL, 0);
        break;
    case DISAS_LTHL_PC_WRITE:
        tcg_gen_exit_tb(NULL, 0);
        break;
    case DISAS_NORETURN:
        break;

    default:
        g_assert_not_reached();
    }
}

/*
 * Translator callbacks.
 */
static const TranslatorOps lthl_tr_ops = {
    .init_disas_context = lthl_tr_init_disas_context,
    .tb_start = lthl_tr_tb_start,
    .insn_start = lthl_tr_insn_start,
    .translate_insn = lthl_tr_translate_insn,
    .tb_stop = lthl_tr_tb_stop,
};

/*
 * Entry point used by QEMU's TCG engine.
 */
void lthl_translate_code(
    CPUState *cs,
    TranslationBlock *tb,
    int *max_insns,
    vaddr pc,
    void *host_pc
)
{
    DisasContext dc = { 0 };

    translator_loop(
        cs,
        tb,
        max_insns,
        pc,
        host_pc,
        &lthl_tr_ops,
        &dc.base,
        TCG_TYPE_VA
    );
}
