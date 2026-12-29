
#include "qemu/osdep.h"
#include "qemu/module.h"
#include "qemu/qemu-print.h"
#include "qemu/bswap.h"
#include "qemu/log.h"

#include "cpu.h"

#include "accel/tcg/cpu-ops.h"
#include "accel/tcg/cpu-loop.h"
#include "exec/cpu-common.h"
#include "exec/cpu-interrupt.h"
#include "exec/cputlb.h"
#include "exec/page-protection.h"
#include "exec/target_page.h"
#include "exec/translation-block.h"
#include "hw/core/cpu.h"
#include "hw/core/loader.h"
#include "hw/core/resettable.h"
#include "hw/core/sysemu-cpu-ops.h"
#include "hw/core/irq.h"
#include "hw/core/qdev.h"
#include "qapi/error.h"
#include "qom/object.h"
#include "system/address-spaces.h"
#include "system/memory.h"


static bool lthl_cpu_has_work(const CPUState *cs)
{
    return (cs->interrupt_request & CPU_INTERRUPT_HARD) != 0;
}

static const struct SysemuCPUOps lthl_sysemu_ops = {
    .has_work = lthl_cpu_has_work,
};

static void lthl_cpu_realizefn(
    DeviceState *dev,
    Error **errp
)
{
    CPUState *cs = CPU(dev);
    LTHLCPUClass *lcc = LTHL_CPU_GET_CLASS(dev);

    // init address space
    cpu_address_space_init(
        cs,
        0,
        "lthl",
        get_system_memory()
    );
    
    /*
     * Initialize accelerator-specific CPU state,
     * GDB registration, CPU list, and migration state.
     */
    if (!cpu_common_realize(cs, errp)) {
        return;
    }
 
    /*
     * Complete generic device realization.
     */
    lcc->parent_realize(dev, errp);

    if (*errp) {
        return;
    }

    qemu_init_vcpu(cs);
}

static int lthl_cpu_mmu_index(
    const CPUState *cs,
    bool ifetch
)
{
    const LTHLCPU *cpu = LTHL_CPU(cs);

    return cpu->env.mode == LTHL_MODE_USER
        ? LTHL_MMU_USER
        : LTHL_MMU_SUPERVISOR;
}
static TCGTBCPUState lthl_get_tb_cpu_state(
    CPUState *cs
)
{
    LTHLCPU *cpu = LTHL_CPU(cs);

    return (TCGTBCPUState) {
        .pc = cpu->env.regs[LTHL_REG_PC],
        .cs_base = 0,
        .flags = cpu->env.mode == LTHL_MODE_USER
        ? LTHL_MMU_USER
        : LTHL_MMU_SUPERVISOR,
    };
}

static void G_NORETURN lthl_mmu_raise_fault(
    CPUState *cs,
    CPULTHLState *env,
    uint32_t fault_addr,
    uint32_t fault_info,
    uint32_t fault_pc
)
{
    env->mmu_fault_addr = fault_addr;
    env->mmu_fault_info = fault_info;
    
    /*
     * Deliver MMU exception through IVT[2].
     *
     * Unlike software INT, save the faulting PC
     * so IRET retries the instruction.
     */
  bool entered = lthl_interrupt_enter(
    env,
    LTHL_EXCP_MMU,
    fault_pc
);

  if (!entered) {
      cs->halted = 1;
      cs->exception_index = EXCP_HLT;

      cpu_loop_exit(cs);
      g_assert_not_reached();
  }

  cpu_loop_exit(cs);
  g_assert_not_reached();
}

