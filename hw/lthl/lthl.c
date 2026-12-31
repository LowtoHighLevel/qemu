/*
 * LTHLv2 machine implementation
 */
#include "qemu/osdep.h"
#include "qemu/bswap.h"
#include "qemu/error-report.h"
#include "qemu/units.h"
#include "qemu/log.h"

#include "hw/core/boards.h"
#include "hw/core/cpu.h"
#include "hw/core/irq.h"
#include "hw/core/loader.h"
#include "hw/core/qdev.h"
#include "hw/core/qdev-properties.h"
#include "hw/core/sysbus.h"
#include "hw/char/serial-mm.h"
#include "hw/intc/sifive_plic.h"
#include "hw/pci-host/gpex.h"
#include "hw/pci/pci.h"
#include "hw/pci/pci_host.h"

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

#define LTHL_PCIE_MMIO_BASE 0xE0000000ULL
#define LTHL_PCIE_MMIO_SIZE 0x10000000ULL

#define LTHL_PCIE_ECAM_BASE 0xFE000000ULL
#define LTHL_PCIE_ECAM_SIZE 0x01000000ULL

#define LTHL_PLIC_BASE 0xF0100000ULL
#define LTHL_PLIC_SIZE 0x00400000ULL

#define LTHL_ROM_BASE       0xFFE00000ULL
#define LTHL_ROM_SIZE       0x00200000ULL

#define LTHL_RESET_VECTOR   0xFFFFFFFCULL

#define LTHL_PLIC_IRQ_INTA 1
#define LTHL_PLIC_IRQ_INTB 2
#define LTHL_PLIC_IRQ_INTC 3
#define LTHL_PLIC_IRQ_INTD 4
#define LTHL_PLIC_IRQ_UART 5

#define LTHL_PLIC_NUM_SOURCES 32

typedef struct LTHLMachineState {
    MachineState parent_obj;

    MemoryRegion ram;
    MemoryRegion reset_rom;

    DeviceState *pcie_host;
    DeviceState *plic;
    
    MemoryRegion pcie_ecam;
    MemoryRegion pcie_mmio;

} LTHLMachineState;

OBJECT_DECLARE_SIMPLE_TYPE(LTHLMachineState, LTHL_MACHINE)


static void lthl_machine_cpu_reset(void *opaque)
{
    CPUState *cpu = opaque;

    cpu_reset(cpu);
}

static void lthl_init_pcie(LTHLMachineState *s, DeviceState* plic)
{
    DeviceState *dev;
    SysBusDevice *sysbus;
    MemoryRegion *system_memory;

    system_memory = get_system_memory();

    /*
     * Create the generic PCI Express host bridge.
     */
    dev = qdev_new(TYPE_GPEX_HOST);

    sysbus = SYS_BUS_DEVICE(dev);

    /*
     * Initialize the host bridge.
     */
    sysbus_realize_and_unref(
        sysbus,
        &error_fatal
    );

    /*
     * GPEX INTx -> PLIC interrupt sources.
     */
    for (int i = 0; i < 4; i++) {
        sysbus_connect_irq(
            SYS_BUS_DEVICE(dev),
            i,
            qdev_get_gpio_in(
                plic,
                LTHL_PLIC_IRQ_INTA + i
                )
            );
    }
 
    s->pcie_host = dev;

    /*
     * GPEX exposes:
     *
     * MMIO region 0: PCIe ECAM
     * MMIO region 1: PCIe BAR memory
     * MMIO region 2: PCI I/O ports
     *
     * Use aliases so the physical windows
     * have exactly the sizes defined by
     * the LTHLv2 machine.
     */

    memory_region_init_alias(
        &s->pcie_ecam,
        OBJECT(s),
        "lthl-pcie-ecam",
        sysbus_mmio_get_region(sysbus, 0),
        0,
        LTHL_PCIE_ECAM_SIZE
    );

    memory_region_add_subregion(
        system_memory,
        LTHL_PCIE_ECAM_BASE,
        &s->pcie_ecam
    );

    /*
     * PCIe BAR MMIO window.
     */
    memory_region_init_alias(
        &s->pcie_mmio,
        OBJECT(s),
        "lthl-pcie-mmio",
        sysbus_mmio_get_region(sysbus, 1),
        LTHL_PCIE_MMIO_BASE,
        LTHL_PCIE_MMIO_SIZE
        );

    memory_region_add_subregion(
        system_memory,
        LTHL_PCIE_MMIO_BASE,
        &s->pcie_mmio
    );
}

static DeviceState *lthl_init_plic(CPUState *cpu)
{
    DeviceState *dev;
    SysBusDevice *sbd;

    dev = qdev_new(TYPE_SIFIVE_PLIC);

    /*
     * One CPU, one supervisor interrupt context.
     */
    qdev_prop_set_string(dev, "hart-config", "S");

    qdev_prop_set_uint32(dev, "hartid-base", 0);

    /*
     * Interrupt sources 0-31.
     *
     * Source 0 is reserved.
     */
    qdev_prop_set_uint32(
        dev,
        "num-sources",
        LTHL_PLIC_NUM_SOURCES
    );

    /*
     * Support priorities 0-7.
     */
    qdev_prop_set_uint32(dev, "num-priorities", 7);

    /*
     * Standard SiFive PLIC register layout.
     */
    qdev_prop_set_uint32(dev, "priority-base", 0x000000);
    qdev_prop_set_uint32(dev, "pending-base",  0x001000);
    qdev_prop_set_uint32(dev, "enable-base",   0x002000);
    qdev_prop_set_uint32(dev, "enable-stride", 0x000080);
    qdev_prop_set_uint32(dev, "context-base",  0x200000);
    qdev_prop_set_uint32(dev, "context-stride", 0x001000);

    qdev_prop_set_uint32(
        dev,
        "aperture-size",
        LTHL_PLIC_SIZE
    );

    /*
     * Realize the PLIC.
     */
    sbd = SYS_BUS_DEVICE(dev);

    sysbus_realize_and_unref(sbd, &error_fatal);

    /*
     * Map PLIC registers into physical memory.
     */
    sysbus_mmio_map(
        sbd,
        0,
        LTHL_PLIC_BASE
    );

    /*
     * PLIC output 0 is the supervisor-context
     * external interrupt signal for hart 0.
     *
     * Connect it to LTHLv2 CPU IRQ input 0.
     */
    qdev_connect_gpio_out(
        dev,
        0,
        qdev_get_gpio_in(DEVICE(cpu), 0)
    );

    return dev;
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
 * Create the LTHL CPU.
 */
    cpu = cpu_create(machine->cpu_type);

    DeviceState *plic = lthl_init_plic(cpu);
    

    lthl_init_pcie(s, plic);
    
/*
 * Initialize NS16550A UART0.
 */
    serial_mm_init(
        get_system_memory(),
        LTHL_UART0_BASE,
        0,
        qdev_get_gpio_in(
            plic,
            LTHL_PLIC_IRQ_UART
            ),
        115200,
        serial_hd(0),
        DEVICE_LITTLE_ENDIAN
        );
/*
 * Register CPU reset handling.
 */
    qemu_register_reset(
        lthl_machine_cpu_reset,
        cpu
        );

/*
 * Initialize CPU from the loaded ROM.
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
