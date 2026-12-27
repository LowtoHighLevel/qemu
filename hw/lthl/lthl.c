/*
 * LTHLv2 machine implementation
 */

#include "qemu/osdep.h"
#include "qemu/units.h"
#include "qapi/error.h"

#include "system/address-spaces.h"
#include "hw/core/boards.h"
#include "hw/core/cpu.h"
#include "system/memory.h"
#include "system/physmem.h"

#include "qom/object.h"

#define TYPE_LTHL_MACHINE MACHINE_TYPE_NAME("lthl")
#define TYPE_LTHL_CPU "lthl-cpu"

typedef struct LTHLMachineState {
    MachineState parent_obj;

    MemoryRegion ram;
} LTHLMachineState;

OBJECT_DECLARE_SIMPLE_TYPE(LTHLMachineState, LTHL_MACHINE)

/*
 * Initialize the LTHL virtual machine.
 */
static void lthl_machine_init(MachineState *machine)
{
    LTHLMachineState *s = LTHL_MACHINE(machine);
    Object *cpu;

    /*
     * Allocate RAM at physical address zero.
     */
    memory_region_init_ram(
        &s->ram,
        OBJECT(machine),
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
     * Create the LTHL CPU.
     */
    cpu = object_new(TYPE_LTHL_CPU);

    object_property_add_child(
        OBJECT(machine),
        "cpu",
        cpu
    );

    object_unref(cpu);

    /*
     * Realize the CPU.
     */
    qdev_realize(
        DEVICE(cpu),
        NULL,
        &error_fatal
    );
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
