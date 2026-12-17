/* Derived from reference/simplebuf.c (Lecture9/step12.c).
 * Ring buffer, blocking I/O, EOF, O_NONBLOCK,
 * atomic writes up to 64 bytes, and poll.
 */
#include <linux/init.h>
#include <linux/module.h>
#include <linux/fs.h>
#include <linux/uaccess.h>
#include <linux/minmax.h>
#include <linux/cdev.h>
#include <linux/device.h>
#include <linux/slab.h>
#include <linux/mutex.h>
#include <linux/string.h>
#include <linux/wait.h>
#include <linux/compiler.h>
#include <linux/poll.h>

#define NDEVS 2
#define SBPIPE_ATOMIC_LIMIT 64U

static unsigned int capacity = 4096;
module_param(capacity, uint, 0444);
MODULE_PARM_DESC(capacity, "Buffer capacity in bytes (minimum 64)");

static int trace;
module_param(trace, int, 0444);
MODULE_PARM_DESC(trace, "Log each callback: 0 = off, 1 = on");

struct sbpipe_dev {
    char *data;
    size_t read_pos;
    size_t write_pos;
    size_t used;
    unsigned int writers;
    struct mutex lock;
    wait_queue_head_t readq;
    wait_queue_head_t writeq;
    struct cdev cdev;
};

static struct sbpipe_dev devs[NDEVS];
static dev_t base_dev;
static struct class *sb_class;

static dev_t sb_devt(int i)
{
    return MKDEV(MAJOR(base_dev), MINOR(base_dev) + i);
}

static int sbpipe_open(struct inode *inode, struct file *file)
{
    struct sbpipe_dev *dev =
        container_of(inode->i_cdev, struct sbpipe_dev, cdev);
    int ret;

    ret = stream_open(inode, file);
    if (ret)
        return ret;

    file->private_data = dev;

    if (file->f_mode & FMODE_WRITE) {
        if (mutex_lock_interruptible(&dev->lock))
            return -ERESTARTSYS;

        WRITE_ONCE(dev->writers, dev->writers + 1);
        mutex_unlock(&dev->lock);
    }

    if (trace)
        pr_info("sbpipe: open, dev %td\n", dev - devs);

    return 0;
}

static int sbpipe_release(struct inode *inode, struct file *file)
{
    struct sbpipe_dev *dev = file->private_data;

    if (file->f_mode & FMODE_WRITE) {
        mutex_lock(&dev->lock);
        WRITE_ONCE(dev->writers, dev->writers - 1);
        mutex_unlock(&dev->lock);

        /* Wake readers so they can detect EOF. */
        wake_up_interruptible(&dev->readq);
    }

    if (trace)
        pr_info("sbpipe: release, dev %td\n", dev - devs);

    return 0;
}

static ssize_t sbpipe_read(struct file *file, char __user *buf,
                          size_t count, loff_t *ppos)
{
    struct sbpipe_dev *dev = file->private_data;
    size_t n, first;
    ssize_t ret;

    if (count == 0)
        return 0;

    for (;;) {
        if (mutex_lock_interruptible(&dev->lock))
            return -ERESTARTSYS;

        if (dev->used > 0)
            break;

        if (dev->writers == 0) {
            mutex_unlock(&dev->lock);
            return 0;
        }

        if (file->f_flags & O_NONBLOCK) {
            mutex_unlock(&dev->lock);
            return -EAGAIN;
        }

        /* Release the lock before waiting. */

        ret = wait_event_interruptible(dev->readq,
                READ_ONCE(dev->used) > 0 ||
                READ_ONCE(dev->writers) == 0);


        mutex_unlock(&dev->lock);
        if (ret)
            return -ERESTARTSYS;

        /* Loop back, acquire the lock, and recheck. */
    }

    /* The mutex remains held here. */
    n = min_t(size_t, count, dev->used);
    first = min_t(size_t, n, capacity - dev->read_pos);

    if (copy_to_user(buf, dev->data + dev->read_pos, first)) {
        ret = -EFAULT;
        goto out_unlock;
    }

    if (n > first &&
        copy_to_user(buf + first, dev->data, n - first)) {
        ret = -EFAULT;
        goto out_unlock;
    }

    /* Commit only after all copies succeed. */
    dev->read_pos = (dev->read_pos + n) % capacity;
    WRITE_ONCE(dev->used, dev->used - n);
    ret = n;

    if (trace)
        pr_info("sbpipe: read %zu bytes from dev %td, used=%zu\n",
                n, dev - devs, dev->used);

out_unlock:
    mutex_unlock(&dev->lock);

    if (ret > 0)
        wake_up_interruptible(&dev->writeq);

    return ret;
}

