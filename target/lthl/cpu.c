
#include "qemu/osdep.h"
#include "qemu/module.h"
#include "qemu/qemu-print.h"
#include "qemu/bswap.h"

#include "cpu.h"

#include "accel/tcg/cpu-ops.h"
#include "exec/cpu-common.h"
#include "exec/cputlb.h"
#include "exec/page-protection.h"
#include "exec/target_page.h"
#include "exec/translation-block.h"
#include "hw/core/cpu.h"
#include "hw/core/loader.h"
#include "hw/core/resettable.h"
#include "hw/core/sysemu-cpu-ops.h"
#include "qapi/error.h"
#include "qom/object.h"
#include "system/address-spaces.h"
#include "system/memory.h"


static bool lthl_cpu_has_work(const CPUState *cs)
{
    return false;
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

static TCGTBCPUState lthl_get_tb_cpu_state(
    CPUState *cs
)
{
    LTHLCPU *cpu = LTHL_CPU(cs);

    return (TCGTBCPUState) {
        .pc = cpu->env.regs[LTHL_REG_PC],
        .cs_base = 0,
        .flags = 0,
    };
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
    vaddr page_addr = addr & TARGET_PAGE_MASK;
    int prot = PAGE_READ | PAGE_WRITE | PAGE_EXEC;

    tlb_set_page(
        cs,
        page_addr,
        page_addr,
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

static int lthl_cpu_mmu_index(
    const CPUState *cs,
    bool ifetch
)
{
    return 0;
}

static bool lthl_cpu_exec_interrupt(
    CPUState *cs,
    int interrupt_request
)
{
    return false;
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

    if (lcc->parent_phases.hold) {
        lcc->parent_phases.hold(obj, type);
    }

    /*
     * Reset all architectural registers and flags.
     */
    memset(env->regs, 0, sizeof(env->regs));
    env->flags = 0;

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
}
static void lthl_cpu_initfn(Object *obj)
{
    LTHLCPU *cpu = LTHL_CPU(obj);
    CPULTHLState *env = &cpu->env;

    memset(env, 0, sizeof(*env));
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

static void lthl_cpu_register_types(void)
{
    type_register_static(&lthl_cpu_type_info);
}

type_init(lthl_cpu_register_types)

    
