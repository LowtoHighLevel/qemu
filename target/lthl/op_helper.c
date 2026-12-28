#include "qemu/osdep.h"

#include "cpu.h"
#include "helper.h"

#include "accel/tcg/cpu-loop.h"
#include "exec/cpu-common.h"
#include "qemu/log.h"


void HELPER(lthl_illegal_instruction)(CPULTHLState *env)
{
    LTHLCPU *cpu = container_of(env, LTHLCPU, env);
    CPUState *cs = CPU(cpu);

    qemu_log_mask(
        LOG_GUEST_ERROR,
        "LTHL: illegal instruction at PC=0x%08x\n",
        env->regs[LTHL_REG_PC]
    );

    cs->halted = 1;
    cs->exception_index = EXCP_HLT;

    cpu_loop_exit(cs);
}
