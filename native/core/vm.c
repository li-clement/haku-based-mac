/*
 * haku-based-mac native core — guest memory.
 */
#include "native/core/vm.h"
#include "native/compat/platform.h"
#include "hw/xbox/hle/uma/uma.h"

#include <dlfcn.h>

#include <errno.h>
#include <sched.h>
#include <stdlib.h>
#include <sys/mman.h>
#include <unistd.h>

static uint8_t *g_na;   /* per physical page: no guest access (nc_vm_noaccess), made on first use */
static int g_prot_lock; /* 仅 host_page > NC_PAGE 使用的叶子自旋锁：保护 wp/g_na 与宿主页 mprotect 同步 */

static void prot_lock(void)
{
    while (__atomic_exchange_n(&g_prot_lock, 1, __ATOMIC_ACQUIRE)) {
        sched_yield();
    }
}

static void prot_unlock(void)
{
    __atomic_store_n(&g_prot_lock, 0, __ATOMIC_RELEASE);
}

static bool is_window_va(const NcVm *vm, uint32_t va)
{
    return (va >= NC_CONTIG_WINDOW && va - NC_CONTIG_WINDOW < vm->ram_size) ||
           (va >= NC_GPU_WINDOW && va - NC_GPU_WINDOW < vm->ram_size);
}

static uint32_t host_sub_pages(const NcVm *vm)
{
    return vm->host_page / NC_PAGE;
}

/* 计算物理宿主块 h 的最严合成硬件权限（必须在 prot_lock 内或单线程初始化时调用） */
static int hw_prot_of_block(const NcVm *vm, uint32_t h)
{
    const uint32_t sub = host_sub_pages(vm);
    const uint32_t base_p = h * sub;
    bool has_clean = false;
    for (uint32_t k = 0; k < sub; k++) {
        const uint32_t p = base_p + k;
        if (g_na && __atomic_load_n(&g_na[p], __ATOMIC_ACQUIRE)) {
            return PROT_NONE;
        }
        if (__atomic_load_n(&vm->wp[p], __ATOMIC_ACQUIRE) == NC_WP_CLEAN) {
            has_clean = true;
        }
    }
    return has_clean ? PROT_READ : (PROT_READ | PROT_WRITE);
}

/* 同步单个 16 KiB 物理块的所有宿主页视图权限（contig window / gpu window / 直通用户槽） */
static void sync_host_block_prot_locked(NcVm *vm, uint32_t h)
{
    const uint32_t hp = vm->host_page;
    const uint32_t sub = host_sub_pages(vm);
    const uint32_t spa = h * hp;
    const int prot = hw_prot_of_block(vm, h);

    mprotect(vm->base + NC_CONTIG_WINDOW + spa, hp, prot);
    mprotect(vm->base + NC_GPU_WINDOW + spa, hp, prot);

    const uint32_t hva = vm->hblock_va[h];
    if (hva != NC_SLOT_EMPTY && vm->slot_pa[hva / hp] == spa) {
        mprotect(vm->base + hva, hp, prot);
    }

    /* 兼容外部直接调用 nc_vm_map 建立的同余直通用户槽（非独占绑定） */
    const uint32_t base_p = h * sub;
    uint32_t seen[8];
    unsigned nseen = 0;
    for (uint32_t k = 0; k < sub; k++) {
        const uint32_t va = vm->rmap[base_p + k];
        if (!va || is_window_va(vm, va)) {
            continue;
        }
        const uint32_t slot_va = va & ~(hp - 1u);
        if (slot_va == hva || vm->slot_pa[slot_va / hp] != spa) {
            continue;
        }
        bool dup = false;
        for (unsigned j = 0; j < nseen; j++) {
            if (seen[j] == slot_va) {
                dup = true;
                break;
            }
        }
        if (!dup && nseen < sizeof(seen) / sizeof(seen[0])) {
            seen[nseen++] = slot_va;
            mprotect(vm->base + slot_va, hp, prot);
        }
    }
}

#define NC_GUARD (64u * 1024u)

bool nc_vm_init(NcVm *vm, uint32_t ram_size)
{
    memset(vm, 0, sizeof(*vm));
    vm->ram_fd = -1;
    const long pg = sysconf(_SC_PAGESIZE);
    vm->host_page = pg > (long)NC_PAGE ? (uint32_t)pg : NC_PAGE;
    /* 16 KiB 模式假设 host_page 是 4 KiB 的整数倍（通常 16384，子页数 <= 8） */
    if ((vm->host_page & (NC_PAGE - 1)) != 0 || vm->host_page / NC_PAGE > 8u) {
        nc_log("haku-based-mac-native", "vm: unsupported host page size %u", vm->host_page);
        return false;
    }

    /* 4 GiB of guest address space with PROT_NONE guards on both sides. */
    vm->reservation_len = (1ull << 32) + 2 * NC_GUARD;
    void *r = mmap(NULL, vm->reservation_len, PROT_NONE,
                   MAP_PRIVATE | MAP_ANONYMOUS | MAP_NORESERVE, -1, 0);
    if (r == MAP_FAILED) {
        nc_log("haku-based-mac-native", "vm: reserve failed: %s", strerror(errno));
        return false;
    }
    vm->reservation = r;
    vm->base = (uint8_t *)r + NC_GUARD;

    /* Guest RAM is an AHB's memory when the platform gives its fd (the
     * GPU imports the same buffer: vertices, uploads and readbacks in place,
     * as UMA allows), else a memfd. NC_RAM_MEMFD=1: the memfd (A/B). */
    const char *mf = getenv("NC_RAM_MEMFD");
    vm->ram_fd = mf && atoi(mf) ? -1 : hle_uma_ram_fd(ram_size);
    if (vm->ram_fd < 0) {
        vm->ram_fd = nc_create_anon_shm("haku-based-mac-ram", ram_size);
        if (vm->ram_fd < 0) {
            nc_log("haku-based-mac-native", "vm: guest RAM shm/memfd failed: %s", strerror(errno));
            return false;
        }
    }
    vm->ram_size = ram_size;
    vm->page_used = calloc(ram_size / NC_PAGE, 1);
    vm->pte = calloc((1ull << 32) / NC_PAGE, sizeof(uint32_t));
    vm->rmap = calloc(ram_size / NC_PAGE, sizeof(uint32_t));
    vm->wp = calloc(ram_size / NC_PAGE, 1);
    vm->pin = calloc(ram_size / NC_PAGE, 1);
    if (!vm->page_used || !vm->pte || !vm->rmap || !vm->wp || !vm->pin) {
        return false;
    }
    if (vm->host_page > NC_PAGE) {
        const size_t nslots = (1ull << 32) / vm->host_page;
        const size_t nhblocks = ram_size / vm->host_page;
        vm->slot_pa = malloc(nslots * sizeof(uint32_t));
        vm->slot_mask = calloc(nslots, 1);
        vm->hblock_va = malloc(nhblocks * sizeof(uint32_t));
        if (!vm->slot_pa || !vm->slot_mask || !vm->hblock_va) {
            return false;
        }
        for (size_t i = 0; i < nslots; i++) {
            vm->slot_pa[i] = NC_SLOT_EMPTY;
        }
        for (size_t i = 0; i < nhblocks; i++) {
            vm->hblock_va[i] = NC_SLOT_EMPTY;
        }
    }

    /* Host code's own view of RAM, outside the guest's address space: never
     * write-protected (dirty tracking applies to guest accesses). */
    void *phys = mmap(NULL, ram_size, PROT_READ | PROT_WRITE, MAP_SHARED, vm->ram_fd, 0);
    if (phys == MAP_FAILED) {
        nc_log("haku-based-mac-native", "vm: RAM view failed: %s", strerror(errno));
        return false;
    }
    vm->phys = phys;

    /* The contiguous window: VA 0x80000000 + pa for all of RAM. And the
     * NV2A's BAR1 aperture at 0xF0000000, another view of RAM, where D3D's
     * tiled locks point (D3DLOCK_TILED). */
    if (!nc_vm_map(vm, NC_CONTIG_WINDOW, 0, ram_size) || !nc_vm_map(vm, NC_GPU_WINDOW, 0, ram_size)) {
        return false;
    }
    vm->ram = vm->base + NC_CONTIG_WINDOW;

    /* Physical memory below the kernel image (0x10000) is never handed out,
     * as on the Xbox: devices whose DMA pointers the title hasn't set yet
     * (the APU's notifiers and FE writes, for one) write near address 0. */
    nc_vm_claim_phys(vm, 0, 0x10000);
    nc_log("haku-based-mac-native", "vm: guest base %p, RAM %u MiB, host page %u KiB", (void *)vm->base, ram_size >> 20,
           vm->host_page >> 10);
    return true;
}

static void record_rmap(NcVm *vm, uint32_t va, uint32_t pa)
{
    const uint32_t page = pa / NC_PAGE;
    const uint32_t prev = vm->rmap[page];
    if (prev && prev != va && vm->pte[prev / NC_PAGE] == (pa | NC_PTE_VALID)) {
        static unsigned s_warned;
        if (s_warned++ < 16) {
            nc_log("haku-based-mac-native", "vm: pa %08x mapped at %08x is mapped again at %08x", pa, prev, va);
        }
    }
    vm->rmap[page] = va;
}

