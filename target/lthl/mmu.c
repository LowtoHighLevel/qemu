#include "qemu/osdep.h"
#include "qemu/bswap.h"

#include "cpu.h"
#include "helper.h"

#include "exec/cputlb.h"
#include "system/address-spaces.h"
#include "system/memory.h"
/*
 * Read a 32-bit little-endian word from
 * guest physical memory.
 *
 * Page-table walks bypass virtual address
 * translation.
 */
static bool lthl_mmu_read32(
    uint64_t address,
    uint32_t *value
)
{
    uint8_t data[4];

    /*
     * A 32-bit read must fit entirely
     * inside the 32-bit physical address space.
     */
    if (address > UINT32_MAX - 3u) {
        return false;
    }

    /*
     * Page-table entries are word-aligned.
     */
    if ((address & 3u) != 0) {
        return false;
    }

    MemTxResult result = address_space_read(
        &address_space_memory,
        (hwaddr)address,
        MEMTXATTRS_UNSPECIFIED,
        data,
        sizeof(data)
    );

    if (result != MEMTX_OK) {
        return false;
    }

    *value = ldl_le_p(data);

    return true;
}

/*
 * EXT_MMU: Virtual-to-physical translation.
 *
 * Virtual address format:
 *
 *   Bits 31-22: Level-1 index
 *   Bits 21-12: Level-2 index
 *   Bits 11-0:  Page offset
 *
 * Page size: 4096 bytes.
 *
 * Each page-table entry is 32 bits.
 *
 * On success:
 *   Returns true.
 *   Sets physical address and permissions.
 *
 * On failure:
 *   Returns false.
 *   Sets fault_reason.
 *
 * Permission enforcement is performed by
 * the caller, lthl_cpu_tlb_fill().
 */
bool lthl_mmu_translate(
    CPULTHLState *env,
    uint32_t vaddr,
    uint32_t *paddr,
    uint32_t *permissions,
    uint32_t *fault_reason
)
{
    uint32_t l1_index;
    uint32_t l2_index;
    uint32_t page_offset;

    uint64_t l1_address;
    uint64_t l2_address;

    uint32_t l1_entry;
    uint32_t l2_entry;

    uint32_t l2_base;
    uint32_t physical_page;

    uint32_t access_permissions;

    /*
     * Initialize outputs.
     */
    *paddr = 0;
    *permissions = 0;
    *fault_reason = 0;

    /*
     * MMU disabled.
     *
     * Preserve base ISA physical addressing.
     */
    if (!(env->mmu_ctrl & LTHL_MMU_ENABLE)) {
        *paddr = vaddr;

        *permissions =
            LTHL_PTE_USER |
            LTHL_PTE_READ |
            LTHL_PTE_WRITE |
            LTHL_PTE_EXEC;

        return true;
    }

    /*
     * MMU_ROOT must point to a 4 KiB-aligned
     * level-1 page table.
     */
    if ((env->mmu_root & 0xfffu) != 0) {
        *fault_reason = LTHL_MMU_FAULT_TABLE;
        return false;
    }

    /*
     * Extract virtual address components.
     */
    l1_index = (vaddr >> 22) & 0x3ffu;
    l2_index = (vaddr >> 12) & 0x3ffu;
    page_offset = vaddr & 0xfffu;

    /*
     * Calculate the level-1 entry address
     * using 64-bit arithmetic.
     *
     * This prevents silent 32-bit overflow.
     */
    l1_address =
        (uint64_t)env->mmu_root +
        ((uint64_t)l1_index * sizeof(uint32_t));

    /*
     * Validate level-1 entry address.
     */
    if (l1_address > UINT32_MAX - 3u) {
        *fault_reason = LTHL_MMU_FAULT_TABLE;
        return false;
    }

    /*
     * Read level-1 entry.
     */
    if (!lthl_mmu_read32(
            l1_address,
            &l1_entry
        )) {
        *fault_reason = LTHL_MMU_FAULT_TABLE;
        return false;
    }

    /*
     * An invalid entry represents an
     * unmapped virtual address.
     */
    if (!(l1_entry & LTHL_PTE_VALID)) {
        *fault_reason = LTHL_MMU_FAULT_UNMAPPED;
        return false;
    }

    /*
     * Level-1 entries are table pointers.
     *
     * Only the physical page address and
     * VALID bit are permitted.
     */
    if (l1_entry & ~LTHL_PTE_L1_ALLOWED) {
        *fault_reason = LTHL_MMU_FAULT_TABLE;
        return false;
    }

    /*
     * Extract the physical address of
     * the level-2 table.
     */
    l2_base = l1_entry & LTHL_PAGE_MASK;

    /*
     * Calculate level-2 entry address.
     */
    l2_address =
        (uint64_t)l2_base +
        ((uint64_t)l2_index * sizeof(uint32_t));

    /*
     * Validate level-2 entry address.
     */
    if (l2_address > UINT32_MAX - 3u) {
        *fault_reason = LTHL_MMU_FAULT_TABLE;
        return false;
    }

    /*
     * Read level-2 entry.
     */
    if (!lthl_mmu_read32(
            l2_address,
            &l2_entry
        )) {
        *fault_reason = LTHL_MMU_FAULT_TABLE;
        return false;
    }

    /*
     * An invalid level-2 entry represents
     * an unmapped virtual page.
     */
    if (!(l2_entry & LTHL_PTE_VALID)) {
        *fault_reason = LTHL_MMU_FAULT_UNMAPPED;
        return false;
    }

    /*
     * Reject reserved bits.
     *
     * Level-2 entries may contain:
     *
     *   Physical page number
     *   VALID
     *   USER
     *   READ
     *   WRITE
     *   EXEC
     */
    if (l2_entry & ~LTHL_PTE_L2_ALLOWED) {
        *fault_reason = LTHL_MMU_FAULT_TABLE;
        return false;
    }

    /*
     * Extract permissions.
     */
    access_permissions =
        l2_entry & LTHL_PTE_PERMISSIONS;

    /*
     * A valid leaf entry must permit at least
     * one access type.
     *
     * USER alone is not an access permission.
     */
    if (!(access_permissions &
          (LTHL_PTE_READ |
           LTHL_PTE_WRITE |
           LTHL_PTE_EXEC))) {

        *fault_reason = LTHL_MMU_FAULT_TABLE;
        return false;
    }

    /*
     * Extract physical page address.
     */
    physical_page = l2_entry & LTHL_PAGE_MASK;

    /*
     * Combine physical page with the original
     * virtual page offset.
     */
    *paddr = physical_page | page_offset;

    /*
     * Return page permissions.
     */
    *permissions = access_permissions;

    return true;
}


