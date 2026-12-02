/*
 * \brief  Hand-written stand-ins for Linux functions of the ext4 port
 * \author Ivan Loskutov
 * \date   2026-12-02
 *
 * Functions on the path of file I/O that the port does not take from
 * Linux, with an implementation that fits a single address space without
 * page reclaim, user space or CPU hot-plug. Those that are never reached
 * are in spec/<arch>/generated_dummies.c and stop with a message.
 */

/*
 * SPDX-License-Identifier: GPL-2.0-only
 */

#include <lx_emul.h>

#include <linux/bio.h>
#include <linux/blkdev.h>
#include <linux/capability.h>
#include <linux/cpuhotplug.h>
#include <linux/fs.h>
#include <linux/kobject.h>
#include <linux/list_lru.h>
#include <linux/memblock.h>
#include <linux/mm.h>
#include <linux/pagemap.h>
#include <linux/pagevec.h>
#include <linux/rcuwait.h>
#include <linux/rmap.h>
#include <linux/sched.h>
#include <linux/sched/mm.h>
#include <linux/shrinker.h>
#include <linux/slab.h>
#include <linux/swap.h>
#include <linux/syscore_ops.h>
#include <linux/task_work.h>
#include <linux/vmalloc.h>
#include <linux/vmstat.h>
#include <linux/writeback.h>


/*
 * Memory statistics: one node, one zone. NR_FREE_PAGES is the RAM the
 * library may use, so that the dirty limits of writeback come out as a
 * share of it (set by lx_ext4_memory).
 */

atomic_long_t vm_zone_stat[NR_VM_ZONE_STAT_ITEMS];
atomic_long_t vm_node_stat[NR_VM_NODE_STAT_ITEMS];
atomic_long_t _totalram_pages;
unsigned long totalreserve_pages;

void lx_ext4_memory(unsigned long bytes)
{
	unsigned long const pages = bytes >> PAGE_SHIFT;
	atomic_long_set(&_totalram_pages, pages);
	atomic_long_set(&vm_zone_stat[NR_FREE_PAGES], pages);
}

void __mod_zone_page_state(struct zone *zone, enum zone_stat_item item, long delta)
{
	atomic_long_add(delta, &vm_zone_stat[item]);
}

void mod_zone_page_state(struct zone *zone, enum zone_stat_item item, long delta)
{
	atomic_long_add(delta, &vm_zone_stat[item]);
}

void __mod_node_page_state(struct pglist_data *pgdat, enum node_stat_item item, long delta)
{
	atomic_long_add(delta, &vm_node_stat[item]);
}

/* replaces lx_emul's (lib/mk/lx_ext4.inc, --wrap) */
void __wrap_mod_node_page_state(struct pglist_data *pgdat, enum node_stat_item item,
                                long delta)
{
	atomic_long_add(delta, &vm_node_stat[item]);
}

unsigned long nr_free_buffer_pages(void)
{
	return atomic_long_read(&vm_zone_stat[NR_FREE_PAGES]);
}


/*
 * Pages and folios without LRU lists (mm/swap.c, mm/page_alloc.c)
 */

/*
 * lx_emul's allocator reuses the struct page of freed memory as it was, e.g.,
 * with the slab metadata SLUB overlaid on it. A folio starts as Linux's
 * allocator hands one out: no flags but the compound head, no mapping, no
 * private data (folio_buffers).
 */
struct page *lx_ext4_pool_alloc(gfp_t gfp);  /* page_pool.c */