/* 检查在 16 KiB 宿主块内是否允许让 [va, va + chunk) 与物理块 spa 建立直通映射 */
static bool can_direct_map_chunk(const NcVm *vm, uint32_t va, uint32_t pa, uint32_t chunk)
{
    const uint32_t hp = vm->host_page;
    const uint32_t sub = host_sub_pages(vm);
    const uint32_t vslot = va / hp;
    const uint32_t slot_va = vslot * hp;
    const uint32_t spa = pa & ~(hp - 1u);
    const uint32_t h = spa / hp;

    if ((va & (hp - 1u)) != (pa & (hp - 1u))) {
        return false;
    }
    if (vm->slot_pa[vslot] != NC_SLOT_EMPTY && vm->slot_pa[vslot] != spa) {
        return false;
    }
    if (vm->hblock_va[h] != NC_SLOT_EMPTY && vm->hblock_va[h] != slot_va) {
        return false;
    }
    /* 若本次只覆盖该 16 KiB 物理块的部分子页且尚未独占绑定，确保未覆盖子页没有映射到其它用户 VA */
    const uint32_t start_k = (va & (hp - 1u)) / NC_PAGE;
    const uint32_t cnt_k = chunk / NC_PAGE;
    for (uint32_t k = 0; k < sub; k++) {
        if (k >= start_k && k < start_k + cnt_k) {
            continue;
        }
        const uint32_t pva = vm->rmap[h * sub + k];
        if (pva && pva != slot_va + k * NC_PAGE && vm->pte[pva / NC_PAGE] == (((h * sub + k) * NC_PAGE) | NC_PTE_VALID)) {
            return false;
        }
    }
    return true;
}

/* 将一个原本直通映射的 16 KiB 用户 VA 槽降级为 Split Slot（PROT_NONE，后续访存由信号处理器仿真） */
static bool demote_slot_to_split(NcVm *vm, uint32_t vslot)
{
    const uint32_t hp = vm->host_page;
    const uint32_t sub = host_sub_pages(vm);
    const uint32_t slot_va = vslot * hp;
    const uint32_t old_spa = vm->slot_pa[vslot];
    if (old_spa == NC_SLOT_SPLIT) {
        return true;
    }
    if (mmap(vm->base + slot_va, hp, PROT_NONE, MAP_PRIVATE | MAP_ANONYMOUS | MAP_FIXED | MAP_NORESERVE, -1, 0) !=
        vm->base + slot_va) {
        return false;
    }
    if (old_spa < vm->ram_size) {
        const uint32_t h = old_spa / hp;
        if (vm->hblock_va[h] == slot_va) {
            for (uint32_t k = 0; k < sub; k++) {
                const uint32_t p = h * sub + k;
                if (vm->page_used[p] == NC_PAGE_SLOT_HOLD) {
                    vm->page_used[p] = 0;
                }
            }
            vm->hblock_va[h] = NC_SLOT_EMPTY;
        }
    }
    vm->slot_pa[vslot] = NC_SLOT_SPLIT;
    return true;
}

static bool map_16k(NcVm *vm, uint32_t va, uint32_t pa, uint32_t len)
{
    const uint32_t hp = vm->host_page;
    const bool window = va == NC_CONTIG_WINDOW || va == NC_GPU_WINDOW;
    if (window) {
        if ((va | pa | len) & (hp - 1u)) {
            nc_log("haku-based-mac-native", "vm: unaligned window map va=%08x pa=%08x len=%x", va, pa, len);
            return false;
        }
        void *want = vm->base + va;
        if (mmap(want, len, PROT_READ | PROT_WRITE, MAP_SHARED | MAP_FIXED, vm->ram_fd, pa) != want) {
            nc_log("haku-based-mac-native", "vm: map va=%08x pa=%08x len=%x failed: %s", va, pa, len, strerror(errno));
            return false;
        }
        for (uint32_t off = 0; off < len; off += NC_PAGE) {
            vm->pte[(va + off) / NC_PAGE] = (pa + off) | NC_PTE_VALID;
        }
        prot_lock();
        for (uint32_t h = pa / hp; h < (pa + len) / hp; h++) {
            sync_host_block_prot_locked(vm, h);
        }
        prot_unlock();
        return true;
    }

    /* 用户 VA：按 16 KiB 宿主槽切段处理（满足同余则建 16 KiB 直通 mmap，否则降级 Split Slot 仿真） */
    for (uint32_t off = 0; off < len;) {
        const uint32_t cur_va = va + off;
        const uint32_t cur_pa = pa + off;
        const uint32_t vslot = cur_va / hp;
        const uint32_t slot_va = vslot * hp;
        const uint32_t slot_left = hp - (cur_va & (hp - 1u));
        const uint32_t chunk = (len - off) < slot_left ? (len - off) : slot_left;
        const uint32_t spa = cur_pa & ~(hp - 1u);

        if (can_direct_map_chunk(vm, cur_va, cur_pa, chunk)) {
            if (vm->slot_pa[vslot] == NC_SLOT_EMPTY) {
                if (mmap(vm->base + slot_va, hp, PROT_READ | PROT_WRITE, MAP_SHARED | MAP_FIXED, vm->ram_fd, spa) !=
                    vm->base + slot_va) {
                    nc_log("haku-based-mac-native", "vm: direct 16k map slot=%08x pa=%08x failed: %s", slot_va, spa,
                           strerror(errno));
                    return false;
                }
                vm->slot_pa[vslot] = spa;
            }
            for (uint32_t k = 0; k < chunk; k += NC_PAGE) {
                const uint32_t pva = cur_va + k;
                const uint32_t ppa = cur_pa + k;
                vm->pte[pva / NC_PAGE] = ppa | NC_PTE_VALID;
                record_rmap(vm, pva, ppa);
                vm->slot_mask[vslot] |= (uint8_t)(1u << ((pva & (hp - 1u)) / NC_PAGE));
            }
            prot_lock();
            sync_host_block_prot_locked(vm, spa / hp);
            prot_unlock();
        } else {
            if (!demote_slot_to_split(vm, vslot)) {
                return false;
            }
            for (uint32_t k = 0; k < chunk; k += NC_PAGE) {
                const uint32_t pva = cur_va + k;
                const uint32_t ppa = cur_pa + k;
                vm->pte[pva / NC_PAGE] = ppa | NC_PTE_VALID;
                record_rmap(vm, pva, ppa);
                vm->slot_mask[vslot] |= (uint8_t)(1u << ((pva & (hp - 1u)) / NC_PAGE));
            }
        }
        off += chunk;
    }
    return true;
}

bool nc_vm_map(NcVm *vm, uint32_t va, uint32_t pa, uint32_t len)
{
    if ((va | pa | len) & (NC_PAGE - 1) || (uint64_t)pa + len > vm->ram_size ||
        (uint64_t)va + len > (1ull << 32)) {
        nc_log("haku-based-mac-native", "vm: bad map va=%08x pa=%08x len=%x", va, pa, len);
        return false;
    }
    if (vm->host_page > NC_PAGE) {
        return map_16k(vm, va, pa, len);
    }
    void *want = vm->base + va;
    void *m = mmap(want, len, PROT_READ | PROT_WRITE, MAP_SHARED | MAP_FIXED, vm->ram_fd, pa);
    if (m != want) {
        nc_log("haku-based-mac-native", "vm: map va=%08x pa=%08x len=%x failed: %s", va, pa, len,
               strerror(errno));
        return false;
    }
    const bool window = va == NC_CONTIG_WINDOW || va == NC_GPU_WINDOW;
    for (uint32_t off = 0; off < len; off += NC_PAGE) {
        const uint32_t page = (pa + off) / NC_PAGE;
        vm->pte[(va + off) / NC_PAGE] = (pa + off) | NC_PTE_VALID;
        if (!window) {
            record_rmap(vm, va + off, pa + off);
        }
        if (g_na && g_na[page]) {
            mprotect(vm->base + va + off, NC_PAGE, PROT_NONE); /* still no access (nc_vm_noaccess) */
        } else if (vm->wp[page] == NC_WP_CLEAN) {
            mprotect(vm->base + va + off, NC_PAGE, PROT_READ); /* still tracked */
        }
    }
    return true;
}

void (*nc_vm_write_hook)(uint32_t va, uint32_t len);
void (*nc_vm_read_hook)(uint32_t va, uint32_t len);
void (*nc_vm_free_hook)(uint32_t pa, uint32_t len);
NcVmDma nc_vm_dma;

/* Pages [page, page + n)'s guest views (the contiguous and GPU windows, the
 * user mappings in rmap as runs of consecutive VAs): prot. */

static void prot_views(NcVm *vm, uint32_t page, uint32_t n, int prot)
{
    mprotect(vm->base + NC_CONTIG_WINDOW + page * NC_PAGE, (size_t)n * NC_PAGE, prot);
    mprotect(vm->base + NC_GPU_WINDOW + page * NC_PAGE, (size_t)n * NC_PAGE, prot);
    uint32_t run_va = 0, run_n = 0;
    for (uint32_t i = 0; i <= n; i++) {
        uint32_t va = 0;
        if (i < n) {
            va = vm->rmap[page + i];
            if (va && nc_vm_phys(vm, va) != (page + i) * NC_PAGE) {
                va = 0;
            }
        }
        if (run_n && va == run_va + run_n * NC_PAGE) {
            run_n++;
            continue;
        }
        if (run_n) {
            mprotect(vm->base + run_va, (size_t)run_n * NC_PAGE, prot);
        }
        run_va = va;
        run_n = va ? 1 : 0;
    }
}

