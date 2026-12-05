#ifdef COW_TEST

#include <error.h>
#include <kmalloc.h>
#include <pmm.h>
#include <stdio.h>
#include <string.h>
#include <vmm.h>

static const struct pmm_manager *real_pmm;
static size_t pages_before_failure;

static struct Page *limited_alloc(size_t n)
{
    if (n > pages_before_failure)
    {
        return NULL;
    }
    pages_before_failure -= n;
    return real_pmm->alloc_pages(n);
}

static struct mm_struct *test_mm(void)
{
    struct mm_struct *mm = mm_create();
    struct Page *root = alloc_page();
    assert(mm != NULL && root != NULL);
    mm->pgdir = page2kva(root);
    memset(mm->pgdir, 0, PGSIZE);
    return mm;
}

static void free_test_mm(struct mm_struct *mm)
{
    exit_mmap(mm);
    free_page(kva2page(mm->pgdir));
    mm_destroy(mm);
}

static int test_dup(struct mm_struct *child, struct mm_struct *parent)
{
    lock_mm(parent);
    int ret = dup_mmap(child, parent);
    unlock_mm(parent);
    return ret;
}

static void check_cow_faults(struct pmm_manager *limited_pmm)
{
    const uintptr_t data = UTEXT, hole = data + PGSIZE, ro = hole + PGSIZE;
    struct mm_struct *parent = test_mm(), *child = test_mm(), *grandchild = test_mm();
    assert(mm_map(parent, data, 2 * PGSIZE, VM_READ | VM_WRITE, NULL) == 0);
    assert(mm_map(parent, ro, PGSIZE, VM_READ, NULL) == 0);
    struct Page *original = pgdir_alloc_page(parent->pgdir, data, PTE_U | PTE_R | PTE_W);
    struct Page *readonly = pgdir_alloc_page(parent->pgdir, ro, PTE_U | PTE_R);
    assert(original != NULL && readonly != NULL);
    memset(page2kva(original), 0x31, PGSIZE);
    memset(page2kva(readonly), 0x52, PGSIZE);

    assert(test_dup(child, parent) == 0);
    assert(test_dup(grandchild, child) == 0);
    pte_t *parent_pte = get_pte(parent->pgdir, data, 0);
    pte_t *child_pte = get_pte(child->pgdir, data, 0);
    pte_t *grandchild_pte = get_pte(grandchild->pgdir, data, 0);
    const pte_t write_state = PTE_W | PTE_COW;
    assert((*parent_pte & write_state) == PTE_COW);
    assert((*child_pte & write_state) == PTE_COW);
    assert((*grandchild_pte & write_state) == PTE_COW);
    assert(pte2page(*child_pte) == original && pte2page(*grandchild_pte) == original);
    assert(page_ref(original) == 3 && page_ref(readonly) == 3);
    pte_t ro_pte = *get_pte(child->pgdir, ro, 0);
    assert((ro_pte & write_state) == 0 && pte2page(ro_pte) == readonly);
    assert(do_cow_fault(child, ro) == -E_INVAL);
    assert(do_cow_fault(child, hole) == -E_INVAL);
    char byte = 7;
    assert(copy_to_user(child, (void *)ro, &byte, sizeof(byte)) == -E_INVAL);
    assert(*(char *)page2kva(readonly) == 0x52);

    pte_t before = *child_pte;
    pages_before_failure = 0;
    pmm_manager = limited_pmm;
    int ret = do_cow_fault(child, data);
    pmm_manager = real_pmm;
    assert(ret == -E_NO_MEM && *child_pte == before && page_ref(original) == 3);

    assert(do_cow_fault(child, data) == 0);
    struct Page *copy = pte2page(*child_pte);
    assert(copy != original && page_ref(copy) == 1 && page_ref(original) == 2);
    assert((*child_pte & write_state) == PTE_W);
    assert(memcmp(page2kva(original), page2kva(copy), PGSIZE) == 0);
    const char two_bytes[] = {7, 8};
    assert(copy_to_user(child, (void *)(hole - 1), two_bytes, sizeof(two_bytes)) == -E_INVAL);
    assert(((char *)page2kva(copy))[PGSIZE - 1] == 0x31);
    assert(copy_to_user(child, (void *)data, &byte, sizeof(byte)) == 0);
    assert(*(char *)page2kva(copy) == byte && *(char *)page2kva(original) == 0x31);

    free_test_mm(child);
    free_test_mm(grandchild);
    assert(page_ref(original) == 1 && (*parent_pte & write_state) == PTE_COW);
    pages_before_failure = 0;
    pmm_manager = limited_pmm;
    ret = do_cow_fault(parent, data);
    pmm_manager = real_pmm;
    assert(ret == 0 && pte2page(*parent_pte) == original && page_ref(original) == 1);
    assert((*parent_pte & write_state) == PTE_W);
    free_test_mm(parent);
}

static void check_fork_failure(struct pmm_manager *limited_pmm)
{
    const uintptr_t first = UTEXT, second = UTEXT + PDSIZE;
    const uint32_t flags = VM_READ | VM_WRITE;
    struct mm_struct *parent = test_mm(), *child = test_mm();
    assert(mm_map(parent, first, second + PGSIZE - first, flags, NULL) == 0);
    assert(mm_map(child, first, second + PGSIZE - first, flags, NULL) == 0);
    struct Page *page = pgdir_alloc_page(parent->pgdir, first, PTE_U | PTE_R | PTE_W);
    assert(page != NULL);
    assert(pgdir_alloc_page(parent->pgdir, second, PTE_U | PTE_R | PTE_W) != NULL);

    // Leave the first child mapping and one empty intermediate table installed.
    pages_before_failure = 3;
    lock_mm(parent);
    pmm_manager = limited_pmm;
    int ret = copy_range(child->pgdir, parent->pgdir, first, second + PGSIZE, flags);
    pmm_manager = real_pmm;
    unlock_mm(parent);
    assert(ret == -E_NO_MEM && get_page(child->pgdir, first, NULL) == page);
    assert(get_page(child->pgdir, second, NULL) == NULL && page_ref(page) == 2);
    assert((*get_pte(parent->pgdir, second, 0) & (PTE_W | PTE_COW)) == PTE_W);
    free_test_mm(child);
    assert(page_ref(page) == 1 && do_cow_fault(parent, first) == 0);
    free_test_mm(parent);
}

void check_cow(void)
{
    const size_t free_before = nr_free_pages(), heap_before = kallocated();
    real_pmm = pmm_manager;
    struct pmm_manager limited_pmm = *real_pmm;
    limited_pmm.alloc_pages = limited_alloc;
    check_cow_faults(&limited_pmm);
    check_fork_failure(&limited_pmm);
    assert(nr_free_pages() == free_before && kallocated() == heap_before);
    cprintf("COW kernel checks passed.\n");
}

#endif
