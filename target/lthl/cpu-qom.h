#ifndef QEMU_LTHL_CPU_QOM_H
#define QEMU_LTHL_CPU_QOM_H

#include "hw/core/cpu.h"
#include "qom/object.h"

#define TYPE_LTHL_CPU "lthl-cpu"

OBJECT_DECLARE_CPU_TYPE(LTHLCPU, LTHLCPUClass, LTHL_CPU)

struct LTHLCPUClass {
    CPUClass parent_class;

    DeviceRealize parent_realize;
    ResettablePhases parent_phases;
};

#endif