void nc_vm_protect_pages(NcVm *vm, uint32_t pa, uint32_t n, bool ro)
{
    if (!n) {
        return;
    }
    const uint32_t page = pa / NC_PAGE;
    if (vm->host_page > NC_PAGE) {
        const uint32_t sub = host_sub_pages(vm);
        const uint32_t h0 = page / sub, h1 = (page + n - 1) / sub;
        prot_lock();
        for (uint32_t i = 0; i < n; i++) {
            __atomic_store_n(&vm->wp[page + i], ro ? NC_WP_CLEAN : 0, __ATOMIC_RELEASE);
        }
        for (uint32_t h = h0; h <= h1; h++) {
            sync_host_block_prot_locked(vm, h);
        }
        prot_unlock();
        return;
    }
    const int prot = ro ? PROT_READ : PROT_READ | PROT_WRITE;
    /* The flag is set before the pages are protected and cleared after
     * they're writable again: a guest store that faults on another thread
     * meanwhile always finds its page marked (dirty.c takes the fault as a
     * tracking one), never protected and unmarked. */
    if (ro) {
        for (uint32_t i = 0; i < n; i++) {
            __atomic_store_n(&vm->wp[page + i], NC_WP_CLEAN, __ATOMIC_RELEASE);
        }
    }
    /* pages without access stay so (nc_vm_noaccess): only the runs between
     * them change, none opened even for a moment (a guest store there
     * would go untracked); one closed meanwhile is closed again after */
    for (uint32_t i = 0; i < n;) {
        if (g_na && __atomic_load_n(&g_na[page + i], __ATOMIC_ACQUIRE)) {
            i++;
            continue;
        }
        uint32_t k = 1;
        while (i + k < n && !(g_na && __atomic_load_n(&g_na[page + i + k], __ATOMIC_ACQUIRE))) {
            k++;
        }
        prot_views(vm, page + i, k, prot);
        for (uint32_t j = i; g_na && j < i + k; j++) {
            if (__atomic_load_n(&g_na[page + j], __ATOMIC_ACQUIRE)) {
                prot_views(vm, page + j, 1, PROT_NONE);
            }
        }
        i += k;
    }
    if (!ro) {
        for (uint32_t i = 0; i < n; i++) {
            __atomic_store_n(&vm->wp[page + i], 0, __ATOMIC_RELEASE);
        }
    }
}

void nc_vm_noaccess(NcVm *vm, uint32_t pa, uint32_t n, bool on)
{
    const uint32_t page = pa / NC_PAGE;
    if (!n || (uint64_t)page + n > vm->ram_size / NC_PAGE) {
        return;
    }
    if (!g_na) {
        if (!on) {
            return;
        }
        uint8_t *na = calloc(vm->ram_size / NC_PAGE, 1);
        uint8_t *none = NULL;
        if (!na || !__atomic_compare_exchange_n(&g_na, &none, na, false, __ATOMIC_ACQ_REL, __ATOMIC_ACQUIRE)) {
            free(na);
        }
    }
    if (vm->host_page > NC_PAGE) {
        const uint32_t sub = host_sub_pages(vm);
        const uint32_t h0 = page / sub, h1 = (page + n - 1) / sub;
        prot_lock();
        for (uint32_t i = 0; i < n; i++) {
            __atomic_store_n(&g_na[page + i], on ? 1 : 0, __ATOMIC_RELEASE);
        }
        for (uint32_t h = h0; h <= h1; h++) {
            sync_host_block_prot_locked(vm, h);
        }
        prot_unlock();
        return;
    }
    if (on) {
        /* marked first: a fault meanwhile finds its page marked */
        for (uint32_t i = 0; i < n; i++) {
            __atomic_store_n(&g_na[page + i], 1, __ATOMIC_RELEASE);
        }
        prot_views(vm, page, n, PROT_NONE);
        return;
    }
    /* back to what write tracking wants, in runs of the same */
    for (uint32_t i = 0; i < n;) {
        const uint8_t wp = __atomic_load_n(&vm->wp[page + i], __ATOMIC_ACQUIRE);
        uint32_t k = 1;
        while (i + k < n && __atomic_load_n(&vm->wp[page + i + k], __ATOMIC_ACQUIRE) == wp) {
            k++;
        }
        prot_views(vm, page + i, k, wp == NC_WP_CLEAN ? PROT_READ : PROT_READ | PROT_WRITE);
        i += k;
    }
    for (uint32_t i = 0; i < n; i++) {
        __atomic_store_n(&g_na[page + i], 0, __ATOMIC_RELEASE);
    }
}

bool nc_vm_is_split_va(const NcVm *vm, uint32_t va)
{
    if (vm->host_page <= NC_PAGE || !vm->slot_pa || is_window_va(vm, va)) {
        return false;
    }
    return vm->slot_pa[va / vm->host_page] == NC_SLOT_SPLIT;
}

bool nc_vm_host_page_has_noaccess(const NcVm *vm, uint32_t pa)
{
    if (!g_na || pa >= vm->ram_size) {
        return false;
    }
    if (vm->host_page <= NC_PAGE) {
        return __atomic_load_n(&g_na[pa / NC_PAGE], __ATOMIC_ACQUIRE) != 0;
    }
    const uint32_t sub = host_sub_pages(vm);
    const uint32_t base_p = (pa / vm->host_page) * sub;
    for (uint32_t k = 0; k < sub; k++) {
        if (__atomic_load_n(&g_na[base_p + k], __ATOMIC_ACQUIRE)) {
            return true;
        }
    }
    return false;
}

bool nc_vm_host_page_has_wp(const NcVm *vm, uint32_t pa)
{
    if (pa >= vm->ram_size) {
        return false;
    }
    if (vm->host_page <= NC_PAGE) {
        return __atomic_load_n(&vm->wp[pa / NC_PAGE], __ATOMIC_ACQUIRE) != 0;
    }
    const uint32_t sub = host_sub_pages(vm);
    const uint32_t base_p = (pa / vm->host_page) * sub;
    for (uint32_t k = 0; k < sub; k++) {
        if (__atomic_load_n(&vm->wp[base_p + k], __ATOMIC_ACQUIRE) != 0) {
            return true;
        }
    }
    return false;
}

void nc_vm_open_host_view(NcVm *vm, uint32_t pa, void *at, bool all_views)
{
    const uint32_t hp = vm->host_page;
    const uint32_t sub = host_sub_pages(vm);
    const uint32_t h = pa / hp;
    const uint32_t base_p = h * sub;
    prot_lock();
    for (uint32_t k = 0; k < sub; k++) {
        const uint32_t p = base_p + k;
        if (__atomic_load_n(&vm->wp[p], __ATOMIC_ACQUIRE) != 0) {
            __atomic_store_n(&vm->wp[p], all_views ? 0 : NC_WP_WRITTEN, __ATOMIC_RELEASE);
        }
    }
    /* 若并发线程刚置起同块 g_na，必须保持 PROT_NONE，不可盲目放开读写 */
    bool any_na = false;
    for (uint32_t k = 0; k < sub && g_na; k++) {
        if (__atomic_load_n(&g_na[base_p + k], __ATOMIC_ACQUIRE)) {
            any_na = true;
            break;
        }
    }
    if (any_na || all_views) {
        sync_host_block_prot_locked(vm, h);
    } else {
        void *page = (void *)((uintptr_t)at & ~(uintptr_t)(hp - 1u));
        if (mprotect(page, hp, PROT_READ | PROT_WRITE) != 0) {
            for (uint32_t k = 0; k < sub; k++) {
                __atomic_store_n(&vm->wp[base_p + k], 0, __ATOMIC_RELEASE);
            }
            sync_host_block_prot_locked(vm, h);
        }
    }
    prot_unlock();
}

bool nc_vm_noaccess_has(NcVm *vm, uint32_t pa)
{
    return g_na && pa < vm->ram_size && __atomic_load_n(&g_na[pa / NC_PAGE], __ATOMIC_ACQUIRE);
}

void nc_vm_protect_page(NcVm *vm, uint32_t pa, bool ro)
{
    nc_vm_protect_pages(vm, pa & ~(NC_PAGE - 1), 1, ro);
}

