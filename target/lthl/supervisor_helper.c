#include "qemu/osdep.h"

#include "cpu.h"
#include "helper.h"

#include "accel/tcg/cpu-loop.h"
#include "exec/cpu-common.h"
#include "qemu/log.h"


void HELPER(lthl_require_supervisor)(
    CPULTHLState *env
)
{
    LTHLCPU *cpu = container_of(
        env,
        LTHLCPU,
        env
    );

    CPUState *cs = CPU(cpu);

    /*
     * Supervisor mode is permitted.
     */
    if (env->mode == LTHL_MODE_SUPERVISOR) {
        return;
    }

    /*
     * Save the faulting instruction address.
     */
    uint32_t fault_pc = env->regs[LTHL_REG_PC];

    /*
     * Deliver privilege exception through IVT[1].
     */
    if (!lthl_interrupt_enter(
            env,
            LTHL_EXCP_PRIVILEGE,
            fault_pc
        )) {
        /*
         * Exception delivery failed.
         *
         * Double-fault handling is not implemented.
         */
        qemu_log_mask(
            LOG_GUEST_ERROR,
            "LTHL: privilege exception delivery failed "
            "PC=%08x IVT=%08x ISP=%08x IFP=%08x\n",
            fault_pc,
            env->ivt,
            env->isp,
            env->ifp
            );
        cs->halted = 1;
        cs->exception_index = EXCP_HLT;

        cpu_loop_exit(cs);
        g_assert_not_reached();
    }

    /*
     * Abort execution of the privileged instruction.
     *
     * The interrupt-entry function has already
     * updated r31 to the exception handler.
     */
    cpu_loop_exit(cs);
    g_assert_not_reached();
}


void HELPER(lthl_check_enteru_target)(
    CPULTHLState *env,
    uint32_t target
)
{
    if ((target & 0x3u) == 0) {
        return;
    }

    qemu_log_mask(
        LOG_GUEST_ERROR,
        "LTHL: misaligned ENTERU target 0x%08x at PC=0x%08x\n",
        target,
        env->regs[LTHL_REG_PC]
    );

    /*
     * Until EXT_INTERRUPT is implemented,
     * use the terminal illegal-instruction path.
     */
    HELPER(lthl_illegal_instruction)(env);
}