struct folio *__folio_alloc_noprof(gfp_t gfp, unsigned int order, int preferred_nid,
                                   nodemask_t *nodemask)
{
	struct page *page = order ? __alloc_pages_noprof(gfp | __GFP_COMP, order,
	                                                 preferred_nid, nodemask)
	                          : lx_ext4_pool_alloc(gfp);
	struct folio *folio = (struct folio *)page;

	if (!folio)
		return NULL;

	folio->flags.f &= (1UL << PG_head);
	folio->mapping  = NULL;
	folio->private  = NULL;
	folio->index    = 0;

	/* not mapped (page_mapcount_reset, prep_compound_head of mm/) */
	{
		unsigned long i;
		for (i = 0; i < (1UL << order); i++)
			atomic_set(&folio_page(folio, i)->_mapcount, -1);
	}
	if (order) {
		atomic_set(&folio->_large_mapcount, -1);
		if (IS_ENABLED(CONFIG_PAGE_MAPCOUNT))
			atomic_set(&folio->_nr_pages_mapped, 0);
		atomic_set(&folio->_pincount, 0);
		atomic_set(&folio->_entire_mapcount, -1);
	}
	return folio;
}

unsigned long get_zeroed_page_noprof(gfp_t gfp)
{
	return get_free_pages_noprof(gfp | __GFP_ZERO, 0);
}

atomic_t lru_disable_count = ATOMIC_INIT(0);

void folio_add_lru(struct folio *folio) { }

void folio_mark_accessed(struct folio *folio)
{
	if (!folio_test_referenced(folio))
		folio_set_referenced(folio);
}

void deactivate_file_folio(struct folio *folio) { }
void folio_rotate_reclaimable(struct folio *folio) { }
void lru_add_drain_all(void) { }

void __folio_batch_release(struct folio_batch *fbatch)
{
	unsigned i;
	for (i = 0; i < folio_batch_count(fbatch); i++)
		folio_put(fbatch->folios[i]);
	folio_batch_reinit(fbatch);
}

void folio_batch_remove_exceptionals(struct folio_batch *fbatch)
{
	unsigned int i, j;

	for (i = 0, j = 0; i < folio_batch_count(fbatch); i++) {
		struct folio *folio = fbatch->folios[i];
		if (!xa_is_value(folio))
			fbatch->folios[j++] = folio;
	}
	fbatch->nr = j;
}

/* nothing is mapped into an address space */
int  folio_mkclean(struct folio *folio) { return 0; }
void try_to_unmap(struct folio *folio, enum ttu_flags flags) { }
void unmap_mapping_folio(struct folio *folio) { }
void unmap_mapping_pages(struct address_space *mapping, pgoff_t start,
                         pgoff_t nr, bool even_cows) { }
void unmap_mapping_range(struct address_space *mapping, loff_t const holebegin,
                         loff_t const holelen, int even_cows) { }

void flush_dcache_folio(struct folio *folio) { }
void flush_dcache_page(struct page *page) { }

void workingset_refault(struct folio *folio, void *shadow) { }
void workingset_update_node(struct xa_node *node) { }
struct list_lru shadow_nodes;

void __acct_reclaim_writeback(pg_data_t *pgdat, struct folio *folio, int nr_throttled) { }
void reclaim_throttle(pg_data_t *pgdat, enum vmscan_throttle_state reason) { }

bool gfp_pfmemalloc_allowed(gfp_t gfp_mask) { return false; }


/*
 * Hash tables of the VFS (mm/mm_init.c)
 */

void *__init alloc_large_system_hash(const char *tablename, unsigned long bucketsize,
                                     unsigned long numentries, int scale, int flags,
                                     unsigned int *_hash_shift, unsigned int *_hash_mask,
                                     unsigned long low_limit, unsigned long high_limit)
{
	unsigned long log2qty, size;
	void *table;

	if (!numentries)
		numentries = 1UL << 14;
	if (numentries < low_limit)
		numentries = low_limit;
	if (high_limit && numentries > high_limit)
		numentries = high_limit;

	log2qty = ilog2(numentries);
	size    = bucketsize << log2qty;

	table = kvzalloc(size, GFP_KERNEL);
	if (!table)
		panic("Failed to allocate %s hash table\n", tablename);

	if (_hash_shift) *_hash_shift = log2qty;
	if (_hash_mask)  *_hash_mask  = (1UL << log2qty) - 1;
	return table;
}