bool nc_vm_unmap(NcVm *vm, uint32_t va, uint32_t len)
{
    if (vm->host_page > NC_PAGE) {
        if ((va | len) & (NC_PAGE - 1) || (uint64_t)va + len > (1ull << 32)) {
            return false;
        }
        const uint32_t hp = vm->host_page;
        const uint32_t sub = host_sub_pages(vm);
        if (va == NC_CONTIG_WINDOW || va == NC_GPU_WINDOW) {
            if ((va | len) & (hp - 1u)) {
                return false;
            }
            void *want = vm->base + va;
            if (mmap(want, len, PROT_NONE, MAP_PRIVATE | MAP_ANONYMOUS | MAP_FIXED | MAP_NORESERVE, -1, 0) != want) {
                return false;
            }
            for (uint32_t off = 0; off < len; off += NC_PAGE) {
                vm->pte[(va + off) / NC_PAGE] = 0;
            }
            return true;
        }
        for (uint32_t off = 0; off < len;) {
            const uint32_t cur_va = va + off;
            const uint32_t vslot = cur_va / hp;
            const uint32_t slot_va = vslot * hp;
            const uint32_t slot_left = hp - (cur_va & (hp - 1u));
            const uint32_t chunk = (len - off) < slot_left ? (len - off) : slot_left;
            for (uint32_t k = 0; k < chunk; k += NC_PAGE) {
                const uint32_t pva = cur_va + k;
                const uint32_t e = vm->pte[pva / NC_PAGE];
                if ((e & NC_PTE_VALID) && vm->rmap[e / NC_PAGE] == pva) {
                    vm->rmap[e / NC_PAGE] = 0;
                }
                vm->pte[pva / NC_PAGE] = 0;
                vm->slot_mask[vslot] &= (uint8_t)~(1u << ((pva & (hp - 1u)) / NC_PAGE));
            }
            if (vm->slot_mask[vslot] == 0) {
                const uint32_t old_spa = vm->slot_pa[vslot];
                if (old_spa < vm->ram_size) {
                    if (mmap(vm->base + slot_va, hp, PROT_NONE, MAP_PRIVATE | MAP_ANONYMOUS | MAP_FIXED | MAP_NORESERVE,
                             -1, 0) != vm->base + slot_va) {
                        return false;
                    }
                    const uint32_t h = old_spa / hp;
                    if (vm->hblock_va[h] == slot_va) {
                        for (uint32_t k = 0; k < sub; k++) {
                            const uint32_t p = h * sub + k;
                            if (vm->page_used[p] == NC_PAGE_SLOT_HOLD) {
                                vm->page_used[p] = 0;
                            }
                        }
                        vm->hblock_va[h] = NC_SLOT_EMPTY;
                    }
                }
                vm->slot_pa[vslot] = NC_SLOT_EMPTY;
            }
            off += chunk;
        }
        return true;
    }
    void *want = vm->base + va;
    if (mmap(want, len, PROT_NONE, MAP_PRIVATE | MAP_ANONYMOUS | MAP_FIXED | MAP_NORESERVE, -1,
             0) != want) {
        return false;
    }
    for (uint32_t off = 0; off < len; off += NC_PAGE) {
        const uint32_t e = vm->pte[(va + off) / NC_PAGE];
        if ((e & NC_PTE_VALID) && vm->rmap[e / NC_PAGE] == va + off) {
            vm->rmap[e / NC_PAGE] = 0;
        }
        vm->pte[(va + off) / NC_PAGE] = 0;
    }
    return true;
}

/* A page an address still maps, handed out again: its owner and the new one
 * both write it (the new one zeroes it, mostly). Logged, the first 16, with
 * the caller as an offset in this library (llvm-addr2line). */
static void check_unmapped(const NcVm *vm, uint32_t p, uint32_t pages, void *ra)
{
    static unsigned warned;
    for (uint32_t i = 0; i < pages && warned < 16; i++) {
        const uint32_t va = vm->rmap[p + i];
        if (va && vm->pte[va / NC_PAGE] == (((p + i) * NC_PAGE) | NC_PTE_VALID)) {
            warned++;
            Dl_info di;
            const uintptr_t base = dladdr((void *)check_unmapped, &di) ? (uintptr_t)di.dli_fbase : 0;
            nc_log("haku-based-mac-native", "vm: allocated pa %08x (of %u pages) while %08x still maps it, from +%lx",
                   (p + i) * NC_PAGE, pages, va, (unsigned long)((uintptr_t)ra - base));
        }
    }
}

uint32_t nc_vm_alloc_phys_ex(NcVm *vm, uint32_t len, uint32_t lo, uint32_t hi, uint32_t align,
                             bool top_down)
{
    const uint32_t pages = nc_align_up(len ? len : 1, NC_PAGE) / NC_PAGE;
    const uint32_t step = (align > NC_PAGE ? align : NC_PAGE) / NC_PAGE;
    const uint32_t first = nc_align_up(lo, step * NC_PAGE) / NC_PAGE;
    const uint32_t last = (hi && hi < vm->ram_size ? hi : vm->ram_size) / NC_PAGE;
    if (last < pages || first > last - pages) {
        return UINT32_MAX;
    }
    const uint32_t top = (last - pages) / step * step;
    /* A window [p, p + pages) that meets a used page u fails, and so does
     * every other window over u: the next candidate is the first past u
     * (bottom-up) or the last that ends at u (top-down), not the next step.
     * Stepping one alignment at a time rescanned the run for every start:
     * The Warriors sizes its heap with ~2000 requests larger than the free
     * run, ~13 ms each that way. */
    uint32_t p = top_down ? top : first;
    for (;;) {
        if (p < first || p > top) {
            return UINT32_MAX;
        }
        uint32_t run = 0;
        while (run < pages && !vm->page_used[p + run]) {
            run++;
        }
        if (run == pages) {
            check_unmapped(vm, p, pages, __builtin_return_address(0));
            memset(vm->page_used + p, 1, pages);
            return p * NC_PAGE;
        }
        const uint32_t u = p + run;     /* the used page */
        if (top_down) {
            if (u < pages) {
                return UINT32_MAX;
            }
            const uint32_t q = (u - pages) / step * step;
            if (q >= p) {               /* (can't happen: u < p + pages) */
                return UINT32_MAX;
            }
            p = q;
        } else {
            p = (u + 1 + step - 1) / step * step;
        }
    }
}

static uint32_t free_pages(const NcVm *vm);

void nc_vm_free_phys(NcVm *vm, uint32_t pa, uint32_t len)
{
    const uint32_t pages = nc_align_up(len, NC_PAGE) / NC_PAGE;
    if ((uint64_t)pa + (uint64_t)pages * NC_PAGE <= vm->ram_size) {
        for (uint32_t p = pa / NC_PAGE; p < pa / NC_PAGE + pages; p++) {
            /* A page freed while an address still maps it is handed out twice. */
            const uint32_t va = vm->rmap[p];
            if (va && vm->pte[va / NC_PAGE] == ((p * NC_PAGE) | NC_PTE_VALID)) {
                static unsigned s_warned;
                if (s_warned++ < 16) {
                    nc_log("haku-based-mac-native", "vm: pa %08x freed while %08x still maps it", p * NC_PAGE, va);
                }
            }
        }
        if (vm->host_page > NC_PAGE) {
            const uint32_t sub = host_sub_pages(vm);
            for (uint32_t p = pa / NC_PAGE; p < pa / NC_PAGE + pages; p++) {
                /* 若物理页所在的 16 KiB 块仍绑定在活跃直通槽上，保留占位待同槽复用或整槽解映射回收 */
                vm->page_used[p] = vm->hblock_va[p / sub] != NC_SLOT_EMPTY ? NC_PAGE_SLOT_HOLD : 0;
                vm->pin[p] = 0;
            }
        } else {
            memset(vm->page_used + pa / NC_PAGE, 0, pages);
            memset(vm->pin + pa / NC_PAGE, 0, pages);
        }
        if (nc_vm_free_hook) {
            nc_vm_free_hook(pa, pages * NC_PAGE);
        }
    }
}

void nc_vm_pin(NcVm *vm, uint32_t pa, bool known, int lock)
{
    if (pa >= vm->ram_size) {
        return;
    }
    uint8_t *p = &vm->pin[pa / NC_PAGE];
    const unsigned count = *p & 0x7Fu;
    if (lock > 0 && count < 0x7F) {
        *p = (uint8_t)((*p & NC_PIN_KNOWN) | (count + 1));
    } else if (lock < 0 && count) {
        *p = (uint8_t)((*p & NC_PIN_KNOWN) | (count - 1));
    }
    if (known) {
        *p |= NC_PIN_KNOWN;
    }
}

/* A used page that can move: mapped at exactly the one VA its reverse map
 * names, not pinned, with guest access (without it, its RAM is older than
 * what the HLE puts there at the next access: nc_vm_noaccess). Tracked
 * pages move too (relocate). */
static bool movable(const NcVm *vm, uint32_t p)
{
    const uint32_t va = vm->rmap[p];
    return va && !vm->pin[p] && !(g_na && g_na[p]) && vm->pte[va / NC_PAGE] == ((p * NC_PAGE) | NC_PTE_VALID);
}

/* A free page a moved one can go to: one without guest access may still get
 * what the HLE owes it. */
static bool takes_move(const NcVm *vm, uint32_t p)
{
    return !vm->page_used[p] && !(g_na && g_na[p]);
}

/* Movable page q's contents, and the VA mapping it, to free page `to`.
 * Write tracking follows physical pages, freed ones too, and the HLE knows
 * them by physical address: GPU work may still read either page in place,
 * and what the HLE saw in them is neither page's contents from here on (q
 * goes to the new block, `to` holds the VA's page). A tracked one waits for
 * that GPU work, and both are reported written: dirty, untracked. Copied
 * unreported, a page took over the tracking of what `to` held, faulted as
 * the guest wrote it and never moved again: Project Gotham Racing 2's
 * image pages, moved out of earlier blocks' way onto freed textures,
 * left no window for its attract replay's 20 MiB. */
static bool relocate(NcVm *vm, uint32_t q, uint32_t to)
{
    const bool tracked = vm->wp[q] || vm->wp[to];
    if (tracked && nc_vm_dma.fence) {
        const uint64_t a = nc_vm_dma.fence(q * NC_PAGE, NC_PAGE), b = nc_vm_dma.fence(to * NC_PAGE, NC_PAGE);
        nc_vm_dma.wait(a > b ? a : b);
    }
    const uint32_t va = vm->rmap[q];
    memcpy(vm->phys + (size_t)to * NC_PAGE, vm->phys + (size_t)q * NC_PAGE, NC_PAGE);
    vm->page_used[to] = 1;
    if (!nc_vm_map(vm, va, to * NC_PAGE, NC_PAGE)) {
        vm->page_used[to] = 0;
        return false;
    }
    vm->rmap[q] = 0;
    vm->page_used[q] = 0;
    if (tracked && nc_vm_dma.wrote) {
        nc_vm_dma.wrote(q * NC_PAGE, NC_PAGE);
        nc_vm_dma.wrote(to * NC_PAGE, NC_PAGE);
    }
    return true;
}

