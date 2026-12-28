/*
 * LTHLv2 machine implementation
 */
#include "qemu/osdep.h"
#include "qemu/bswap.h"
#include "qemu/units.h"

#include "hw/core/boards.h"
#include "hw/core/cpu.h"
#include "qapi/error.h"
#include "qom/object.h"
#include "system/address-spaces.h"
#include "system/memory.h"
#include "system/physmem.h"
#include "system/reset.h"

#define TYPE_LTHL_MACHINE MACHINE_TYPE_NAME("lthl")
#define TYPE_LTHL_CPU "lthl-cpu"

typedef struct LTHLMachineState {
    MachineState parent_obj;

    MemoryRegion ram;
    MemoryRegion reset_rom;
} LTHLMachineState;

OBJECT_DECLARE_SIMPLE_TYPE(LTHLMachineState, LTHL_MACHINE)


static void lthl_machine_cpu_reset(void *opaque)
{
    CPUState *cpu = opaque;

    cpu_reset(cpu);
}
/*
 * Initialize the LTHL virtual machine.
 */
static void lthl_machine_init(MachineState *machine)
{
    LTHLMachineState *s = LTHL_MACHINE(machine);
    CPUState *cpu;

    /*
     * Allocate RAM at physical address zero.
     */
    memory_region_init_ram(
        &s->ram,
        NULL,
        "lthl.ram",
        machine->ram_size,
        &error_fatal
   );
    memory_region_add_subregion(
        get_system_memory(),
        0,
        &s->ram
    );

    /*
     * Reset-vector ROM at the top of the
     * 32-bit physical address space.
     */
    memory_region_init_rom(
        &s->reset_rom,
        NULL,
        "lthl.reset-rom",
        4,
        &error_fatal
        );

    memory_region_add_subregion(
        get_system_memory(),
        0xFFFFFFFC,
        &s->reset_rom
        );

    uint8_t *reset_data =
    memory_region_get_ram_ptr(&s->reset_rom);

    stl_le_p(reset_data, 0x1000);

    /*
     * Create the LTHL CPU,
     */
    cpu = cpu_create(machine->cpu_type);
    qemu_register_reset(lthl_machine_cpu_reset, cpu);
}

/*
 * Configure the machine type.
 */
static void lthl_machine_class_init(
    ObjectClass *oc,
    const void *data
)
{
    MachineClass *mc = MACHINE_CLASS(oc);

    mc->desc = "LTHLv2 Virtual Machine";
    mc->init = lthl_machine_init;

    mc->default_ram_size = 16 * MiB;
    mc->default_cpus = 1;
    mc->min_cpus = 1;
    mc->max_cpus = 1;

    mc->default_cpu_type = TYPE_LTHL_CPU;
}

/*
 * Register the machine.
 */
static const TypeInfo lthl_machine_type_info = {
    .name = TYPE_LTHL_MACHINE,
    .parent = TYPE_MACHINE,

    .instance_size = sizeof(LTHLMachineState),

    .class_init = lthl_machine_class_init,
};

static void lthl_machine_register_types(void)
{
    type_register_static(&lthl_machine_type_info);
}

type_init(lthl_machine_register_types)