static ssize_t sbpipe_write(struct file *file, const char __user *buf,
                           size_t count, loff_t *ppos)
{
    struct sbpipe_dev *dev = file->private_data;
    char *tmp;
    size_t available, needed, n, first;
    ssize_t ret;

    if (count == 0)
        return 0;

    /*
     * Small writes require space for the whole request.
     * Large writes may proceed when at least one byte fits.
     */
    needed = count <= SBPIPE_ATOMIC_LIMIT ? count : 1;

    for (;;) {
        if (mutex_lock_interruptible(&dev->lock))
            return -ERESTARTSYS;

        available = capacity - dev->used;

        if (available >= needed)
            break;

        if (file->f_flags & O_NONBLOCK) {
            mutex_unlock(&dev->lock);
            return -EAGAIN;
        }

        /* Release the lock before waiting. */
        mutex_unlock(&dev->lock);

        ret = wait_event_interruptible(dev->writeq,
                capacity - READ_ONCE(dev->used) >= needed);

        if (ret)
            return -ERESTARTSYS;
    }

    /*
     * The mutex remains held.
     * For count <= 64, enough space guarantees n == count.
     */
    n = min_t(size_t, count, available);

    tmp = kmalloc(n, GFP_KERNEL);
    if (!tmp) {
        ret = -ENOMEM;
        goto out_unlock;
    }

    /* Stage user data before modifying the ring buffer. */
    if (copy_from_user(tmp, buf, n)) {
        kfree(tmp);
        ret = -EFAULT;
        goto out_unlock;
    }

    first = min_t(size_t, n, capacity - dev->write_pos);
    memcpy(dev->data + dev->write_pos, tmp, first);

    if (n > first)
        memcpy(dev->data, tmp + first, n - first);

    kfree(tmp);

    dev->write_pos = (dev->write_pos + n) % capacity;
    WRITE_ONCE(dev->used, dev->used + n);
    ret = n;

    if (trace)
        pr_info("sbpipe: wrote %zu bytes to dev %td, used=%zu\n",
                n, dev - devs, dev->used);

out_unlock:
    mutex_unlock(&dev->lock);

    if (ret > 0)
        wake_up_interruptible(&dev->readq);

    return ret;
}

static __poll_t sbpipe_poll(struct file *file, poll_table *wait)
{
    struct sbpipe_dev *dev = file->private_data;
    __poll_t mask = 0;

    /* Register before checking state to avoid a missed wakeup. */
    poll_wait(file, &dev->readq, wait);
    poll_wait(file, &dev->writeq, wait);

    mutex_lock(&dev->lock);

    if (dev->used > 0)
        mask |= EPOLLIN | EPOLLRDNORM;

    if (dev->used < capacity)
        mask |= EPOLLOUT | EPOLLWRNORM;

    if (dev->writers == 0)
        mask |= EPOLLHUP;

    mutex_unlock(&dev->lock);

    return mask;
}

static const struct file_operations sbpipe_fops = {
    .owner = THIS_MODULE,
    .open = sbpipe_open,
    .release = sbpipe_release,
    .read = sbpipe_read,
    .write = sbpipe_write,
    .poll = sbpipe_poll,
};

static int __init sbpipe_init(void)
{
    struct device *d;
    int ret;
    int i;

    if (trace != 0 && trace != 1)
        return -EINVAL;

    if (capacity < SBPIPE_ATOMIC_LIMIT) {
        pr_err("sbpipe: capacity must be at least %u\n",
               SBPIPE_ATOMIC_LIMIT);
        return -EINVAL;
    }

    for (i = 0; i < NDEVS; i++) {
        devs[i].data = kzalloc(capacity, GFP_KERNEL);
        if (!devs[i].data) {
            ret = -ENOMEM;
            goto err_buffers;
        }

        devs[i].read_pos = 0;
        devs[i].write_pos = 0;
        devs[i].used = 0;
        devs[i].writers = 0;

        mutex_init(&devs[i].lock);
        init_waitqueue_head(&devs[i].readq);
        init_waitqueue_head(&devs[i].writeq);
    }

    ret = alloc_chrdev_region(&base_dev, 0, NDEVS, "sbpipe");
    if (ret)
        goto err_buffers;

    sb_class = class_create("sbpipe");
    if (IS_ERR(sb_class)) {
        ret = PTR_ERR(sb_class);
        goto err_unregister;
    }

    for (i = 0; i < NDEVS; i++) {
        cdev_init(&devs[i].cdev, &sbpipe_fops);
        devs[i].cdev.owner = THIS_MODULE;

        ret = cdev_add(&devs[i].cdev, sb_devt(i), 1);
        if (ret)
            goto err_devices;

        d = device_create(sb_class, NULL, sb_devt(i),
                          NULL, "sbpipe%d", i);

        if (IS_ERR(d)) {
            ret = PTR_ERR(d);
            goto err_cdev;
        }
    }

    pr_info("sbpipe: loaded, %d devices, capacity=%u, major=%u\n",
            NDEVS, capacity, MAJOR(base_dev));

    return 0;

err_cdev:
    cdev_del(&devs[i].cdev);

err_devices:
    while (--i >= 0) {
        device_destroy(sb_class, sb_devt(i));
        cdev_del(&devs[i].cdev);
    }

    class_destroy(sb_class);

err_unregister:
    unregister_chrdev_region(base_dev, NDEVS);

err_buffers:
    for (i = 0; i < NDEVS; i++)
        kfree(devs[i].data);

    return ret;
}

static void __exit sbpipe_exit(void)
{
    int i = NDEVS;

    while (--i >= 0) {
        device_destroy(sb_class, sb_devt(i));
        cdev_del(&devs[i].cdev);
        kfree(devs[i].data);
    }

    class_destroy(sb_class);
    unregister_chrdev_region(base_dev, NDEVS);

    pr_info("sbpipe: unloaded\n");
}

module_init(sbpipe_init);
module_exit(sbpipe_exit);

MODULE_LICENSE("GPL");
MODULE_DESCRIPTION("sbpipe: ring-buffer device with atomic writes and poll");