/* 16 KiB 宿主页模式下按整块 16 KiB 判定是否可搬迁（直通槽必须整块同去同留） */
static bool host_block_movable(const NcVm *vm, uint32_t h)
{
    const uint32_t hp = vm->host_page;
    const uint32_t sub = host_sub_pages(vm);
    const uint32_t base_p = h * sub;
    const uint32_t hva = vm->hblock_va[h];
    if (hva == NC_SLOT_EMPTY) {
        /* 非直通块：仅允许 Split 槽内的单页可搬，或未映射页跳过；若外部非绑定槽直通则拒搬 */
        for (uint32_t k = 0; k < sub; k++) {
            const uint32_t p = base_p + k;
            if (!vm->page_used[p]) {
                continue;
            }
            if (!movable(vm, p)) {
                return false;
            }
            if (!nc_vm_is_split_va(vm, vm->rmap[p])) {
                return false;
            }
        }
        return true;
    }
    if (vm->slot_pa[hva / hp] != h * hp) {
        return false;
    }
    for (uint32_t k = 0; k < sub; k++) {
        const uint32_t p = base_p + k;
        if (g_na && g_na[p]) {
            return false;
        }
        if (vm->page_used[p] == 0 || vm->page_used[p] == NC_PAGE_SLOT_HOLD) {
            continue;
        }
        if (vm->pin[p]) {
            return false;
        }
        const uint32_t va = vm->rmap[p];
        if (!va || (va & ~(hp - 1u)) != hva || vm->pte[va / NC_PAGE] != ((p * NC_PAGE) | NC_PTE_VALID)) {
            return false;
        }
    }
    return true;
}

static bool host_block_takes_move(const NcVm *vm, uint32_t h)
{
    const uint32_t sub = host_sub_pages(vm);
    const uint32_t base_p = h * sub;
    if (vm->hblock_va[h] != NC_SLOT_EMPTY) {
        return false;
    }
    for (uint32_t k = 0; k < sub; k++) {
        if (!takes_move(vm, base_p + k)) {
            return false;
        }
    }
    return true;
}

static bool relocate_host_block(NcVm *vm, uint32_t from_h, uint32_t to_h)
{
    const uint32_t hp = vm->host_page;
    const uint32_t sub = host_sub_pages(vm);
    const uint32_t from_pa = from_h * hp;
    const uint32_t to_pa = to_h * hp;
    const uint32_t slot_va = vm->hblock_va[from_h];
    const uint32_t vslot = slot_va / hp;

    bool tracked = false;
    for (uint32_t k = 0; k < sub; k++) {
        if (vm->wp[from_h * sub + k] || vm->wp[to_h * sub + k]) {
            tracked = true;
            break;
        }
    }
    if (tracked && nc_vm_dma.fence) {
        const uint64_t a = nc_vm_dma.fence(from_pa, hp);
        const uint64_t b = nc_vm_dma.fence(to_pa, hp);
        nc_vm_dma.wait(a > b ? a : b);
    }

    /* 通过 vm->phys 执行宿主机物理内存拷贝，避开任何 guest 视图保护 */
    memcpy(vm->phys + to_pa, vm->phys + from_pa, hp);
    if (mmap(vm->base + slot_va, hp, PROT_READ | PROT_WRITE, MAP_SHARED | MAP_FIXED, vm->ram_fd, to_pa) !=
        vm->base + slot_va) {
        return false;
    }

    for (uint32_t k = 0; k < sub; k++) {
        const uint32_t fp = from_h * sub + k;
        const uint32_t tp = to_h * sub + k;
        const uint8_t used = vm->page_used[fp];
        vm->page_used[tp] = used;
        if (used == 1) {
            const uint32_t pva = slot_va + k * NC_PAGE;
            vm->pte[pva / NC_PAGE] = (tp * NC_PAGE) | NC_PTE_VALID;
            vm->rmap[tp] = pva;
            vm->rmap[fp] = 0;
        }
        vm->page_used[fp] = 0;
    }
    vm->hblock_va[to_h] = slot_va;
    vm->hblock_va[from_h] = NC_SLOT_EMPTY;
    vm->slot_pa[vslot] = to_pa;

    prot_lock();
    sync_host_block_prot_locked(vm, to_h);
    sync_host_block_prot_locked(vm, from_h);
    prot_unlock();

    if (tracked && nc_vm_dma.wrote) {
        nc_vm_dma.wrote(from_pa, hp);
        nc_vm_dma.wrote(to_pa, hp);
    }
    return true;
}

/* 将物理页面 q（及其可能所属的直通 16 KiB 块）迁离目标窗口 [win_lo, win_hi) */
static uint32_t relocate_window_blocks_up(NcVm *vm, uint32_t win_lo, uint32_t win_hi, uint32_t *moved)
{
    const uint32_t sub = host_sub_pages(vm);
    const uint32_t ram_pages = vm->ram_size / NC_PAGE;
    const uint32_t nhblocks = vm->ram_size / vm->host_page;
    /* 第一遍先搬整块直通槽，保证它们拿到完整空闲 16 KiB 块且不被 Split 散页提前拆散 */
    uint32_t to_h = 0;
    for (uint32_t p = win_lo; p < win_hi;) {
        if (!vm->page_used[p]) {
            p++;
            continue;
        }
        const uint32_t h = p / sub;
        if (vm->hblock_va[h] != NC_SLOT_EMPTY) {
            while (to_h < nhblocks && (!host_block_takes_move(vm, to_h) ||
                                       ((to_h + 1) * sub > win_lo && to_h * sub < win_hi))) {
                to_h++;
            }
            if (to_h >= nhblocks || !relocate_host_block(vm, h, to_h)) {
                return 0;
            }
            *moved += sub;
            p = (h + 1) * sub;
            continue;
        }
        p++;
    }
    /* 第二遍再搬剩余的 Split 单页到普通空闲页（优先已有部分占用的半空块） */
    uint32_t to_p = 0;
    for (uint32_t p = win_lo; p < win_hi; p++) {
        if (!vm->page_used[p]) {
            continue;
        }
        while (to_p < ram_pages && (!takes_move(vm, to_p) || vm->hblock_va[to_p / sub] != NC_SLOT_EMPTY ||
                                    (to_p >= win_lo && to_p < win_hi))) {
            to_p++;
        }
        if (to_p >= ram_pages || !relocate(vm, p, to_p)) {
            return 0;
        }
        (*moved)++;
    }
    return 1;
}

static bool window_16k_can_move(const NcVm *vm, uint32_t win_lo, uint32_t win_hi, uint32_t *need_blocks,
                                uint32_t *need_single)
{
    const uint32_t sub = host_sub_pages(vm);
    uint32_t nb = 0, ns = 0;
    uint32_t last_h = UINT32_MAX;
    for (uint32_t p = win_lo; p < win_hi; p++) {
        if (!vm->page_used[p]) {
            continue;
        }
        const uint32_t h = p / sub;
        if (vm->hblock_va[h] != NC_SLOT_EMPTY) {
            if (h != last_h) {
                if (!host_block_movable(vm, h)) {
                    return false;
                }
                last_h = h;
                nb++;
            }
        } else {
            if (!movable(vm, p) || !nc_vm_is_split_va(vm, vm->rmap[p])) {
                return false;
            }
            ns++;
        }
    }
    *need_blocks = nb;
    *need_single = ns;
    return true;
}

static bool outside_has_room_16k(const NcVm *vm, uint32_t win_lo, uint32_t win_hi, uint32_t need_blocks,
                                 uint32_t need_single)
{
    const uint32_t sub = host_sub_pages(vm);
    const uint32_t nhblocks = vm->ram_size / vm->host_page;
    uint32_t free_blk = 0, free_extra = 0;
    for (uint32_t h = 0; h < nhblocks; h++) {
        if ((h + 1) * sub > win_lo && h * sub < win_hi) {
            continue;
        }
        if (host_block_takes_move(vm, h)) {
            free_blk++;
        } else if (vm->hblock_va[h] == NC_SLOT_EMPTY) {
            for (uint32_t k = 0; k < sub; k++) {
                free_extra += takes_move(vm, h * sub + k);
            }
        }
    }
    if (free_blk < need_blocks) {
        return false;
    }
    return (free_blk - need_blocks) * sub + free_extra >= need_single;
}

