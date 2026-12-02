/*
 * \brief  Dummy definitions of Linux Kernel functions
 * \author Automatically generated file - do no edit
 * \date   2026-12-02
 */

#include <lx_emul.h>


#include <linux/clk-provider.h>

const char * __clk_get_name(const struct clk * clk)
{
	lx_emul_trace_and_stop(__func__);
}


#include <linux/cpumask.h>

struct cpumask __cpu_active_mask;


#include <linux/cpumask.h>

struct cpumask __cpu_dying_mask;




#include <linux/irqdomain.h>

struct irq_desc * __irq_resolve_mapping(struct irq_domain * domain,irq_hw_number_t hwirq,unsigned int * irq)
{
	lx_emul_trace_and_stop(__func__);
}


#include <asm-generic/percpu.h>

unsigned long __per_cpu_offset[NR_CPUS] = {};


#include <linux/mm.h>

pte_t * __pte_offset_map_lock(struct mm_struct * mm,pmd_t * pmd,unsigned long addr,spinlock_t ** ptlp)
{
	lx_emul_trace_and_stop(__func__);
}




#include <linux/printk.h>

int _printk_deferred(const char * fmt,...)
{
	lx_emul_trace_and_stop(__func__);
}








#include <linux/badblocks.h>

ssize_t badblocks_show(struct badblocks * bb,char * page,int unack)
{
	lx_emul_trace_and_stop(__func__);
}


#include <linux/badblocks.h>

ssize_t badblocks_store(struct badblocks * bb,const char * page,size_t len,int unack)
{
	lx_emul_trace_and_stop(__func__);
}


#include <linux/blkdev.h>

int bdev_disk_changed(struct gendisk * disk,bool invalidate)
{
	lx_emul_trace_and_stop(__func__);
}


#include <linux/bitmap-str.h>

int bitmap_parselist(const char * buf,unsigned long * maskp,int nmaskbits)
{
	lx_emul_trace_and_stop(__func__);
}


extern void blk_mq_exit_queue(struct request_queue * q);
void blk_mq_exit_queue(struct request_queue * q)
{
	lx_emul_trace_and_stop(__func__);
}


extern void blk_mq_flush_plug_list(struct blk_plug * plug,bool from_schedule);


extern void blk_mq_free_plug_rqs(struct blk_plug * plug);


extern void blk_mq_in_driver_rw(struct block_device * part,unsigned int inflight[2]);
void blk_mq_in_driver_rw(struct block_device * part,unsigned int inflight[2])
{
	lx_emul_trace_and_stop(__func__);
}


extern int blk_mq_poll(struct request_queue * q,blk_qc_t cookie,struct io_comp_batch * iob,unsigned int flags);
int blk_mq_poll(struct request_queue * q,blk_qc_t cookie,struct io_comp_batch * iob,unsigned int flags)
{
	lx_emul_trace_and_stop(__func__);
}


extern void blk_mq_release(struct request_queue * q);
void blk_mq_release(struct request_queue * q)
{
	lx_emul_trace_and_stop(__func__);
}


extern void blk_mq_submit_bio(struct bio * bio);
void blk_mq_submit_bio(struct bio * bio)
{
	lx_emul_trace_and_stop(__func__);
}


extern long blkdev_ioctl(struct file * file,unsigned cmd,unsigned long arg);
long blkdev_ioctl(struct file * file,unsigned cmd,unsigned long arg)
{
	lx_emul_trace_and_stop(__func__);
}


extern int blkdev_uring_cmd(struct io_uring_cmd * cmd,unsigned int issue_flags);
int blkdev_uring_cmd(struct io_uring_cmd * cmd,unsigned int issue_flags)
{
	lx_emul_trace_and_stop(__func__);
}


#include <linux/cdev.h>

void cd_forget(struct inode * inode)
{
	lx_emul_trace_and_stop(__func__);
}


#include <linux/cdev.h>

void cdev_put(struct cdev * p)
{
	lx_emul_trace_and_stop(__func__);
}




#include <linux/cpumask.h>

unsigned int cpumask_any_and_distribute(const struct cpumask * src1p,const struct cpumask * src2p)
{
	lx_emul_trace_and_stop(__func__);
}


#include <linux/sched/topology.h>

bool cpus_share_cache(int this_cpu,int that_cpu)
{
	lx_emul_trace_and_stop(__func__);
}






#include <linux/user_namespace.h>

void dec_ucount(struct ucounts * ucounts,enum ucount_type type)
{
	lx_emul_trace_and_stop(__func__);
}


#include <linux/fs.h>

const struct file_operations def_chr_fops;


#include <linux/dma-map-ops.h>

bool dma_default_coherent;




#include <linux/mmdebug.h>

