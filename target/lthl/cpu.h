#ifndef QEMU_LTHL_CPU_H
#define QEMU_LTHL_CPU_H

#include "cpu-qom.h"
#include "exec/cpu-defs.h"
#define CPU_RESOLVING_TYPE TYPE_LTHL_CPU

#define LTHL_REG_COUNT 32

#define LTHL_REG_ZERO 0
#define LTHL_REG_SP   30
#define LTHL_REG_PC   31

/*
 * Processor flags
 */
#define LTHL_FLAG_CARRY    (1u << 0)
#define LTHL_FLAG_ZERO     (1u << 1)
#define LTHL_FLAG_OVERFLOW (1u << 2)
#define LTHL_FLAG_NEGATIVE (1u << 3)

#define LTHL_FLAG_IE       (1u << 4)

#define LTHL_FLAGS_ARITH_MASK    0x0000000Fu
#define LTHL_FLAGS_WRITABLE_MASK 0x0000000Fu
/*
 * EXT1 instruction commands.
 */
#define LTHL_EXT_GET_SUPPORTED 0x00

// STATUS
#define LTHL_EXT_MFSR          0x01
#define LTHL_EXT_MTSR          0x02

// PRIV
#define LTHL_EXT_ENTERU        0x03

// INTERRUPT
#define LTHL_EXT_INT           0x04
#define LTHL_EXT_IRET          0x05

// MMU
#define LTHL_EXT_TLBFLUSH 0x06
/*
 * EXT_PRIV
 */
#define LTHL_MODE_SUPERVISOR   0
#define LTHL_MODE_USER         1

/*
 * Supported ISA extensions.
 */
#define LTHL_EXTENSION_STATUS    (1u << 0)
#define LTHL_EXTENSION_PRIV      (1u << 1)
#define LTHL_EXTENSION_INTERRUPT (1u << 2)
#define LTHL_EXTENSION_MMU       (1u << 3)
/*
 * Special-purpose register identifiers.
 */

// flags
#define LTHL_SR_FLAGS       0x00

// archid
#define LTHL_SR_ARCHID      0x01

// extensions
#define LTHL_SR_EXTENSIONS  0x02

// EXT_PRIV
#define LTHL_SR_MODE        0x03

// EXT_INTERRUPT
#define LTHL_SR_ISP         0x04
#define LTHL_SR_IVT         0x06
#define LTHL_SR_EPC         0x07
#define LTHL_SR_EFLAGS      0x08
#define LTHL_SR_CAUSE       0x09

// EXT_MMU
#define LTHL_SR_MMU_CTRL       0x0A
#define LTHL_SR_MMU_ROOT       0x0B
#define LTHL_SR_MMU_FAULT_ADDR 0x0C
#define LTHL_SR_MMU_FAULT_INFO 0x0D

/*
 * Writable flags supported by EXT_STATUS.
 */
#define LTHL_STATUS_WRITABLE_MASK 0x0000001Fu

#define LTHL_SUPPORTED_EXTENSIONS \
    (LTHL_EXTENSION_STATUS | LTHL_EXTENSION_PRIV | LTHL_EXTENSION_INTERRUPT)

#define LTHL_INT_FRAME_SIZE 24u

#define LTHL_EXTERNAL_IRQ_COUNT 32
/*
 * LTHLv2 interrupt frame layout.
 *
 * All fields are 32-bit little-endian values.
 */
#define LTHL_INT_FRAME_PC        0u
#define LTHL_INT_FRAME_FLAGS     4u
#define LTHL_INT_FRAME_MODE      8u
#define LTHL_INT_FRAME_CAUSE     12u
#define LTHL_INT_FRAME_PREV_IFP  16u
#define LTHL_INT_FRAME_PREV_ISP  20u


/*
 * EXCEPTIOMS
 */
#define LTHL_EXCP_PRIVILEGE  1u
#define LTHL_EXCP_MMU 2u


// EXT_MMU
#define LTHL_PAGE_SHIFT 12u
#define LTHL_PAGE_SIZE  4096u
#define LTHL_PAGE_MASK  0xFFFFF000u

