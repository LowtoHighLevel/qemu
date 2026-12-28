/*
 * LTHLv2 instruction translation
 */

#include "qemu/osdep.h"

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
} DisasContext;

/*
 * Initialize TCG register mappings.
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
/*static TCGv_i32 lthl_tcg_get_reg(unsigned reg)
{
    if (reg == LTHL_REG_ZERO) {
        return tcg_constant_i32(0);
    }

    return cpu_regs[reg];
    }*/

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
    /* No additional translation state yet. */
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
    uint32_t imm = insn & 0x00ffffff;

    lthl_tcg_set_reg(reg, tcg_constant_i32(imm));

    if (reg == LTHL_REG_PC) {
        db->is_jmp = DISAS_LTHL_PC_WRITE;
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