void dump_page(const struct page * page,const char * reason)
{
	lx_emul_trace_and_stop(__func__);
}


#include <linux/file.h>

void fd_install(unsigned int fd,struct file * file)
{
	lx_emul_trace_and_stop(__func__);
}


#include <linux/file.h>

struct fd fdget(unsigned int fd)
{
	lx_emul_trace_and_stop(__func__);
}


#include <linux/file.h>

struct fd fdget_raw(unsigned int fd)
{
	lx_emul_trace_and_stop(__func__);
}


#include <linux/fiemap.h>

int fiemap_fill_next_extent(struct fiemap_extent_info * fieinfo,u64 logical,u64 phys,u64 len,u32 flags)
{
	lx_emul_trace_and_stop(__func__);
}


#include <linux/fiemap.h>

int fiemap_prep(struct inode * inode,struct fiemap_extent_info * fieinfo,u64 start,u64 * len,u32 supported_flags)
{
	lx_emul_trace_and_stop(__func__);
}


extern bool file_seek_cur_needs_f_lock(struct file * file);
bool file_seek_cur_needs_f_lock(struct file * file)
{
	lx_emul_trace_and_stop(__func__);
}


#include <linux/string.h>

int get_option(char ** str,int * pint)
{
	lx_emul_trace_and_stop(__func__);
}


#include <linux/file.h>

int get_unused_fd_flags(unsigned flags)
{
	lx_emul_trace_and_stop(__func__);
}


extern void group_pin_kill(struct hlist_head * p);
void group_pin_kill(struct hlist_head * p)
{
	lx_emul_trace_and_stop(__func__);
}


#include <linux/irq.h>

void handle_fasteoi_irq(struct irq_desc * desc)
{
	lx_emul_trace_and_stop(__func__);
}


#include <linux/uts_namespace.h>

struct uts_namespace init_uts_ns;


#include <linux/init.h>

bool initcall_debug;


#include <linux/interrupt.h>

int irq_can_set_affinity(unsigned int irq)
{
	lx_emul_trace_and_stop(__func__);
}


#include <linux/irqdomain.h>

void irq_domain_free_irqs_common(struct irq_domain * domain,unsigned int virq,unsigned int nr_irqs)
{
	lx_emul_trace_and_stop(__func__);
}


#include <linux/irqdomain.h>

struct irq_domain * irq_domain_instantiate(const struct irq_domain_info * info)
{
	lx_emul_trace_and_stop(__func__);
}


#include <linux/irqdomain.h>

void irq_domain_set_info(struct irq_domain * domain,unsigned int virq,irq_hw_number_t hwirq,const struct irq_chip * chip,void * chip_data,irq_flow_handler_t handler,void * handler_data,const char * handler_name)
{
	lx_emul_trace_and_stop(__func__);
}


#include <linux/irq.h>

void irq_modify_status(unsigned int irq,unsigned long clr,unsigned long set)
{
	lx_emul_trace_and_stop(__func__);
}


#include <linux/interrupt.h>

int irq_set_affinity(unsigned int irq,const struct cpumask * cpumask)
{
	lx_emul_trace_and_stop(__func__);
}


#include <linux/irqdomain.h>

void irq_set_default_domain(struct irq_domain * domain)
{
	lx_emul_trace_and_stop(__func__);
}


#include <linux/irqnr.h>

struct irq_desc * irq_to_desc(unsigned int irq)
{
	lx_emul_trace_and_stop(__func__);
}


#include <linux/irq_work.h>

bool irq_work_queue(struct irq_work * work)
{
	lx_emul_trace_and_stop(__func__);
}


#include <linux/irq_work.h>

bool irq_work_queue_on(struct irq_work * work,int cpu)
{
	lx_emul_trace_and_stop(__func__);
}


#include <linux/irq_work.h>

void irq_work_sync(struct irq_work * work)
{
	lx_emul_trace_and_stop(__func__);
}






#include <linux/mm.h>

int is_vmalloc_or_module_addr(const void * x)
{
	lx_emul_trace_and_stop(__func__);
}


#include <linux/fs.h>

ssize_t iter_file_splice_write(struct pipe_inode_info * pipe,struct file * out,loff_t * ppos,size_t len,unsigned int flags)
{
	lx_emul_trace_and_stop(__func__);
}


#include <linux/kobject.h>

int kobject_synth_uevent(struct kobject * kobj,const char * buf,size_t count)
{
	lx_emul_trace_and_stop(__func__);
}


#include <linux/maple_tree.h>

void * mas_find_rev(struct ma_state * mas,unsigned long min)
{
	lx_emul_trace_and_stop(__func__);
}


#include <linux/sched/mm.h>

unsigned long mm_get_unmapped_area(struct mm_struct * mm,struct file * file,unsigned long addr,unsigned long len,unsigned long pgoff,unsigned long flags)
{
	lx_emul_trace_and_stop(__func__);
}