#define LTHL_MMU_ENABLE 0x00000001u

#define LTHL_PTE_VALID 0x01u
#define LTHL_PTE_USER  0x02u
#define LTHL_PTE_READ  0x04u
#define LTHL_PTE_WRITE 0x08u
#define LTHL_PTE_EXEC  0x10u

#define LTHL_MMU_FAULT_UNMAPPED   1u
#define LTHL_MMU_FAULT_PERMISSION 2u
#define LTHL_MMU_FAULT_TABLE      3u

#define LTHL_MMU_ACCESS_READ  0u
#define LTHL_MMU_ACCESS_WRITE 1u
#define LTHL_MMU_ACCESS_EXEC  2u

#define LTHL_MMU_SUPERVISOR 0
#define LTHL_MMU_USER       1

/*
 * Valid permission bits for level-2 entries.
 */
#define LTHL_PTE_PERMISSIONS \
    (LTHL_PTE_USER | \
     LTHL_PTE_READ | \
     LTHL_PTE_WRITE | \
     LTHL_PTE_EXEC)

/*
 * Bits permitted in a level-1 entry.
 */
#define LTHL_PTE_L1_ALLOWED \
    (LTHL_PAGE_MASK | LTHL_PTE_VALID)

/*
 * Bits permitted in a level-2 entry.
 */
#define LTHL_PTE_L2_ALLOWED \
    (LTHL_PAGE_MASK | \
     LTHL_PTE_VALID | \
     LTHL_PTE_PERMISSIONS)
/*
 * Architectural CPU state
 */
typedef struct CPUArchState {
    uint32_t regs[LTHL_REG_COUNT];

    uint32_t flags;

    /* EXT_PRIV*/
    uint32_t mode;

    /* EXT_INTERRUPT */
    uint32_t ivt;
    uint32_t isp;
    uint32_t ifp;
 
    uint32_t epc;
    uint32_t eflags;
    uint32_t cause;

    bool ivt_configured;
    bool isp_configured;
    uint32_t exception_depth;
    uint32_t exception_frame;

    bool external_irq_level;
    /*
     * EXT_MMU architectural state.
     */
    uint32_t mmu_ctrl;
    uint32_t mmu_root;

    uint32_t mmu_fault_addr;
    uint32_t mmu_fault_info;
} CPULTHLState;

/*
 * QEMU CPU object
 */
struct ArchCPU {
    CPUState parent_obj;
    CPULTHLState env;

    bool irq_level;
};

/*
 * Access architectural state
 */
static inline CPULTHLState *lthl_cpu_env(LTHLCPU *cpu)
{
    return &cpu->env;
}

bool lthl_mmu_translate(
    CPULTHLState *env,
    uint32_t vaddr,
    uint32_t *paddr,
    uint32_t *permissions,
    uint32_t *fault_reason
);

/*
 * Read register
 */
static inline uint32_t lthl_get_reg(
    CPULTHLState *env,
    unsigned reg
)
{
    g_assert(reg < LTHL_REG_COUNT);
    
    if (reg == LTHL_REG_ZERO) {
        return 0;
    }

    return env->regs[reg];
}

/*
 * Write register
 */
static inline void lthl_set_reg(
    CPULTHLState *env,
    unsigned reg,
    uint32_t value
)
{

    g_assert(reg < LTHL_REG_COUNT);
    
    if (reg == LTHL_REG_ZERO) {
        return;
    }

    env->regs[reg] = value;
}

/*
 * Read instruction pointer
 */
static inline uint32_t lthl_get_pc(CPULTHLState *env)
{
    return env->regs[LTHL_REG_PC];
}

/*
 * Write instruction pointer
 */
static inline void lthl_set_pc(
    CPULTHLState *env,
    uint32_t pc
)
{
    env->regs[LTHL_REG_PC] = pc;
}

void lthl_translate_init(void);

void lthl_translate_code(
    CPUState *cs,
    TranslationBlock *tb,
    int *max_insns,
    vaddr pc,
    void *host_pc
);

bool lthl_interrupt_enter(
    CPULTHLState *env,
    uint32_t vector,
    uint32_t return_pc
);
#endif