uint32_t nc_vm_alloc_phys_compact(NcVm *vm, uint32_t len, uint32_t lo, uint32_t hi, uint32_t align, uint32_t *moved)
{
    *moved = 0;
    const uint32_t pages = nc_align_up(len ? len : 1, NC_PAGE) / NC_PAGE;
    const uint32_t step = (align > NC_PAGE ? align : NC_PAGE) / NC_PAGE;
    const uint32_t first = nc_align_up(lo, step * NC_PAGE) / NC_PAGE;
    const uint32_t last = (hi && hi < vm->ram_size ? hi : vm->ram_size) / NC_PAGE;
    if (last < pages || first > last - pages) {
        return UINT32_MAX;
    }
    if (vm->host_page > NC_PAGE) {
        uint32_t best = UINT32_MAX, best_cost = UINT32_MAX;
        for (int64_t s = (int64_t)((last - pages) / step * step); s >= first; s -= step) {
            const uint32_t wl = (uint32_t)s, wh = wl + pages;
            uint32_t nb = 0, ns = 0;
            if (!window_16k_can_move(vm, wl, wh, &nb, &ns)) {
                continue;
            }
            const uint32_t cost = nb * host_sub_pages(vm) + ns;
            if (cost < best_cost && outside_has_room_16k(vm, wl, wh, nb, ns)) {
                best = wl;
                best_cost = cost;
            }
        }
        if (best == UINT32_MAX || !relocate_window_blocks_up(vm, best, best + pages, moved)) {
            return UINT32_MAX;
        }
        check_unmapped(vm, best, pages, __builtin_return_address(0));
        memset(vm->page_used + best, 1, pages);
        return best * NC_PAGE;
    }
    const uint32_t free_all = free_pages(vm);
    /* The window needing the fewest moves, the highest of equals. */
    uint32_t best = UINT32_MAX, best_used = UINT32_MAX;
    for (int64_t s = (int64_t)((last - pages) / step * step); s >= first; s -= step) {
        uint32_t used = 0;
        bool ok = true;
        for (uint32_t i = 0; i < pages && ok; i++) {
            const uint32_t p = (uint32_t)s + i;
            if (vm->page_used[p]) {
                ok = movable(vm, p);
                used++;
            }
        }
        if (ok && free_all - (pages - used) >= used && used < best_used) {
            best = (uint32_t)s;
            best_used = used;
        }
    }
    if (best == UINT32_MAX) {
        return UINT32_MAX;
    }
    /* Each used page goes to the lowest free page outside the window, anywhere
     * in RAM: the range bounds the new block, not the virtual pages moved out
     * of its way (a 16 MiB bound ran the search to page `last`, in use, and
     * mapped two addresses onto it: Blinx's model data). */
    const uint32_t ram_pages = vm->ram_size / NC_PAGE;
    uint32_t to = 0;
    for (uint32_t p = best; p < best + pages; p++) {
        if (!vm->page_used[p]) {
            continue;
        }
        while (to < ram_pages && (!takes_move(vm, to) || (to >= best && to < best + pages))) {
            to++;
        }
        if (to >= ram_pages || !relocate(vm, p, to)) {
            return UINT32_MAX;
        }
        (*moved)++;
    }
    memset(vm->page_used + best, 1, pages);
    return best * NC_PAGE;
}

/* As the Xbox kernel's MmAllocateContiguousMemory: the highest window in
 * [lo, hi) whose pages are free or can move, the ones that can moved to the
 * highest free pages outside it (below the top reserve while there are
 * any). What never moves (contiguous blocks, the kernel's own) packs at the
 * top of RAM, virtual memory below it, and what is free gathers in one run
 * at the bottom. Taking only free windows put such blocks under the virtual
 * pages (which take the highest free pages first), and once the memory
 * around them was freed they were stranded in the middle: Fable's new game
 * asks for 6.7 MiB with 15 MiB free, and a 56 KiB contiguous block and a
 * 24 KiB kernel block at 0x650000 left no window. */
uint32_t nc_vm_alloc_phys_top(NcVm *vm, uint32_t len, uint32_t lo, uint32_t hi, uint32_t align, uint32_t *moved)
{
    *moved = 0;
    const uint32_t pages = nc_align_up(len ? len : 1, NC_PAGE) / NC_PAGE;
    const uint32_t step = (align > NC_PAGE ? align : NC_PAGE) / NC_PAGE;
    const uint32_t first = nc_align_up(lo, step * NC_PAGE) / NC_PAGE;
    const uint32_t last = (hi && hi < vm->ram_size ? hi : vm->ram_size) / NC_PAGE;
    if (last < pages || first > last - pages) {
        return UINT32_MAX;
    }
    if (vm->host_page > NC_PAGE) {
        const uint32_t sub = host_sub_pages(vm);
        uint32_t p = (last - pages) / step * step;
        for (;;) {
            if (p < first) {
                return UINT32_MAX;
            }
            uint32_t i = pages;
            for (; i > 0; i--) {
                const uint32_t q = p + i - 1;
                if (!vm->page_used[q]) {
                    continue;
                }
                const uint32_t h = q / sub;
                if (vm->hblock_va[h] != NC_SLOT_EMPTY) {
                    if (!host_block_movable(vm, h)) {
                        break;
                    }
                } else if (!movable(vm, q) || !nc_vm_is_split_va(vm, vm->rmap[q])) {
                    break;
                }
            }
            if (i == 0) {
                break;
            }
            const uint32_t u = p + i - 1;
            if (u < first + pages) {
                return UINT32_MAX;
            }
            p = (u - pages) / step * step;
        }
        uint32_t nb = 0, ns = 0;
        if (!window_16k_can_move(vm, p, p + pages, &nb, &ns) || !outside_has_room_16k(vm, p, p + pages, nb, ns)) {
            return UINT32_MAX;
        }
        const uint32_t ram_pages = vm->ram_size / NC_PAGE;
        const uint32_t nhblocks = vm->ram_size / vm->host_page;
        const uint32_t below = NC_TOP_RESERVE / NC_PAGE < ram_pages ? ram_pages - NC_TOP_RESERVE / NC_PAGE : ram_pages;
        const uint32_t below_h = below / sub;
        int64_t to_h = below_h;
        bool res_h = false;
        for (uint32_t q = p; q < p + pages;) {
            if (!vm->page_used[q]) {
                q++;
                continue;
            }
            const uint32_t h = q / sub;
            if (vm->hblock_va[h] != NC_SLOT_EMPTY) {
                for (;;) {
                    if (--to_h < (res_h ? (int64_t)below_h : 0)) {
                        if (res_h) {
                            return UINT32_MAX;
                        }
                        res_h = true;
                        to_h = nhblocks;
                        continue;
                    }
                    const uint32_t th = (uint32_t)to_h;
                    if (host_block_takes_move(vm, th) && ((th + 1) * sub <= p || th * sub >= p + pages)) {
                        break;
                    }
                }
                if (!relocate_host_block(vm, h, (uint32_t)to_h)) {
                    return UINT32_MAX;
                }
                *moved += sub;
                q = (h + 1) * sub;
                continue;
            }
            q++;
        }
        int64_t to_p = below;
        bool res_p = false;
        for (uint32_t q = p; q < p + pages; q++) {
            if (!vm->page_used[q]) {
                continue;
            }
            for (;;) {
                if (--to_p < (res_p ? (int64_t)below : 0)) {
                    if (res_p) {
                        return UINT32_MAX;
                    }
                    res_p = true;
                    to_p = ram_pages;
                    continue;
                }
                if (takes_move(vm, (uint32_t)to_p) && vm->hblock_va[to_p / sub] == NC_SLOT_EMPTY &&
                    (to_p < p || to_p >= p + pages)) {
                    break;
                }
            }
            if (!relocate(vm, q, (uint32_t)to_p)) {
                return UINT32_MAX;
            }
            (*moved)++;
        }
        check_unmapped(vm, p, pages, __builtin_return_address(0));
        memset(vm->page_used + p, 1, pages);
        return p * NC_PAGE;
    }
    /* A window over a page that can't move fails, and so does every other
     * window over it: the next candidate is the highest that ends below it,
     * so each page is looked at once. */
    uint32_t p = (last - pages) / step * step, used;
    for (;;) {
        if (p < first) {
            return UINT32_MAX;
        }
        uint32_t i = pages;
        used = 0;
        for (; i > 0; i--) {
            const uint32_t q = p + i - 1;
            if (vm->page_used[q]) {
                if (!movable(vm, q)) {
                    break;
                }
                used++;
            }
        }
        if (i == 0) {
            break;
        }
        const uint32_t u = p + i - 1;   /* the page that can't move */
        if (u < first + pages) {
            return UINT32_MAX;
        }
        p = (u - pages) / step * step;
    }
    if (used && free_pages(vm) - (pages - used) < used) {
        return UINT32_MAX;              /* nowhere to move them */
    }
    const uint32_t ram_pages = vm->ram_size / NC_PAGE;
    const uint32_t below = NC_TOP_RESERVE / NC_PAGE < ram_pages ? ram_pages - NC_TOP_RESERVE / NC_PAGE : ram_pages;
    int64_t to = below;
    bool reserve = false;
    for (uint32_t q = p; used && q < p + pages; q++) {
        if (!vm->page_used[q]) {
            continue;
        }
        for (;;) {
            if (--to < (reserve ? (int64_t)below : 0)) {
                if (reserve) {
                    return UINT32_MAX;
                }
                reserve = true;         /* then in the reserve */
                to = ram_pages;
                continue;
            }
            if (takes_move(vm, (uint32_t)to) && (to < p || to >= p + pages)) {
                break;
            }
        }
        if (!relocate(vm, q, (uint32_t)to)) {
            return UINT32_MAX;
        }
        (*moved)++;
    }
    check_unmapped(vm, p, pages, __builtin_return_address(0));
    memset(vm->page_used + p, 1, pages);
    return p * NC_PAGE;
}

bool nc_vm_claim_phys(NcVm *vm, uint32_t pa, uint32_t len)
{
    if ((pa | len) & (NC_PAGE - 1) || (uint64_t)pa + len > vm->ram_size) {
        return false;
    }
    for (uint32_t p = pa / NC_PAGE; p < (pa + len) / NC_PAGE; p++) {
        if (vm->page_used[p]) {
            return false;
        }
        vm->page_used[p] = 1;
    }
    return true;
}

