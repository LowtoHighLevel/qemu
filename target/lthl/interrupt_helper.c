#include "qemu/osdep.h"

#include "cpu.h"
#include "helper.h"

#include "qemu/bswap.h"
#include "qemu/log.h"

#include "accel/tcg/cpu-loop.h"
#include "exec/cpu-common.h"

#include "system/address-spaces.h"
#include "system/memory.h"

/*
 * Terminal fault until full exception handling
 * is implemented.
 */
static G_NORETURN void lthl_interrupt_fault(
    CPULTHLState *env,
    const char *reason
)
{
    LTHLCPU *cpu = container_of(env, LTHLCPU, env);
    CPUState *cs = CPU(cpu);

    qemu_log_mask(
        LOG_GUEST_ERROR,
        "LTHL: interrupt entry fault at PC=0x%08x: %s\n",
        env->regs[LTHL_REG_PC],
        reason
    );

    cs->halted = 1;
    cs->exception_index = EXCP_HLT;

    cpu_loop_exit(cs);
    g_assert_not_reached();
}

/*
 * EXT_INTERRUPT: Software interrupt entry.
 *
 * Initial implementation:
 * - Supervisor-origin software interrupts
 * - Physical IVT lookup
 * - Dedicated interrupt stack
 * - Linked interrupt frames
 */
void HELPER(lthl_int)(
    CPULTHLState *env,
    uint32_t vector,
    uint32_t return_pc
    )
{
    if (!lthl_interrupt_enter(env, vector, return_pc)) {
        lthl_interrupt_fault(
            env,
            "software interrupt entry failed"
            );
    }
}

/*
 * LTHLv2 EXT_INTERRUPT: IRET
 *
 * Restore the context saved by INT.
 *
 * The active frame is located at IFP.
 *
 * Nested interrupts are supported through
 * the previous-IFP field.
 */