static bool lthl_cpu_tlb_fill(
    CPUState *cs,
    vaddr addr,
    int size,
    MMUAccessType access_type,
    int mmu_idx,
    bool probe,
    uintptr_t retaddr
)
{
    LTHLCPU *cpu = LTHL_CPU(cs);
    CPULTHLState *env = &cpu->env;

    uint32_t vpage = (uint32_t)addr & TARGET_PAGE_MASK;
    uint32_t paddr;
    uint32_t permissions;

    int prot = 0;
    uint32_t fault_access;
    uint32_t fault_reason = 0;

    switch (access_type) {
    case MMU_DATA_LOAD:
        fault_access = LTHL_MMU_ACCESS_READ;
        break;

    case MMU_DATA_STORE:
        fault_access = LTHL_MMU_ACCESS_WRITE;
        break;

    case MMU_INST_FETCH:
        fault_access = LTHL_MMU_ACCESS_EXEC;
        break;

    default:
        g_assert_not_reached();
    }

    /*
     * Translate the virtual page address.
     *
     * When the MMU is disabled, the walker
     * returns an identity mapping.
     */
    if (!lthl_mmu_translate(
            env,
            vpage,
            &paddr,
            &permissions,
            &fault_reason
            )) {
        if (probe) {
            return false;
        }

        /*
         * Log the translation failure before
         * delivering the MMU exception.
         */
        qemu_log_mask(
            LOG_GUEST_ERROR,
            "LTHL MMU: translation fault "
            "VA=%08x REASON=%u ACCESS=%u\n",
            (uint32_t)addr,
            fault_reason,
            fault_access
            );

        /*
         * Restore faulting instruction state.
         *
         * Use the cpu_restore_state() signature
         * provided by your QEMU checkout.
         */
        if (retaddr != 0) {
            cpu_restore_state(cs, retaddr);
        }

        uint32_t fault_pc = env->regs[LTHL_REG_PC];

        uint32_t info =
            fault_reason |
            (fault_access << 8);

        lthl_mmu_raise_fault(
            cs,
            env,
            (uint32_t)addr,
            info,
            fault_pc
            );
    }

    /*
     * Convert LTHLv2 page permissions into
     * QEMU TLB permissions.
     */
    if (permissions & LTHL_PTE_READ) {
        prot |= PAGE_READ;
    }

    if (permissions & LTHL_PTE_WRITE) {
        prot |= PAGE_WRITE;
    }

    if (permissions & LTHL_PTE_EXEC) {
        prot |= PAGE_EXEC;
    }

    /*
     * MMU disabled: preserve the original
     * unrestricted physical-address behavior.
     */
    if (!(env->mmu_ctrl & LTHL_MMU_ENABLE)) {
        prot = PAGE_READ | PAGE_WRITE | PAGE_EXEC;
    }

    /*
     * Enforce supervisor-only pages.
     */
    if ((env->mmu_ctrl & LTHL_MMU_ENABLE) &&
        mmu_idx == LTHL_MMU_USER &&
        !(permissions & LTHL_PTE_USER)) {

        if (probe) {
            return false;
        }

        
    if (probe) {
        return false;
    }

    qemu_log_mask(
        LOG_GUEST_ERROR,
        "LTHL MMU: user access denied VA=%08x\n",
        (uint32_t)addr
        );

    /*
     * Restore the faulting instruction PC.
     */
    if (retaddr != 0) {
        cpu_restore_state(cs, retaddr);
    }

    uint32_t fault_pc = env->regs[LTHL_REG_PC];

    uint32_t info =
        LTHL_MMU_FAULT_PERMISSION |
        (fault_access << 8);

    lthl_mmu_raise_fault(
        cs,
        env,
        (uint32_t)addr,
        info,
        fault_pc
        );
    }

    /*
     * Check the requested access.
     */
    bool allowed;

    switch (access_type) {
    case MMU_INST_FETCH:
        allowed = (prot & PAGE_EXEC) != 0;
        break;

    case MMU_DATA_LOAD:
        allowed = (prot & PAGE_READ) != 0;
        break;

    case MMU_DATA_STORE:
        allowed = (prot & PAGE_WRITE) != 0;
        break;

    default:
        allowed = false;
        break;
    }

    if (!allowed) {
        if (probe) {
            return false;
        }

        if (retaddr != 0) {
            cpu_restore_state(cs, retaddr);
        }

        uint32_t fault_pc = env->regs[LTHL_REG_PC];

        uint32_t info =
            LTHL_MMU_FAULT_PERMISSION |
            (fault_access << 8);

        lthl_mmu_raise_fault(
            cs,
            env,
            (uint32_t)addr,
            info,
            fault_pc
            );
    }
    qemu_log_mask(
        LOG_GUEST_ERROR,
        "LTHL MMU: VA=%08x PA=%08x PROT=%x ENABLED=%u\n",
        vpage,
        paddr,
        prot,
        !!(env->mmu_ctrl & LTHL_MMU_ENABLE)
        );

    /*
     * Install the translated mapping.
     */
    tlb_set_page(
        cs,
        vpage,
        paddr & TARGET_PAGE_MASK,
        prot,
        mmu_idx,
        TARGET_PAGE_SIZE
    );

    return true;
}