/* The smallest free run in pages [first, last) of at least want pages
 * (the highest of equals): its first page, its length in *run. */
static uint32_t smallest_run(const NcVm *vm, uint32_t first, uint32_t last, uint32_t want, uint32_t *run)
{
    uint32_t best = UINT32_MAX, best_len = UINT32_MAX;
    for (uint32_t p = first; p < last;) {
        if (vm->page_used[p]) {
            p++;
            continue;
        }
        uint32_t q = p;
        while (q < last && !vm->page_used[q]) {
            q++;
        }
        if (q - p >= want && q - p <= best_len) {
            best = p;
            best_len = q - p;
        }
        p = q;
    }
    *run = best_len;
    return best;
}

/* Best fit: the smallest free run that holds it, so that small and
 * long-lived allocations (page tables) fill holes and leave the
 * large runs whole for MmAllocateContiguousMemory; from the top end of the
 * run, the highest of equals, so the kernel's own memory stays high (low RAM
 * is the title's: nc_vm_alloc_at; the pool's first range sits just above
 * the kernel, kernel.c POOL_BASE). */
uint32_t nc_vm_alloc_phys(NcVm *vm, uint32_t len, uint32_t lo, uint32_t hi)
{
    const uint32_t pages = nc_align_up(len ? len : 1, NC_PAGE) / NC_PAGE;
    const uint32_t first = lo / NC_PAGE, last = (hi < vm->ram_size ? hi : vm->ram_size) / NC_PAGE;
    uint32_t run;
    uint32_t p = smallest_run(vm, first, last, pages, &run);
    if (p == UINT32_MAX) {
        return UINT32_MAX;
    }
    p += run - pages;
    check_unmapped(vm, p, pages, __builtin_return_address(0));
    memset(vm->page_used + p, 1, pages);
    return p * NC_PAGE;
}

/* The kernel's own blocks of more than a page (large Ex blocks, pool chunks)
 * never move (they are reached through the contiguous window): placed as a
 * contiguous allocation (nc_vm_alloc_phys_top), below the top reserve if
 * they can. */
uint32_t nc_vm_alloc_phys_high(NcVm *vm, uint32_t len)
{
    uint32_t moved;
    const uint32_t pa = nc_vm_alloc_phys_top(vm, len, 0, vm->ram_size - NC_TOP_RESERVE, NC_PAGE, &moved);
    return pa != UINT32_MAX ? pa : nc_vm_alloc_phys_top(vm, len, 0, vm->ram_size, NC_PAGE, &moved);
}

static uint32_t free_pages(const NcVm *vm)
{
    uint32_t n = 0;
    for (uint32_t p = 0; p < vm->ram_size / NC_PAGE; p++) {
        n += !vm->page_used[p];
    }
    return n;
}

uint32_t nc_vm_free_bytes(const NcVm *vm)
{
    return free_pages(vm) * NC_PAGE;
}

void nc_vm_free_runs(const NcVm *vm, char *buf, size_t len)
{
    const uint32_t pages = vm->ram_size / NC_PAGE;
    uint32_t runs = 0, largest = 0;
    int n = 0;
    buf[0] = 0;
    for (uint32_t p = 0; p < pages;) {
        if (vm->page_used[p]) {
            p++;
            continue;
        }
        uint32_t q = p;
        while (q < pages && !vm->page_used[q]) {
            q++;
        }
        runs++;
        largest = q - p > largest ? q - p : largest;
        if (q - p >= 16 && n >= 0 && (size_t)n < len - 40) { /* runs of 64 KiB or more */
            n += snprintf(buf + n, len - (size_t)n, " %x+%uK", p * NC_PAGE, (q - p) * (NC_PAGE >> 10));
        }
        p = q;
    }
    if (n >= 0 && (size_t)n < len - 48) {
        snprintf(buf + n, len - (size_t)n, " | %u runs, largest %u KiB", runs, largest * (NC_PAGE >> 10));
    }
}

/* Zeroed pages at va. With pa_out the memory is one physical run; without,
 * any free pages back it: the highest free pages first, below the top
 * NC_TOP_RESERVE (the GPU's instance memory), so that virtual memory packs at
 * the top of RAM with the contiguous allocations (which also come from the
 * top) and what is free gathers in one run at the bottom (pages strewn over
 * RAM left Fable no 3.6 MiB run with 7 MiB free). Low RAM stays free for the
 * title, as on the Xbox: Halo asks for its game state at physical 0x61000,
 * just above the kernel, and 0x3A6000 (25 MiB in all) at start, after its
 * image, heap and stacks have their pages. */
/* 为 16 KiB 模式在高端优先（低于 NC_TOP_RESERVE，不足再试保留区）申请 1 个或多个连续空闲 16 KiB 物理块 */
static uint32_t alloc_free_host_blocks_high(NcVm *vm, uint32_t want_blocks, uint32_t *got_blocks)
{
    const uint32_t sub = host_sub_pages(vm);
    const uint32_t nhblocks = vm->ram_size / vm->host_page;
    const uint32_t res_blocks = (NC_TOP_RESERVE / vm->host_page) < nhblocks ? (NC_TOP_RESERVE / vm->host_page) : 0;
    uint32_t top = UINT32_MAX;

    for (uint32_t h = nhblocks - res_blocks; h-- > 0;) {
        if (vm->hblock_va[h] == NC_SLOT_EMPTY) {
            bool all_free = true;
            for (uint32_t k = 0; k < sub; k++) {
                if (vm->page_used[h * sub + k]) {
                    all_free = false;
                    break;
                }
            }
            if (all_free) {
                top = h;
                break;
            }
        }
    }
    for (uint32_t h = nhblocks; top == UINT32_MAX && h-- > nhblocks - res_blocks;) {
        if (vm->hblock_va[h] == NC_SLOT_EMPTY) {
            bool all_free = true;
            for (uint32_t k = 0; k < sub; k++) {
                if (vm->page_used[h * sub + k]) {
                    all_free = false;
                    break;
                }
            }
            if (all_free) {
                top = h;
                break;
            }
        }
    }
    if (top == UINT32_MAX) {
        *got_blocks = 0;
        return UINT32_MAX;
    }
    uint32_t q = top + 1, h = top;
    while (h > 0 && (q - h) < want_blocks && vm->hblock_va[h - 1] == NC_SLOT_EMPTY) {
        bool all_free = true;
        for (uint32_t k = 0; k < sub; k++) {
            if (vm->page_used[(h - 1) * sub + k]) {
                all_free = false;
                break;
            }
        }
        if (!all_free) {
            break;
        }
        h--;
    }
    *got_blocks = q - h;
    return h;
}

static void rollback_user_pages(NcVm *vm, uint32_t start_va, const uint32_t *mapped_va, uint32_t n)
{
    (void)start_va;
    for (uint32_t i = 0; i < n; i++) {
        const uint32_t pva = mapped_va[i];
        const uint32_t ppa = nc_vm_phys(vm, pva);
        if (ppa != UINT32_MAX) {
            nc_vm_unmap(vm, pva, NC_PAGE);
            nc_vm_free_phys(vm, ppa & ~(NC_PAGE - 1u), NC_PAGE);
        }
    }
}