/*
 * Waiting for I/O (kernel/sched/core.c)
 */

int io_schedule_prepare(void) { return 0; }
void io_schedule_finish(int token) { }

void __sched io_schedule(void)
{
	schedule();
}

long __sched io_schedule_timeout(long timeout)
{
	return schedule_timeout(timeout);
}

int __cond_resched_lock(spinlock_t *lock) { return 0; }

/* kernel/exit.c */
void finish_rcuwait(struct rcuwait *w)
{
	rcu_assign_pointer(w->task, NULL);
	__set_current_state(TASK_RUNNING);
}

/* lx_emul's call_rcu runs the callback at once: no grace period to wait for */
void synchronize_rcu(void) { }
void synchronize_rcu_expedited(void) { }


/*
 * Flush of the block device (block/blk-flush.c)
 */

int blkdev_issue_flush(struct block_device *bdev)
{
	struct bio bio;

	bio_init(&bio, bdev, NULL, 0, REQ_OP_WRITE | REQ_PREFLUSH);
	return submit_bio_wait(&bio);
}


/*
 * Block layer parts that the bio-based disk does not use
 */

void *blk_alloc_queue_stats(void) { return kzalloc(64, GFP_KERNEL); }
void blk_free_queue_stats(void *stats) { kfree(stats); }

static void blk_queue_release(struct kobject *kobj) { }
const struct kobj_type blk_queue_ktype = { .release = blk_queue_release };

int  blk_register_queue(struct gendisk *disk) { return 0; }
void blk_unregister_queue(struct gendisk *disk) { }
void rq_qos_exit(struct request_queue *q) { }
void __rq_qos_done_bio(struct rq_qos *rqos, struct bio *bio) { }

int  disk_alloc_events(struct gendisk *disk) { return 0; }
void disk_add_events(struct gendisk *disk) { }
void disk_release_events(struct gendisk *disk) { }
void disk_block_events(struct gendisk *disk) { }
void disk_unblock_events(struct gendisk *disk) { }
void disk_flush_events(struct gendisk *disk, unsigned int mask) { }

struct device_attribute dev_attr_events;
struct device_attribute dev_attr_events_async;
struct device_attribute dev_attr_events_poll_msecs;

void rand_initialize_disk(struct gendisk *disk) { }


/*
 * Credentials and capabilities: the requests run with all of them
 */

bool capable_wrt_inode_uidgid(struct mnt_idmap *idmap, const struct inode *inode, int cap)
{
	return true;
}

int cap_inode_need_killpriv(struct dentry *dentry) { return 0; }
int cap_inode_killpriv(struct mnt_idmap *idmap, struct dentry *dentry) { return 0; }


/*
 * Kernel infrastructure without user space, hot-plug or reclaim
 */

void chrdev_init(void) { }
void __init shmem_init(void) { }

int __cpuhp_state_add_instance(enum cpuhp_state state, struct hlist_node *node, bool invoke)
{
	return 0;
}

int __cpuhp_state_remove_instance(enum cpuhp_state state, struct hlist_node *node, bool invoke)
{
	return 0;
}

struct shrinker *shrinker_alloc(unsigned int flags, const char *fmt, ...)
{
	return kzalloc(sizeof(struct shrinker), GFP_KERNEL);
}

void shrinker_register(struct shrinker *shrinker) { }
void shrinker_free(struct shrinker *shrinker) { kfree(shrinker); }

int kobject_uevent(struct kobject *kobj, enum kobject_action action) { return 0; }

int kobject_uevent_env(struct kobject *kobj, enum kobject_action action, char *envp_ext[])
{
	return 0;
}

int add_uevent_var(struct kobj_uevent_env *env, const char *format, ...) { return 0; }

void register_syscore_ops(struct syscore_ops *ops) { }