static void lthl_cpu_synchronize_from_tb(
    CPUState *cs,
    const TranslationBlock *tb
)
{
    LTHLCPU *cpu = LTHL_CPU(cs);

    cpu->env.regs[LTHL_REG_PC] = (uint32_t)tb->pc;
}

static void lthl_restore_state_to_opc(
    CPUState *cs,
    const TranslationBlock *tb,
    const uint64_t *data
)
{
    LTHLCPU *cpu = LTHL_CPU(cs);

    cpu->env.regs[LTHL_REG_PC] = (uint32_t)data[0];
}



   
static bool lthl_cpu_exec_interrupt(
    CPUState *cs,
    int interrupt_request
)
{
    LTHLCPU *cpu = LTHL_CPU(cs);
    CPULTHLState *env = &cpu->env;

    /*
     * No hardware interrupt pending.
     */
    if (!(interrupt_request & CPU_INTERRUPT_HARD)) {
        return false;
    }

    /*
     * Hardware interrupts are maskable.
     */
    if (!(env->flags & LTHL_FLAG_IE)) {
        return false;
    }

    /*
     * Deliver hardware interrupt vector 64.
     *
     * Hardware interrupts save the current PC.
     */
    if (!lthl_interrupt_enter(
            env,
            64,
            env->regs[31]
        )) {
        /*
         * Do not acknowledge a failed delivery.
         *
         * Architectural fault handling is still
         * needed for a complete implementation.
         */
        return false;
    }
/*
 * Preserve the pending request while the external
 * IRQ line remains asserted.
 *
 * The INT entry helper has already cleared IE,
 * preventing immediate recursive delivery.
 */
    if (!cpu->irq_level) {
        cpu_reset_interrupt(cs, CPU_INTERRUPT_HARD);
    }

    return true;
}

static const TCGCPUOps lthl_tcg_ops = {
    .initialize = lthl_translate_init,
    .translate_code = lthl_translate_code,
    .get_tb_cpu_state = lthl_get_tb_cpu_state,

    .synchronize_from_tb = lthl_cpu_synchronize_from_tb,
    .restore_state_to_opc = lthl_restore_state_to_opc,

    .mmu_index = lthl_cpu_mmu_index,
    .tlb_fill = lthl_cpu_tlb_fill,
    .cpu_exec_interrupt = lthl_cpu_exec_interrupt,
    .cpu_exec_reset = cpu_reset,
    .pointer_wrap = cpu_pointer_wrap_uint32,

};

static void lthl_cpu_set_pc(CPUState *cs, vaddr value)
{
    LTHLCPU *cpu = LTHL_CPU(cs);
    CPULTHLState *env = &cpu->env;

    env->regs[LTHL_REG_PC] = (uint32_t)value;
}

static vaddr lthl_cpu_get_pc(CPUState *cs)
{
    LTHLCPU *cpu = LTHL_CPU(cs);
    CPULTHLState *env = &cpu->env;

    return env->regs[LTHL_REG_PC];
}