bool nc_vm_alloc_user_pages(NcVm *vm, uint32_t va, uint32_t len, bool zero)
{
    len = nc_align_up(len ? len : 1, NC_PAGE);
    if (vm->host_page <= NC_PAGE) {
        for (uint32_t p = va; p < va + len;) {
            if (nc_vm_phys(vm, p) != UINT32_MAX) {
                p += NC_PAGE;
                continue;
            }
            uint32_t run = 0;
            while (p + run < va + len && nc_vm_phys(vm, p + run) == UINT32_MAX) {
                run += NC_PAGE;
            }
            uint32_t piece = run, pa = UINT32_MAX;
            while (piece >= NC_PAGE && (pa = nc_vm_alloc_phys(vm, piece, 0, vm->ram_size)) == UINT32_MAX) {
                piece = piece > NC_PAGE ? nc_align_up(piece / 2, NC_PAGE) : 0;
            }
            if (pa == UINT32_MAX || !nc_vm_map(vm, p, pa, piece)) {
                return false;
            }
            if (zero) {
                memset(vm->phys + pa, 0, piece);
            }
            p += piece;
        }
        return true;
    }

    const uint32_t hp = vm->host_page;
    const uint32_t sub = host_sub_pages(vm);
    const uint32_t va_end = va + len;
    const uint32_t max_pages = len / NC_PAGE;
    uint32_t *rolled = malloc(max_pages * sizeof(uint32_t));
    uint32_t nrolled = 0;
    if (!rolled) {
        return false;
    }

    for (uint32_t cur_va = va; cur_va < va_end;) {
        const uint32_t vslot = cur_va / hp;
        const uint32_t slot_va = vslot * hp;
        const uint32_t slot_end = slot_va + hp < va_end ? slot_va + hp : va_end;
        const uint32_t s_spa = vm->slot_pa[vslot];

        if (s_spa < vm->ram_size) {
            /* 槽复用：物理块已直接映射到本槽，只需把缺失的 HOLD 子页激活为已分配并映射 */
            for (uint32_t pva = cur_va; pva < slot_end; pva += NC_PAGE) {
                if (nc_vm_phys(vm, pva) != UINT32_MAX) {
                    continue;
                }
                const uint32_t k = (pva - slot_va) / NC_PAGE;
                const uint32_t p = (s_spa / NC_PAGE) + k;
                if (vm->page_used[p] == 1) {
                    /* 极罕见：该子页已被别人直接分配；先走 Split 回退分配 */
                    uint32_t pa = nc_vm_alloc_phys(vm, NC_PAGE, 0, vm->ram_size);
                    if (pa == UINT32_MAX || !nc_vm_map(vm, pva, pa, NC_PAGE)) {
                        rollback_user_pages(vm, va, rolled, nrolled);
                        free(rolled);
                        return false;
                    }
                    if (zero) {
                        memset(vm->phys + pa, 0, NC_PAGE);
                    }
                } else {
                    vm->page_used[p] = 1;
                    if (!nc_vm_map(vm, pva, p * NC_PAGE, NC_PAGE)) {
                        vm->page_used[p] = NC_PAGE_SLOT_HOLD;
                        rollback_user_pages(vm, va, rolled, nrolled);
                        free(rolled);
                        return false;
                    }
                    if (zero) {
                        memset(vm->phys + p * NC_PAGE, 0, NC_PAGE);
                    }
                }
                rolled[nrolled++] = pva;
            }
            cur_va = slot_end;
            continue;
        }

        if (s_spa == NC_SLOT_SPLIT) {
            /* 槽位已是 Split 状态：按单页逐个补齐 */
            for (uint32_t pva = cur_va; pva < slot_end; pva += NC_PAGE) {
                if (nc_vm_phys(vm, pva) != UINT32_MAX) {
                    continue;
                }
                const uint32_t pa = nc_vm_alloc_phys(vm, NC_PAGE, 0, vm->ram_size);
                if (pa == UINT32_MAX || !nc_vm_map(vm, pva, pa, NC_PAGE)) {
                    rollback_user_pages(vm, va, rolled, nrolled);
                    free(rolled);
                    return false;
                }
                if (zero) {
                    memset(vm->phys + pa, 0, NC_PAGE);
                }
                rolled[nrolled++] = pva;
            }
            cur_va = slot_end;
            continue;
        }

        /* 空槽：统计连续多少个空槽可一次批量分配连续 16 KiB 块 */
        uint32_t want_slots = 0;
        for (uint32_t sv = slot_va; sv < va_end && vm->slot_pa[sv / hp] == NC_SLOT_EMPTY; sv += hp) {
            want_slots++;
        }
        uint32_t got_blocks = 0;
        const uint32_t start_h = alloc_free_host_blocks_high(vm, want_slots, &got_blocks);
        if (start_h == UINT32_MAX || !got_blocks) {
            /* 连 1 个整 16 KiB 空块都没有时，若连散碎单页也凑不出则失败，否则退化为 Split 单页分配 */
            for (uint32_t pva = cur_va; pva < slot_end; pva += NC_PAGE) {
                if (nc_vm_phys(vm, pva) != UINT32_MAX) {
                    continue;
                }
                const uint32_t pa = nc_vm_alloc_phys(vm, NC_PAGE, 0, vm->ram_size);
                if (pa == UINT32_MAX || !nc_vm_map(vm, pva, pa, NC_PAGE)) {
                    nc_log("haku-based-mac-native", "vm: out of physical memory for %u KiB at %08x (%u KiB free)", len >> 10, va,
                           free_pages(vm) * (NC_PAGE >> 10));
                    rollback_user_pages(vm, va, rolled, nrolled);
                    free(rolled);
                    return false;
                }
                if (zero) {
                    memset(vm->phys + pa, 0, NC_PAGE);
                }
                rolled[nrolled++] = pva;
            }
            cur_va = slot_end;
            continue;
        }

        for (uint32_t b = 0; b < got_blocks; b++) {
            const uint32_t h = start_h + b;
            const uint32_t b_slot_va = slot_va + b * hp;
            const uint32_t b_spa = h * hp;
            const uint32_t b_from = va > b_slot_va ? va : b_slot_va;
            const uint32_t b_to = va_end < b_slot_va + hp ? va_end : b_slot_va + hp;
            const uint32_t k0 = (b_from - b_slot_va) / NC_PAGE;
            const uint32_t k1 = (b_to - b_slot_va) / NC_PAGE;

            vm->hblock_va[h] = b_slot_va;
            for (uint32_t k = 0; k < sub; k++) {
                vm->page_used[h * sub + k] = (k >= k0 && k < k1) ? 1u : NC_PAGE_SLOT_HOLD;
            }
            if (!nc_vm_map(vm, b_from, b_spa + k0 * NC_PAGE, (k1 - k0) * NC_PAGE)) {
                /* 清理未注册到 rolled 的 HOLD 占位后回滚 */
                vm->hblock_va[h] = NC_SLOT_EMPTY;
                for (uint32_t k = 0; k < sub; k++) {
                    vm->page_used[h * sub + k] = 0;
                }
                rollback_user_pages(vm, va, rolled, nrolled);
                free(rolled);
                return false;
            }
            if (zero) {
                memset(vm->phys + b_spa, 0, hp);
            }
            for (uint32_t pva = b_from; pva < b_to; pva += NC_PAGE) {
                rolled[nrolled++] = pva;
            }
        }
        cur_va = slot_va + got_blocks * hp;
        if (cur_va > va_end) {
            cur_va = va_end;
        }
    }
    free(rolled);
    return true;
}

bool nc_vm_alloc_at(NcVm *vm, uint32_t va, uint32_t len, uint32_t *pa_out)
{
    len = nc_align_up(len, NC_PAGE);
    if (vm->host_page > NC_PAGE) {
        if (!pa_out) {
            return nc_vm_alloc_user_pages(vm, va, len, true);
        }
        /* pa_out != NULL 要求连续物理块：首尾对齐到 16 KiB 边界一次分配并保留边缘 HOLD */
        const uint32_t hp = vm->host_page;
        const uint32_t sub = host_sub_pages(vm);
        const uint32_t slot_va = va & ~(hp - 1u);
        const uint32_t slot_end = nc_align_up(va + len, hp);
        const uint32_t total_len = slot_end - slot_va;
        const uint32_t spa = nc_vm_alloc_phys_ex(vm, total_len, 0, vm->ram_size, hp, false);
        if (spa == UINT32_MAX) {
            return false;
        }
        const uint32_t nh = total_len / hp;
        for (uint32_t b = 0; b < nh; b++) {
            const uint32_t h = (spa / hp) + b;
            vm->hblock_va[h] = slot_va + b * hp;
            for (uint32_t k = 0; k < sub; k++) {
                const uint32_t pva = vm->hblock_va[h] + k * NC_PAGE;
                vm->page_used[h * sub + k] = (pva >= va && pva < va + len) ? 1u : NC_PAGE_SLOT_HOLD;
            }
        }
        const uint32_t head_off = va - slot_va;
        if (!nc_vm_map(vm, va, spa + head_off, len)) {
            for (uint32_t b = 0; b < nh; b++) {
                const uint32_t h = (spa / hp) + b;
                vm->hblock_va[h] = NC_SLOT_EMPTY;
                memset(vm->page_used + h * sub, 0, sub);
            }
            return false;
        }
        memset(vm->phys + spa, 0, total_len);
        *pa_out = spa + head_off;
        return true;
    }
    const uint32_t ram_pages = vm->ram_size / NC_PAGE;
    for (uint32_t done = 0; done < len;) {
        uint32_t piece = len - done, pa = UINT32_MAX;
        if (pa_out) {
            pa = nc_vm_alloc_phys(vm, piece, 0, vm->ram_size);
        } else {
            /* the highest free page below the reserve, else in it */
            const uint32_t reserve = NC_TOP_RESERVE / NC_PAGE < ram_pages ? NC_TOP_RESERVE / NC_PAGE : 0;
            uint32_t top = UINT32_MAX;
            for (uint32_t p = ram_pages - reserve; p-- > 0;) {
                if (!vm->page_used[p]) {
                    top = p;
                    break;
                }
            }
            for (uint32_t p = ram_pages; top == UINT32_MAX && p-- > ram_pages - reserve;) {
                if (!vm->page_used[p]) {
                    top = p;
                }
            }
            if (top != UINT32_MAX) {
                uint32_t q = top + 1, p = top;   /* the run [p, q) down from it */
                while (p > 0 && !vm->page_used[p - 1] && (q - p) * NC_PAGE < piece) {
                    p--;
                }
                piece = (q - p) * NC_PAGE;
                memset(vm->page_used + p, 1, q - p);
                pa = p * NC_PAGE;
            }
        }
        if (pa == UINT32_MAX) {
            nc_log("haku-based-mac-native", "vm: out of physical memory for %u KiB at %08x (%u KiB free)", len >> 10, va,
                   free_pages(vm) * (NC_PAGE >> 10));
            for (uint32_t p = va; p < va + done; p += NC_PAGE) {
                const uint32_t got = nc_vm_phys(vm, p);
                if (got != UINT32_MAX) {
                    nc_vm_unmap(vm, p, NC_PAGE);
                    nc_vm_free_phys(vm, got & ~(NC_PAGE - 1), NC_PAGE);
                }
            }
            return false;
        }
        if (!nc_vm_map(vm, va + done, pa, piece)) {
            return false;
        }
        memset(vm->ram + pa, 0, piece);
        if (pa_out) {
            *pa_out = pa;
        }
        done += piece;
    }
    return true;
}
