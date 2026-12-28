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


/*
 * Architectural CPU state
 */
typedef struct CPUArchState {
    uint32_t regs[LTHL_REG_COUNT];

    uint32_t flags;
} CPULTHLState;

/*
 * QEMU CPU object
 */
struct ArchCPU {
    CPUState parent_obj;
    CPULTHLState env;
};

/*
 * Access architectural state
 */
static inline CPULTHLState *lthl_cpu_env(LTHLCPU *cpu)
{
    return &cpu->env;
}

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

#endif