#include <linux/mm.h>

void mm_trace_rss_stat(struct mm_struct * mm,int member)
{
	lx_emul_trace_and_stop(__func__);
}


extern void mnt_pin_kill(struct mount * m);
void mnt_pin_kill(struct mount * m)
{
	lx_emul_trace_and_stop(__func__);
}


#include <linux/of_device.h>

void of_device_uevent(const struct device * dev,struct kobj_uevent_env * env)
{
	lx_emul_trace_and_stop(__func__);
}


#include <linux/of.h>

struct property * of_find_property(const struct device_node * np,const char * name,int * lenp)
{
	lx_emul_trace_and_stop(__func__);
}


#include <linux/of.h>

const struct fwnode_operations of_fwnode_ops;


#include <linux/of.h>

const char * of_prop_next_string(const struct property * prop,const char * cur)
{
	lx_emul_trace_and_stop(__func__);
}


#include <linux/of.h>

int of_property_read_string(const struct device_node * np,const char * propname,const char ** out_string)
{
	lx_emul_trace_and_stop(__func__);
}


#include <linux/splice.h>

const struct pipe_buf_operations page_cache_pipe_buf_ops;


#include <linux/panic.h>

void panic(const char * fmt,...)
{
	lx_emul_trace_and_stop(__func__);
}


#include <linux/string.h>

bool parse_option_str(const char * str,const char * option)
{
	lx_emul_trace_and_stop(__func__);
}


#include <linux/fs.h>

bool path_noexec(const struct path * path)
{
	lx_emul_trace_and_stop(__func__);
}


#include <linux/pidfs.h>

const struct dentry_operations pidfs_dentry_operations;


#include <linux/mm.h>

int pin_user_pages_fast(unsigned long start,int nr_pages,unsigned int gup_flags,struct page ** pages)
{
	lx_emul_trace_and_stop(__func__);
}


extern void pmd_install(struct mm_struct * mm,pmd_t * pmd,pgtable_t * pte);
void pmd_install(struct mm_struct * mm,pmd_t * pmd,pgtable_t * pte)
{
	lx_emul_trace_and_stop(__func__);
}


#include <linux/mm.h>

pte_t * pte_offset_map_ro_nolock(struct mm_struct * mm,pmd_t * pmd,unsigned long addr,spinlock_t ** ptlp)
{
	lx_emul_trace_and_stop(__func__);
}


extern void raw_spin_rq_lock_nested(struct rq * rq,int subclass);
void raw_spin_rq_lock_nested(struct rq * rq,int subclass)
{
	lx_emul_trace_and_stop(__func__);
}


extern void raw_spin_rq_unlock(struct rq * rq);
void raw_spin_rq_unlock(struct rq * rq)
{
	lx_emul_trace_and_stop(__func__);
}






#include <linux/seq_file.h>

void seq_printf(struct seq_file * m,const char * f,...)
{
	lx_emul_trace_and_stop(__func__);
}


#include <linux/mm.h>

void set_pte_range(struct vm_fault * vmf,struct folio * folio,struct page * page,unsigned int nr,unsigned long addr)
{
	lx_emul_trace_and_stop(__func__);
}


extern void set_rq_offline(struct rq * rq);
void set_rq_offline(struct rq * rq)
{
	lx_emul_trace_and_stop(__func__);
}


extern void set_rq_online(struct rq * rq);
void set_rq_online(struct rq * rq)
{
	lx_emul_trace_and_stop(__func__);
}




extern void software_node_notify(struct device * dev);


extern void software_node_notify_remove(struct device * dev);




#include <linux/clockchips.h>

void tick_broadcast(const struct cpumask * mask)
{
	lx_emul_trace_and_stop(__func__);
}


#include <linux/mm.h>

void unpin_user_folio(struct folio * folio,unsigned long npages)
{
	lx_emul_trace_and_stop(__func__);
}


#include <linux/mm.h>

void unpin_user_page(struct page * page)
{
	lx_emul_trace_and_stop(__func__);
}


extern void update_group_capacity(struct sched_domain * sd,int cpu);
void update_group_capacity(struct sched_domain * sd,int cpu)
{
	lx_emul_trace_and_stop(__func__);
}




#include <linux/fs.h>

int vfs_utimes(const struct path * path,struct timespec64 * times)
{
	lx_emul_trace_and_stop(__func__);
}


#include <linux/vmalloc.h>

bool vmalloc_dump_obj(void * object)
{
	lx_emul_trace_and_stop(__func__);
}


#include <linux/mm.h>

struct page * vmalloc_to_page(const void * vmalloc_addr)
{
	lx_emul_trace_and_stop(__func__);
}

