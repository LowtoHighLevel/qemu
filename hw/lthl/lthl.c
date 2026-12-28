/*
 * LTHLv2 machine implementation
 */
#include "qemu/osdep.h"
#include "qemu/bswap.h"
#include "qemu/error-report.h"
#include "qemu/units.h"

#include "hw/core/boards.h"
#include "hw/core/cpu.h"
#include "hw/char/serial-mm.h"
#include "qapi/error.h"
#include "qom/object.h"
#include "system/address-spaces.h"
#include "system/memory.h"
#include "system/physmem.h"
#include "system/reset.h"
#include "system/system.h"
#define TYPE_LTHL_MACHINE MACHINE_TYPE_NAME("lthl")
#define TYPE_LTHL_CPU "lthl-cpu"

#define LTHL_RAM_BASE       0x00000000ULL
#define LTHL_RAM_MAX_SIZE   0xF0000000ULL

#define LTHL_MMIO_BASE      0xF0000000ULL
#define LTHL_MMIO_SIZE      0x0FE00000ULL

#define LTHL_UART0_BASE     0xF0000000ULL

#define LTHL_ROM_BASE       0xFFE00000ULL
#define LTHL_ROM_SIZE       0x00200000ULL

#define LTHL_RESET_VECTOR   0xFFFFFFFCULL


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
    gchar *firmware_data = NULL;
    gsize firmware_size = 0;
    GError *firmware_error = NULL;
    uint8_t *rom_data;

    /*
     * Validate RAM size.
     */
    if (machine->ram_size > LTHL_RAM_MAX_SIZE) {
        error_report(
            "LTHL RAM exceeds maximum size of 0x%" PRIx64 " bytes",
            (uint64_t)LTHL_RAM_MAX_SIZE
        );
        exit(1);
    }

    /*
     * Firmware is mandatory.
     */
    if (!machine->firmware) {
        error_report(
            "LTHL: no BIOS specified; use -bios <firmware.rom>"
        );
        exit(1);
    }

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
        LTHL_RAM_BASE,
        &s->ram
    );

    /*
     * Allocate the 2 MiB boot ROM.
     */
    memory_region_init_rom(
        &s->reset_rom,
        NULL,
        "lthl.boot-rom",
        LTHL_ROM_SIZE,
        &error_fatal
    );

    memory_region_add_subregion(
        get_system_memory(),
        LTHL_ROM_BASE,
        &s->reset_rom
    );

    /*
     * Read the BIOS image directly.
     */
    if (!g_file_get_contents(
            machine->firmware,
            &firmware_data,
            &firmware_size,
            &firmware_error)) {

        error_report(
            "LTHL: failed to load BIOS '%s': %s",
            machine->firmware,
            firmware_error->message
        );

        g_clear_error(&firmware_error);
        exit(1);
    }

    /*
     * Require a complete 2 MiB ROM image.
     */
    if (firmware_size != LTHL_ROM_SIZE) {
        error_report(
            "LTHL: BIOS must be exactly %u bytes; got %zu",
            (unsigned)LTHL_ROM_SIZE,
            (size_t)firmware_size
        );

        g_free(firmware_data);
        exit(1);
    }

    /*
     * Copy firmware into ROM backing memory.
     *
     * The final four bytes contain the reset vector.
     */
    rom_data = memory_region_get_ram_ptr(&s->reset_rom);

    memcpy(
        rom_data,
        firmware_data,
        firmware_size
    );

    g_free(firmware_data);

    /*
     * Initialize NS16550A UART0.
     */
    serial_mm_init(
        get_system_memory(),
        LTHL_UART0_BASE,
        0,
        NULL,
        115200,
        serial_hd(0),
        DEVICE_LITTLE_ENDIAN
    );

    /*
     * Create and initialize the LTHL CPU.
     */
    cpu = cpu_create(machine->cpu_type);

    qemu_register_reset(
        lthl_machine_cpu_reset,
        cpu
    );

    /*
     * Initialize the CPU from the loaded ROM.
     */
    cpu_reset(cpu);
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