void add_taint(unsigned flag, enum lockdep_ok lockdep_ok) { }

pid_t __task_pid_nr_ns(struct task_struct *task, enum pid_type type,
                       struct pid_namespace *ns)
{
	return task->pid;
}

int task_work_add(struct task_struct *task, struct callback_head *twork,
                  enum task_work_notify_mode mode)
{
	return -ESRCH;
}

void file_f_owner_release(struct file *file) { }

size_t fault_in_readable(const char __user *uaddr, size_t size) { return 0; }

int _raw_write_trylock(rwlock_t *lock)
{
	_raw_write_lock(lock);
	return 1;
}

void refcount_warn_saturate(refcount_t *r, enum refcount_saturation_type t)
{
	printk("refcount_warn_saturate: %px type %d\n", r, t);
}

void dump_stack(void) { lx_emul_backtrace(); }
void dump_stack_lvl(const char *log_lvl) { lx_emul_backtrace(); }

void __printk_deferred_enter(void) { }
void __printk_deferred_exit(void) { }

void on_each_cpu_cond_mask(smp_cond_func_t cond_func, smp_call_func_t func,
                           void *info, bool wait, const struct cpumask *mask)
{
	if (!cond_func || cond_func(smp_processor_id(), info))
		func(info);
}

void smp_call_function_many(const struct cpumask *mask, smp_call_func_t func,
                            void *info, bool wait) { }

u16 get_random_u16(void) { return get_random_u32() & 0xffff; }

unsigned long loops_per_jiffy = (1 << 12);
unsigned long lpj_fine;
bool static_key_initialized = true;
DEFINE_STATIC_KEY_FALSE(force_irqthreads_key);
DEFINE_PER_CPU(unsigned long, cpu_scale);


/*
 * Never reached (no user space, no page tables, no deadline scheduler),
 * declared by headers the dummy generator does not see through
 */

unsigned long __arch_clear_user(void __user *to, unsigned long n)
{
	lx_emul_trace_and_stop(__func__);
}

unsigned long __arch_copy_from_user(void *to, const void __user *from, unsigned long n)
{
	lx_emul_trace_and_stop(__func__);
}

unsigned long __arch_copy_to_user(void __user *to, const void *from, unsigned long n)
{
	lx_emul_trace_and_stop(__func__);
}

int pte_none(pte_t pte) { return 1; }
int pmd_none(pmd_t pmd) { return 1; }
int pmd_trans_huge(pmd_t pmd) { return 0; }

pte_t ptep_get(pte_t *ptep)
{
	lx_emul_trace_and_stop(__func__);
}

const struct file_operations pipefifo_fops;
const struct dentry_operations ns_dentry_operations;

/* kernel/sched (as lxip) */
bool sched_smp_initialized = true;

struct cpudl;
int cpudl_init(struct cpudl *cp)
{
	lx_emul_trace_and_stop(__func__);
	return -1;
}

void cpudl_cleanup(struct cpudl *cp)
{
	lx_emul_trace_and_stop(__func__);
}

struct dl_bw;
void init_dl_bw(struct dl_bw *dl_b)
{
	lx_emul_trace_and_stop(__func__);
}

struct irq_work;
void rto_push_irq_work_func(struct irq_work *work)
{
	lx_emul_trace_and_stop(__func__);
}

int arch_asym_cpu_priority(int cpu)
{
	lx_emul_trace_and_stop(__func__);
	return 0;
}


/* no DMA bounce buffers: the disk's data are copied into the Block session */
bool is_swiotlb_allocated(void) { return false; }


/*
 * Credentials belong to their task (lx_emul's fork), the root one is
 * static: a count that drops to zero frees nothing
 */
void __put_cred(struct cred *cred) { }


/* time keeping without vDSO, interrupts without context tracking (as lxip) */
struct timekeeper;
void update_vsyscall(struct timekeeper *tk) { }
void irq_work_tick(void) { }
void ct_irq_enter(void) { }
void ct_irq_exit(void) { }

