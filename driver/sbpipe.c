/* Developed from Lecture9/step12.c.
 * Stage: two devices with dynamically allocated buffers.
 */
#include <linux/init.h>
#include <linux/module.h>
#include <linux/fs.h>
#include <linux/uaccess.h>
#include <linux/minmax.h>
#include <linux/cdev.h>
#include <linux/device.h>
#include <linux/slab.h>

#define NDEVS 2

static unsigned int capacity = 4096;
module_param(capacity, uint, 0444);
MODULE_PARM_DESC(capacity, "Buffer capacity in bytes");

static int trace;
module_param(trace, int, 0444);
MODULE_PARM_DESC(trace, "Log each callback: 0 = off, 1 = on");

struct sbpipe_dev {
    char *data;
    size_t len;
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

    file->private_data = dev;

    if (trace)
        pr_info("sbpipe: open, minor %u (dev %td)\n",
                iminor(inode), dev - devs);

    return 0;
}

static int sbpipe_release(struct inode *inode, struct file *file)
{
    struct sbpipe_dev *dev = file->private_data;

    if (trace)
        pr_info("sbpipe: release, dev %td\n", dev - devs);

    return 0;
}

static ssize_t sbpipe_read(struct file *file, char __user *buf,
                          size_t count, loff_t *ppos)
{
    struct sbpipe_dev *dev = file->private_data;
    size_t n;

    if (*ppos >= dev->len)
        return 0;

    n = min_t(size_t, count, dev->len - *ppos);

    if (copy_to_user(buf, dev->data + *ppos, n))
        return -EFAULT;

    *ppos += n;
    return n;
}

static ssize_t sbpipe_write(struct file *file, const char __user *buf,
                           size_t count, loff_t *ppos)
{
    struct sbpipe_dev *dev = file->private_data;

    if (count > capacity)
        return -ENOSPC;

    if (count == 0)
        return 0;

    dev->len = 0;

    if (copy_from_user(dev->data, buf, count))
        return -EFAULT;

    dev->len = count;

    if (trace)
        pr_info("sbpipe: write %zu bytes to dev %td: %.*s",
                count, dev - devs, (int)dev->len, dev->data);

    return count;
}

static loff_t sbpipe_llseek(struct file *file, loff_t off, int whence)
{
    struct sbpipe_dev *dev = file->private_data;
    loff_t pos;

    switch (whence) {
    case SEEK_SET:
        pos = off;
        break;
    case SEEK_CUR:
        pos = file->f_pos + off;
        break;
    case SEEK_END:
        pos = dev->len + off;
        break;
    default:
        return -EINVAL;
    }

    if (pos < 0 || pos > capacity)
        return -EINVAL;

    file->f_pos = pos;
    return pos;
}

static const struct file_operations sbpipe_fops = {
    .owner = THIS_MODULE,
    .open = sbpipe_open,
    .release = sbpipe_release,
    .read = sbpipe_read,
    .write = sbpipe_write,
    .llseek = sbpipe_llseek,
};

static int __init sbpipe_init(void)
{
    struct device *d;
    int ret;
    int i;

    pr_info("sbpipe: init started\n");

    if (trace != 0 && trace != 1) {
        pr_err("sbpipe: trace must be 0 or 1, got %d\n", trace);
        return -EINVAL;
    }

    if (capacity == 0)
        return -EINVAL;

    /* Allocate one independent buffer per device. */
    for (i = 0; i < NDEVS; i++) {
        devs[i].data = kzalloc(capacity, GFP_KERNEL);
        if (!devs[i].data) {
            ret = -ENOMEM;
            goto err_buffers;
        }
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

    pr_info("sbpipe: loaded, %d devices at %u:%u (trace=%d)\n",
            NDEVS, MAJOR(base_dev), MINOR(base_dev), trace);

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
MODULE_DESCRIPTION("sbpipe: memory-backed character device");