void HELPER(lthl_mmu_write)(
    CPULTHLState *env,
    uint32_t srid,
    uint32_t value
)
{
    LTHLCPU *cpu = container_of(
        env,
        LTHLCPU,
        env
    );

    CPUState *cs = CPU(cpu);

    /*
     * Only supervisor software can configure
     * the MMU.
     */
    if (env->mode != LTHL_MODE_SUPERVISOR) {
        HELPER(lthl_require_supervisor)(env);
        g_assert_not_reached();
    }

    switch (srid) {
    case LTHL_SR_MMU_CTRL:
        /*
         * Only bit 0 is currently defined.
         */
        if (value & ~LTHL_MMU_ENABLE) {
            HELPER(lthl_illegal_instruction)(env);
            g_assert_not_reached();
        }

        env->mmu_ctrl = value;
        tlb_flush(cs);
        break;

    case LTHL_SR_MMU_ROOT:
        /*
         * Root page table must be 4 KiB aligned.
         */
        if (value & 0xfffu) {
            HELPER(lthl_illegal_instruction)(env);
            g_assert_not_reached();
        }

        env->mmu_root = value;
        tlb_flush(cs);
        break;

    default:
        HELPER(lthl_illegal_instruction)(env);
        g_assert_not_reached();
    }
}

/*
 * EXT_MMU: TLBFLUSH
 *
 * Invalidate all cached address translations.
 *
 * Supervisor-only.
 */
void HELPER(lthl_tlbflush)(CPULTHLState *env)
{
    LTHLCPU *cpu = container_of(
        env,
        LTHLCPU,
        env
    );

    CPUState *cs = CPU(cpu);

    /*
     * Enforce supervisor privilege.
     *
     * The existing helper delivers a privilege
     * exception and aborts execution on failure.
     */
    HELPER(lthl_require_supervisor)(env);

    /*
     * Invalidate translations for all MMU indices,
     * including supervisor and user.
     */
    tlb_flush(cs);
}