int send_sig(int sig, struct task_struct *p, int priv) { return 0; }


/*
 * Device core without DMA bounce buffers, software nodes or asynchronous
 * probing: an async function runs right away
 */
#include <linux/async.h>
#include <linux/swiotlb.h>

void swiotlb_dev_init(struct device *dev) { }
void software_node_notify(struct device *dev) { }
void software_node_notify_remove(struct device *dev) { }

async_cookie_t async_schedule_node(async_func_t func, void *data, int node)
{
	func(data, 0);
	return 0;
}

void async_synchronize_full(void) { }


/* a plug of the bio-based disk never holds requests of blk-mq */
void blk_mq_flush_plug_list(struct blk_plug *plug, bool from_schedule) { }
void blk_mq_free_plug_rqs(struct blk_plug *plug) { }

/* no I/O scheduler: priorities do not matter */
int set_task_ioprio(struct task_struct *task, int ioprio) { return 0; }


/*
 * Slow path of the file reference count (fs/file.c, which the port does
 * not build: no file descriptor tables)
 */
#include <linux/file_ref.h>

bool __file_ref_put(file_ref_t *ref, unsigned long cnt)
{
	if (likely(cnt == FILE_REF_NOREF)) {
		if (!atomic_long_try_cmpxchg_release(&ref->refcnt, &cnt, FILE_REF_DEAD))
			return false;
		smp_acquire__after_ctrl_dep();
		return true;
	}

	/* a put of a dead or saturated count (__file_ref_put_badval) */
	printk("__file_ref_put: bad count %lx\n", cnt);
	atomic_long_set(&ref->refcnt, FILE_REF_DEAD);
	return false;
}

/* one address space, no faults to catch (mm/maccess.c) */
long copy_from_kernel_nofault(void *dst, const void *src, size_t size)
{
	memcpy(dst, src, size);
	return 0;
}


/* get_cycles() of arm64 (mballoc statistics): the virtual counter */
static u64 lx_ext4_read_counter(void)
{
	u64 v;
	asm volatile("isb; mrs %0, cntvct_el0" : "=r" (v));
	return v;
}

u64 (*arch_timer_read_counter)(void) = lx_ext4_read_counter;


/* softirqs on the current task's stack (arm64 switches to the IRQ stack) */
#include <linux/interrupt.h>

void do_softirq_own_stack(void)
{
	__do_softirq();
}


/*
 * Removal of a clean folio from the page cache (mm/vmscan.c,
 * __remove_mapping without swap cache and workingset shadows), for the
 * reclaim of lx_ext4.c through invalidate_mapping_pages
 */
long remove_mapping(struct address_space *mapping, struct folio *folio)
{
	void (*free_folio)(struct folio *);
	int refcount;

	BUG_ON(!folio_test_locked(folio));

	spin_lock(&mapping->host->i_lock);
	xa_lock_irq(&mapping->i_pages);

	refcount = 1 + folio_nr_pages(folio);
	if (!folio_ref_freeze(folio, refcount))
		goto cannot_free;

	if (unlikely(folio_test_dirty(folio))) {
		folio_ref_unfreeze(folio, refcount);
		goto cannot_free;
	}

	free_folio = mapping->a_ops->free_folio;
	__filemap_remove_folio(folio, NULL);
	xa_unlock_irq(&mapping->i_pages);
	spin_unlock(&mapping->host->i_lock);

	if (free_folio)
		free_folio(folio);

	/* unfreezing with 1 drops the page cache's reference */
	folio_ref_unfreeze(folio, 1);
	return folio_nr_pages(folio);

cannot_free:
	xa_unlock_irq(&mapping->i_pages);
	spin_unlock(&mapping->host->i_lock);
	return 0;
}


/* the random numbers do not take entropy (random.cc) */
void add_device_randomness(const void *buf, size_t len) { }
