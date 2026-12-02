/*
 * \brief  Block device of the ext4 port: a Linux disk on a Genode Block session
 * \author Ivan Loskutov
 * \date   2026-12-02
 *
 * A bio-based disk (no request queue, no I/O scheduler): each bio, split to
 * the disk's limits, becomes one Block operation for its data. The disk
 * announces a volatile write cache with FUA, so the file system's flushes
 * arrive: a bio with REQ_PREFLUSH is preceded by a Block SYNC, one with
 * REQ_FUA is followed by one, an empty flush bio is a SYNC alone. The steps
 * of a bio run one after the other, the bio ends with the last.
 *
 * The Block session's completions are processed by the task 'lx_ext4_block',
 * which the session's signal unblocks; bio_endio is called there.
 */

/*
 * SPDX-License-Identifier: GPL-2.0-only
 */

#include <linux/bio.h>
#include <linux/blkdev.h>
#include <linux/highmem.h>
#include <linux/sched/task.h>
#include <linux/slab.h>
#include <lx_emul/task.h>

#include "lx_ext4_internal.h"

struct lx_bio
{
	struct bio *bio;
	int         preflush;   /* SYNC before the data still to do */
	int         data;       /* data still to transfer */
	int         fua;        /* SYNC after the data still to do */
	int         error;
};

static struct lx_ext4_block_info info;
static struct task_struct       *block_task;


static void next_step(struct lx_bio *lb)
{
	struct bio *bio = lb->bio;

	if (!lb->error && lb->preflush) {
		lb->preflush = 0;
		lx_ext4_block_submit(LX_EXT4_BLOCK_SYNC, 0, 0, lb);
		return;
	}

	if (!lb->error && lb->data) {
		unsigned long long const byte  = (unsigned long long)bio->bi_iter.bi_sector << SECTOR_SHIFT;
		unsigned long      const count = bio->bi_iter.bi_size / info.block_size;

		lb->data = 0;
		lx_ext4_block_submit(op_is_write(bio_op(bio)) ? LX_EXT4_BLOCK_WRITE
		                                               : LX_EXT4_BLOCK_READ,
		                     byte / info.block_size, count, lb);
		return;
	}

	if (!lb->error && lb->fua) {
		lb->fua = 0;
		lx_ext4_block_submit(LX_EXT4_BLOCK_SYNC, 0, 0, lb);
		return;
	}

	bio->bi_status = lb->error ? BLK_STS_IOERR : BLK_STS_OK;
	bio_endio(bio);
	kfree(lb);
}


static void lx_ext4_submit_bio(struct bio *bio)
{
	struct lx_bio *lb;

	bio = bio_split_to_limits(bio);
	if (!bio)
		return;

	switch (bio_op(bio)) {
	case REQ_OP_READ:
	case REQ_OP_WRITE:
	case REQ_OP_FLUSH:
		break;
	default:
		bio->bi_status = BLK_STS_NOTSUPP;
		bio_endio(bio);
		return;
	}

	lb = kmalloc(sizeof(*lb), GFP_NOIO);
	if (!lb) {
		bio_io_error(bio);
		return;
	}

	lb->bio      = bio;
	lb->preflush = !!(bio->bi_opf & REQ_PREFLUSH);
	lb->data     = bio_has_data(bio) && bio->bi_iter.bi_size;
	lb->fua      = !!(bio->bi_opf & REQ_FUA) && lb->data;
	lb->error    = 0;

	/*
	 * The block task submits the job when the submitter yields: the bios
	 * the submitter issues before go out with one signal to the server
	 */
	next_step(lb);
	lx_ext4_block_signal();
}


/*
 * Copy between a window of the bio's data at byte 'offset' and 'buf'
 */
static void copy_bio(struct bio *bio, unsigned long offset, char *buf,
                     unsigned long length, int to_bio)
{
	struct bio_vec    bv;
	struct bvec_iter  iter;
	unsigned long     pos = 0;

	bio_for_each_segment(bv, bio, iter) {
		unsigned long const end = pos + bv.bv_len;

		if (end > offset && length) {
			unsigned long const skip  = offset > pos ? offset - pos : 0;
			unsigned long const n     = min(bv.bv_len - skip, length);
			char             *  const page = bvec_kmap_local(&bv);

			if (to_bio) memcpy(page + skip, buf, n);
			else        memcpy(buf, page + skip, n);

			kunmap_local(page);

			buf    += n;
			offset += n;
			length -= n;
		}
		pos = end;
		if (!length)
			break;
	}
}


void lx_ext4_block_write_content(void *tag, unsigned long offset,
                                 char *dst, unsigned long length)
{
	struct lx_bio *lb = tag;
	copy_bio(lb->bio, offset, dst, length, 0);
}


void lx_ext4_block_read_content(void *tag, unsigned long offset,
                                char const *src, unsigned long length)
{
	struct lx_bio *lb = tag;
	copy_bio(lb->bio, offset, (char *)src, length, 1);
}


void lx_ext4_block_completed(void *tag, int success)
{
	struct lx_bio *lb = tag;

	if (!success)
		lb->error = 1;

	next_step(lb);
}


static int block_task_function(void *arg)
{
	for (;;) {
		lx_ext4_block_update();
		lx_emul_task_schedule(true);
	}
	return 0;
}


void lx_ext4_block_signal(void)
{
	if (block_task)
		lx_emul_task_unblock(block_task);
}


static const struct block_device_operations lx_ext4_fops = {
	.owner      = THIS_MODULE,
	.submit_bio = lx_ext4_submit_bio,
};


int lx_ext4_block_register(unsigned int *devt)
{
	struct queue_limits lim = {
		.logical_block_size  = 0,
		.physical_block_size = 0,
		.max_hw_sectors      = 2048,     /* 1 MiB per Block operation */
		.io_opt              = 512*1024, /* readahead of 1 MiB (2 x io_opt) */
		.max_segments        = BIO_MAX_VECS,
		.features            = BLK_FEAT_WRITE_CACHE | BLK_FEAT_FUA,
	};
	struct gendisk *disk;
	int major, err, pid;

	lx_ext4_block_info(&info);

	if (info.block_size < 512 || info.block_size > PAGE_SIZE) {
		printk("lx_ext4: block size %lu not supported\n", info.block_size);
		return -EINVAL;
	}

	lim.logical_block_size  = info.block_size;
	lim.physical_block_size = info.block_size;

	major = register_blkdev(0, "lx_ext4");
	if (major < 0)
		return major;

	disk = blk_alloc_disk(&lim, NUMA_NO_NODE);
	if (IS_ERR(disk))
		return PTR_ERR(disk);

	disk->major       = major;
	disk->first_minor = 0;
	disk->minors      = 1;
	disk->fops        = &lx_ext4_fops;
	disk->flags      |= GENHD_FL_NO_PART;   /* the volume is the whole device */
	strscpy(disk->disk_name, "lx_ext4", sizeof(disk->disk_name));
	set_capacity(disk, info.block_count * (info.block_size >> SECTOR_SHIFT));

	if (!info.writeable)
		set_disk_ro(disk, true);

	pid        = kernel_thread(block_task_function, NULL, "lx_ext4_block",
	                           CLONE_FS | CLONE_FILES);
	block_task = find_task_by_pid_ns(pid, NULL);

	err = add_disk(disk);
	if (err)
		return err;

	*devt = new_encode_dev(disk_devt(disk));
	return 0;
}