static void lthl_cpu_reset_hold(Object *obj, ResetType type)
{
    LTHLCPU *cpu = LTHL_CPU(obj);
    LTHLCPUClass *lcc = LTHL_CPU_GET_CLASS(obj);
    CPULTHLState *env = &cpu->env;

    uint8_t reset_vector[4];
    MemTxResult result;

    result = address_space_read(
        &address_space_memory,
        0xFFFFFFFCULL,
        MEMTXATTRS_UNSPECIFIED,
        reset_vector,
        sizeof(reset_vector)
    );

    if (lcc->parent_phases.hold) {
        lcc->parent_phases.hold(obj, type);
    }

    result = address_space_read(
        &address_space_memory,
        0xFFFFFFFCULL,
        MEMTXATTRS_UNSPECIFIED,
        reset_vector,
        sizeof(reset_vector)
    );

    /*
     * Reset all architectural registers and flags.
     */
    memset(env->regs, 0, sizeof(env->regs));
    env->flags = 0;

    // EXT_PRIV
    env->mode = LTHL_MODE_SUPERVISOR;

    /*
     * EXT_MMU reset state.
     *
     * Translation is disabled at reset.
     */
    env->mmu_ctrl = 0;
    env->mmu_root = 0;

    env->mmu_fault_addr = 0;
    env->mmu_fault_info = 0;

    // EXT_INTERRUPT
    env->ivt = 0;
    env->isp = 0;
    env->ifp = 0;

    env->epc = 0;
    env->eflags = 0;
    env->cause = 0;
    
    env->ivt_configured = false;
    env->isp_configured = false;

    cpu->irq_level = false;
    cpu_reset_interrupt(CPU(cpu), CPU_INTERRUPT_HARD);

    
    
    /*
     * Read the reset vector from the final
     * four bytes of physical memory.
     */
    result = address_space_read(
        &address_space_memory,
        0xFFFFFFFCULL,
        MEMTXATTRS_UNSPECIFIED,
        reset_vector,
        sizeof(reset_vector)
    );
    
    if (result == MEMTX_OK) {
        env->regs[LTHL_REG_PC] = ldl_le_p(reset_vector);
    }
}

static void lthl_cpu_dump_state(
    CPUState *cs,
    FILE *f,
    int flags
)
{
    LTHLCPU *cpu = LTHL_CPU(cs);
    CPULTHLState *env = &cpu->env;

    for (int i = 0; i < LTHL_REG_COUNT; i++) {
        qemu_fprintf(
            f,
            "r%-2d: %08x ",
            i,
            lthl_get_reg(env, i)
        );

        if ((i + 1) % 4 == 0) {
            qemu_fprintf(f, "\n");
        }
    }

    qemu_fprintf(f, "FLAGS: %08x\n", env->flags);
    qemu_fprintf(
    f,
    "MODE: %s\n",
    env->mode == LTHL_MODE_SUPERVISOR
        ? "Supervisor"
        : "User"
);
    qemu_fprintf(
    f,
    "ISP: %08x IVT: %08x IFP: %08x\n",
    env->isp,
    env->ivt,
    env->ifp
);

    qemu_fprintf(
    f,
    "EPC: %08x EFLAGS: %08x CAUSE: %08x\n",
    env->epc,
    env->eflags,
    env->cause
);


}


static void lthl_cpu_set_irq(
    void *opaque,
    int irq,
    int level
)
{
    LTHLCPU *cpu = opaque;
    CPUState *cs = CPU(cpu);

    if (irq != 0) {
        return;
    }

    cpu->irq_level = level != 0;

    if (cpu->irq_level) {
        cpu_interrupt(cs, CPU_INTERRUPT_HARD);
    } else {
        cpu_reset_interrupt(cs, CPU_INTERRUPT_HARD);
    }
}

static void lthl_cpu_initfn(Object *obj)
{
    LTHLCPU *cpu = LTHL_CPU(obj);
    CPULTHLState *env = &cpu->env;

    memset(env, 0, sizeof(*env));

    qdev_init_gpio_in(
        DEVICE(obj),
        lthl_cpu_set_irq,
        1
        );
}

static void lthl_cpu_class_init(
    ObjectClass *oc,
    const void *data
)
{
    DeviceClass *dc = DEVICE_CLASS(oc);
    CPUClass *cc = CPU_CLASS(oc);
    LTHLCPUClass *lcc = LTHL_CPU_CLASS(oc);

    ResettableClass *rc = RESETTABLE_CLASS(oc);

    device_class_set_parent_realize(
        dc,
        lthl_cpu_realizefn,
        &lcc->parent_realize
    );
    resettable_class_set_parent_phases(
        rc,
        NULL,
        lthl_cpu_reset_hold,
        NULL,
        &lcc->parent_phases
        );
    
    cc->set_pc = lthl_cpu_set_pc;
    cc->get_pc = lthl_cpu_get_pc;
    cc->dump_state = lthl_cpu_dump_state;
 
    cc->sysemu_ops = &lthl_sysemu_ops;
    cc->tcg_ops = &lthl_tcg_ops;
}