void HELPER(lthl_iret)(CPULTHLState *env)
{
    uint8_t frame[LTHL_INT_FRAME_SIZE];
    uint8_t previous_frame[LTHL_INT_FRAME_SIZE];

    uint32_t return_pc;
    uint32_t saved_flags;
    uint32_t saved_mode;
    uint32_t previous_ifp;
    uint32_t previous_isp;

    uint32_t previous_epc = 0;
    uint32_t previous_eflags = 0;
    uint32_t previous_cause = 0;

    MemTxResult result;

    /*
     * 1. IRET is supervisor-only.
     */
    if (env->mode != LTHL_MODE_SUPERVISOR) {
        lthl_interrupt_fault(
            env,
            "IRET requires supervisor mode"
        );
        return;
    }

    /*
     * 2. Require an active interrupt frame.
     */
    if (env->ifp == 0) {
        lthl_interrupt_fault(
            env,
            "IRET without an active interrupt"
        );
        return;
    }

    /*
     * 3. Validate frame alignment and address range.
     */
    if ((env->ifp & 3u) != 0 ||
        env->ifp > UINT32_MAX - (LTHL_INT_FRAME_SIZE - 1u)) {
        lthl_interrupt_fault(
            env,
            "invalid active interrupt frame"
        );
        return;
    }

    /*
     * 4. Read the active interrupt frame.
     */
    result = address_space_read(
        &address_space_memory,
        (hwaddr)env->ifp,
        MEMTXATTRS_UNSPECIFIED,
        frame,
        sizeof(frame)
    );

    if (result != MEMTX_OK) {
        lthl_interrupt_fault(
            env,
            "failed to read active interrupt frame"
        );
        return;
    }

    /*
     * 5. Decode saved context.
     */
    return_pc = ldl_le_p(
        frame + LTHL_INT_FRAME_PC
    );

    saved_flags = ldl_le_p(
        frame + LTHL_INT_FRAME_FLAGS
    );

    saved_mode = ldl_le_p(
        frame + LTHL_INT_FRAME_MODE
    );

    previous_ifp = ldl_le_p(
        frame + LTHL_INT_FRAME_PREV_IFP
    );

    previous_isp = ldl_le_p(
        frame + LTHL_INT_FRAME_PREV_ISP
    );

    /*
     * 6. Validate restored state.
     */
    if ((return_pc & 3u) != 0) {
        lthl_interrupt_fault(
            env,
            "unaligned IRET return PC"
        );
        return;
    }

    if (saved_mode != LTHL_MODE_SUPERVISOR &&
        saved_mode != LTHL_MODE_USER) {
        lthl_interrupt_fault(
            env,
            "invalid saved privilege mode"
        );
        return;
    }

    if ((previous_isp & 3u) != 0) {
        lthl_interrupt_fault(
            env,
            "misaligned restored ISP"
        );
        return;
    }

    /*
     * 7. If another interrupt frame exists,
     *    read its active-state registers.
     */
    if (previous_ifp != 0) {
        if ((previous_ifp & 3u) != 0 ||
            previous_ifp >
                UINT32_MAX - (LTHL_INT_FRAME_SIZE - 1u)) {
            lthl_interrupt_fault(
                env,
                "invalid previous interrupt frame"
            );
            return;
        }

        result = address_space_read(
            &address_space_memory,
            (hwaddr)previous_ifp,
            MEMTXATTRS_UNSPECIFIED,
            previous_frame,
            sizeof(previous_frame)
        );

        if (result != MEMTX_OK) {
            lthl_interrupt_fault(
                env,
                "failed to read previous interrupt frame"
            );
            return;
        }

        previous_epc = ldl_le_p(
            previous_frame + LTHL_INT_FRAME_PC
        );

        previous_eflags = ldl_le_p(
            previous_frame + LTHL_INT_FRAME_FLAGS
        );

        previous_cause = ldl_le_p(
            previous_frame + LTHL_INT_FRAME_CAUSE
        );
    }

    /*
     * 8. Restore interrupt stack state.
     */
    env->isp = previous_isp;
    env->ifp = previous_ifp;

    /*
     * 9. Restore active-frame registers.
     */
    env->epc = previous_epc;
    env->eflags = previous_eflags;
    env->cause = previous_cause;

    /*
     * 10. Restore interrupted processor state.
     */
    env->flags = saved_flags;
    env->mode = saved_mode;

    /*
     * 11. Resume interrupted execution.
     */
    env->regs[31] = return_pc;
}

void HELPER(lthl_write_epc)(
    CPULTHLState *env,
    uint32_t value
)
{
    LTHLCPU *cpu = container_of(
        env,
        LTHLCPU,
        env
    );

    CPUState *cs = CPU(cpu);

    uint8_t data[4];
    MemTxResult result;

    /*
     * EPC can only be modified in supervisor mode.
     */
    if (env->mode != LTHL_MODE_SUPERVISOR) {
        HELPER(lthl_require_supervisor)(env);
        g_assert_not_reached();
    }

    /*
     * EPC represents the active interrupt frame.
     */
    if (env->ifp == 0) {
        cs->halted = 1;
        cs->exception_index = EXCP_HLT;

        cpu_loop_exit(cs);
        g_assert_not_reached();
    }

    /*
     * Instruction addresses must be aligned.
     */
    if ((value & 3u) != 0) {
        cs->halted = 1;
        cs->exception_index = EXCP_HLT;

        cpu_loop_exit(cs);
        g_assert_not_reached();
    }

    /*
     * Write the new return address into the
     * active interrupt frame.
     */
    stl_le_p(data, value);

    result = address_space_write(
        &address_space_memory,
        env->ifp,
        MEMTXATTRS_UNSPECIFIED,
        data,
        sizeof(data)
    );

    if (result != MEMTX_OK) {
        cs->halted = 1;
        cs->exception_index = EXCP_HLT;

        cpu_loop_exit(cs);
        g_assert_not_reached();
    }

    /*
     * Keep the active EPC register synchronized.
     */
    env->epc = value;
}