static const TypeInfo lthl_cpu_type_info = {
    .name = TYPE_LTHL_CPU,
    .parent = TYPE_CPU,

    .instance_size = sizeof(LTHLCPU),
    .instance_align = __alignof__(LTHLCPU),

    .instance_init = lthl_cpu_initfn,

    .class_size = sizeof(LTHLCPUClass),
    .class_init = lthl_cpu_class_init,
};

bool lthl_interrupt_enter(
    CPULTHLState *env,
    uint32_t vector,
    uint32_t return_pc
    )
{
    uint8_t handler_bytes[4];
    uint8_t frame[LTHL_INT_FRAME_SIZE];

    uint32_t handler;
    uint32_t old_isp;
    uint32_t new_ifp;

    uint64_t vector_address;

    MemTxResult result;

    /*
     * Software interrupts may originate from either
     * supervisor mode or user mode.
     *
     * Reject invalid privilege states.
     */
    if (env->mode != LTHL_MODE_SUPERVISOR &&
        env->mode != LTHL_MODE_USER) {
        return false;
    }

    /*
     * Validate configuration.
     */
    if (!env->ivt_configured ||
        !env->isp_configured) {
        return false;
    }

    if (vector >= 256) {
        return false;
    }

    if ((env->ivt & 3u) != 0 ||
        (env->isp & 3u) != 0) {
        return false;
    }

    /*
     * Resolve handler through the physical IVT.
     */
    vector_address =
        (uint64_t)env->ivt + ((uint64_t)vector * 4);

    if (vector_address > UINT32_MAX - 3u) {
        return false;
    }

    result = address_space_read(
        &address_space_memory,
        vector_address,
        MEMTXATTRS_UNSPECIFIED,
        handler_bytes,
        sizeof(handler_bytes)
        );

    if (result != MEMTX_OK) {
        return false;
    }

    handler = ldl_le_p(handler_bytes);

    if ((handler & 3u) != 0) {
        return false;
    }

    /*
     * Calculate the new frame location.
     */
    old_isp = env->isp;

    if (old_isp < LTHL_INT_FRAME_SIZE) {
        return false;
    }

    new_ifp = old_isp - LTHL_INT_FRAME_SIZE;

    /*
     * Reserve zero as the no-active-frame
     * sentinel.
     */
    if (new_ifp == 0) {
        return false;
    }

    /*
     * Construct the interrupt frame.
     */
    stl_le_p(frame + 0, return_pc);
    stl_le_p(frame + 4, env->flags);
    stl_le_p(frame + 8, env->mode);
    stl_le_p(frame + 12, vector);
    stl_le_p(frame + 16, env->ifp);
    stl_le_p(frame + 20, old_isp);

    /*
     * Save the frame into guest physical RAM.
     */
    result = address_space_write(
        &address_space_memory,
        new_ifp,
        MEMTXATTRS_UNSPECIFIED,
        frame,
        sizeof(frame)
        );

    if (result != MEMTX_OK) {
        return false;
    }

    /*
     * Commit the architectural state only
     * after the frame write succeeds.
     */
    env->isp = new_ifp;
    env->ifp = new_ifp;

    env->epc = return_pc;
    env->eflags = env->flags;
    env->cause = vector;

    /*
     * Enter supervisor mode.
     */
    env->mode = LTHL_MODE_SUPERVISOR;

    /*
     * Disable maskable external interrupts.
     */
    env->flags &= ~LTHL_FLAG_IE;

    /*
     * Transfer execution to the handler.
     */
    env->regs[LTHL_REG_PC] = handler;
    return true;

}

static void lthl_cpu_register_types(void)
{
    type_register_static(&lthl_cpu_type_info);
}

type_init(lthl_cpu_register_types)


