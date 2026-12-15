// SPDX-License-Identifier: GPL-2.0-only
/*
 * kmod-g1425mb-omci: /dev/g1425mb-omci, the channel between the OMCI daemon
 * (omcid) and the GPON MAC of the Nokia G-1425-MB OpenWrt port.
 *
 *   - read()/poll(): OMCI frames a provider passed in with g1425mb_omci_rx();
 *   - write(): handed to the provider's transmit hook (g1425mb_omci_set_xmit)
 *     for the OMCC port while the OMCC is up; -EPERM without a provider,
 *     -ENOLINK while the OMCC is down;
 *   - ioctl(): the datapath description (T-CONT, GEM ports, VLAN rules,
 *     multicast ranges) is validated and kept (debugfs), and each commit
 *     is handed to the provider's datapath hook (g1425mb_omci_set_dp),
 *     which programs its GEM ports and VLAN rules; this module itself
 *     programs nothing;
 *   - G1425MB_OMCI_IOC_RESET: -EOPNOTSUPP (restarting activation is the
 *     PLOAM side's business, not this module's).
 * It does not touch the optics or any GPON register itself.
 */
#include <linux/debugfs.h>
#include <linux/fs.h>
#include <linux/miscdevice.h>
#include <linux/module.h>
#include <linux/mutex.h>
#include <linux/poll.h>
#include <linux/seq_file.h>
#include <linux/slab.h>
#include <linux/spinlock.h>
#include <linux/uaccess.h>
#include <linux/wait.h>

#include "g1425mb_omci_uapi.h"
#include "g1425mb_omci_kapi.h"

#define RXQ		16
#define DP_MAX		64

struct rx_slot {
	u16 len;
	u8 d[G1425MB_OMCI_MAX_FRAME];
};

struct dp_set {
	struct g1425mb_omci_tcont tc[DP_MAX];
	struct g1425mb_omci_gem gem[DP_MAX];
	struct g1425mb_omci_vlan vl[DP_MAX];
	struct g1425mb_omci_mcast mc[16];
	unsigned int ntc, ngem, nvl, nmc;
};

static struct {
	spinlock_t lock;		/* rx ring, link state, counters */
	struct rx_slot *rx;
	unsigned int head, count;
	wait_queue_head_t wq;
	u8 onu_state, onu_id;
	u16 omcc_port;
	bool omcc_valid;
	u32 rx_frames, rx_dropped, tx_refused, tx_frames, tx_errors;

	struct mutex tx_lock;		/* xmit hook */
	int (*xmit)(void *arg, u16 port, const void *frame, size_t len);
	void *xmit_arg;

	struct mutex dp_lock;		/* staged / committed datapath, open */
	struct dp_set *staged, *committed;
	void (*dp_commit)(void *arg, const struct g1425mb_omci_gem *gem, unsigned int ngem,
			  const struct g1425mb_omci_vlan *vl, unsigned int nvl);
	void *dp_arg;
	u32 dp_commits;
	bool session;
	bool open;
	struct dentry *dbg;
} g = {
	.lock = __SPIN_LOCK_UNLOCKED(g.lock),
	.wq = __WAIT_QUEUE_HEAD_INITIALIZER(g.wq),
	.dp_lock = __MUTEX_INITIALIZER(g.dp_lock),
	.tx_lock = __MUTEX_INITIALIZER(g.tx_lock),
	.onu_id = 0xff,
	.omcc_port = 0xffff,
};

int g1425mb_omci_rx(u16 gem_port, const void *frame, size_t len)
{
	unsigned long flags;
	int ret = 0;

	if (len < 40 || len > G1425MB_OMCI_MAX_FRAME)
		return -EINVAL;
	spin_lock_irqsave(&g.lock, flags);
	if (!g.omcc_valid || gem_port != g.omcc_port) {
		ret = -EINVAL;
	} else if (!g.rx || g.count == RXQ) {
		g.rx_dropped++;
		ret = -ENOSPC;
	} else {
		struct rx_slot *s = &g.rx[(g.head + g.count) % RXQ];

		s->len = len;
		memcpy(s->d, frame, len);
		g.count++;
		g.rx_frames++;
	}
	spin_unlock_irqrestore(&g.lock, flags);
	if (!ret)
		wake_up_interruptible(&g.wq);
	return ret;
}
EXPORT_SYMBOL_GPL(g1425mb_omci_rx);

void g1425mb_omci_set_link(u8 onu_state, u8 onu_id, u16 omcc_port, bool omcc_valid)
{
	unsigned long flags;

	spin_lock_irqsave(&g.lock, flags);
	g.onu_state = onu_state;
	g.onu_id = onu_id;
	g.omcc_port = omcc_valid ? omcc_port : 0xffff;
	g.omcc_valid = omcc_valid;
	if (!omcc_valid)
		g.count = 0;	/* frames of an old OMCC session are stale */
	spin_unlock_irqrestore(&g.lock, flags);
}
EXPORT_SYMBOL_GPL(g1425mb_omci_set_link);

void g1425mb_omci_set_xmit(int (*xmit)(void *arg, u16 omcc_port,
				      const void *frame, size_t len), void *arg)
{
	mutex_lock(&g.tx_lock);
	g.xmit = xmit;
	g.xmit_arg = xmit ? arg : NULL;
	mutex_unlock(&g.tx_lock);
}
EXPORT_SYMBOL_GPL(g1425mb_omci_set_xmit);

/* called with dp_lock held */
static void dp_hand_over(void)
{
	struct dp_set *c = g.committed;

	if (g.dp_commit) {
		g.dp_commit(g.dp_arg, c->gem, c->ngem, c->vl, c->nvl);
		g.dp_commits++;
	}
}

void g1425mb_omci_set_dp(void (*commit)(void *arg,
				       const struct g1425mb_omci_gem *gem, unsigned int ngem,
				       const struct g1425mb_omci_vlan *vl, unsigned int nvl),
			void *arg)
{
	mutex_lock(&g.dp_lock);
	g.dp_commit = commit;
	g.dp_arg = commit ? arg : NULL;
	dp_hand_over();
	mutex_unlock(&g.dp_lock);
}
EXPORT_SYMBOL_GPL(g1425mb_omci_set_dp);

/* ------------------------------------------------------------ chardev */

static int omci_open(struct inode *inode, struct file *f)
{
	int ret = 0;

	mutex_lock(&g.dp_lock);
	if (g.open)
		ret = -EBUSY;	/* one daemon */
	else
		g.open = true;
	mutex_unlock(&g.dp_lock);
	return ret ? ret : nonseekable_open(inode, f);
}

static int omci_release(struct inode *inode, struct file *f)
{
	mutex_lock(&g.dp_lock);
	g.open = false;
	g.session = false;
	mutex_unlock(&g.dp_lock);
	return 0;
}

static ssize_t omci_read(struct file *f, char __user *buf, size_t n, loff_t *off)
{
	struct rx_slot *s;
	unsigned long flags;
	u8 *tmp;
	size_t len;
	int ret;

	tmp = kmalloc(G1425MB_OMCI_MAX_FRAME, GFP_KERNEL);
	if (!tmp)
		return -ENOMEM;
	for (;;) {
		spin_lock_irqsave(&g.lock, flags);
		if (g.count)
			break;
		spin_unlock_irqrestore(&g.lock, flags);
		if (f->f_flags & O_NONBLOCK) {
			kfree(tmp);
			return -EAGAIN;
		}
		ret = wait_event_interruptible(g.wq, READ_ONCE(g.count) != 0);
		if (ret) {
			kfree(tmp);
			return ret;
		}
	}
	s = &g.rx[g.head];
	len = s->len;
	memcpy(tmp, s->d, len);
	g.head = (g.head + 1) % RXQ;
	g.count--;
	spin_unlock_irqrestore(&g.lock, flags);

	if (n < len) {
		kfree(tmp);
		return -EMSGSIZE;	/* the frame is consumed: read with a big buffer */
	}
	ret = copy_to_user(buf, tmp, len) ? -EFAULT : (int)len;
	kfree(tmp);
	return ret;
}

/* one OMCI frame to the provider, for the OMCC port */
static ssize_t omci_write(struct file *f, const char __user *buf, size_t n, loff_t *off)
{
	unsigned long flags;
	bool up;
	u16 port;
	u8 *tmp;
	int ret;

	if (n < 40 || n > G1425MB_OMCI_MAX_FRAME)
		return -EINVAL;
	tmp = memdup_user(buf, n);
	if (IS_ERR(tmp))
		return PTR_ERR(tmp);
	spin_lock_irqsave(&g.lock, flags);
	up = g.omcc_valid;
	port = g.omcc_port;
	spin_unlock_irqrestore(&g.lock, flags);

	mutex_lock(&g.tx_lock);
	if (!g.xmit)
		ret = -EPERM;
	else if (!up)
		ret = -ENOLINK;
	else
		ret = g.xmit(g.xmit_arg, port, tmp, n);
	mutex_unlock(&g.tx_lock);
	kfree(tmp);

	spin_lock_irqsave(&g.lock, flags);
	if (!ret)
		g.tx_frames++;
	else if (ret == -EPERM)
		g.tx_refused++;
	else
		g.tx_errors++;
	spin_unlock_irqrestore(&g.lock, flags);
	return ret ? ret : (ssize_t)n;
}

static __poll_t omci_poll(struct file *f, poll_table *wait)
{
	poll_wait(f, &g.wq, wait);
	return READ_ONCE(g.count) ? EPOLLIN | EPOLLRDNORM : 0;
}

static long omci_ioctl(struct file *f, unsigned int cmd, unsigned long arg)
{
	void __user *u = (void __user *)arg;
	struct dp_set *s = g.staged;
	long ret = 0;

	if (cmd == G1425MB_OMCI_IOC_INFO) {
		struct g1425mb_omci_info info = { .api_version = G1425MB_OMCI_API_VERSION };
		unsigned long flags;

		spin_lock_irqsave(&g.lock, flags);
		info.flags = (READ_ONCE(g.xmit) ? 0 : G1425MB_OMCI_F_RX_ONLY | G1425MB_OMCI_F_STUB) |
			     (g.omcc_valid ? G1425MB_OMCI_F_OMCC_UP : 0);
		info.onu_state = g.onu_state;
		info.onu_id = g.onu_id;
		info.omcc_port = g.omcc_port;
		info.rx_frames = g.rx_frames;
		info.tx_refused = g.tx_refused;
		info.rx_dropped = g.rx_dropped;
		spin_unlock_irqrestore(&g.lock, flags);
		return copy_to_user(u, &info, sizeof(info)) ? -EFAULT : 0;
	}
	if (cmd == G1425MB_OMCI_IOC_RESET)
		return -EOPNOTSUPP;

	mutex_lock(&g.dp_lock);
	switch (cmd) {
	case G1425MB_OMCI_IOC_FLUSH:
		memset(s, 0, sizeof(*s));
		g.session = true;
		break;
	case G1425MB_OMCI_IOC_TCONT:
		if (!g.session || s->ntc >= DP_MAX)
			ret = g.session ? -ENOSPC : -EINVAL;
		else if (copy_from_user(&s->tc[s->ntc], u, sizeof(s->tc[0])))
			ret = -EFAULT;
		else
			s->ntc++;
		break;
	case G1425MB_OMCI_IOC_GEM:
		if (!g.session || s->ngem >= DP_MAX)
			ret = g.session ? -ENOSPC : -EINVAL;
		else if (copy_from_user(&s->gem[s->ngem], u, sizeof(s->gem[0])))
			ret = -EFAULT;
		else if (s->gem[s->ngem].port_id > 4095 || !s->gem[s->ngem].direction ||
			 s->gem[s->ngem].direction > G1425MB_GEM_BIDIR)
			ret = -EINVAL;
		else
			s->ngem++;
		break;
	case G1425MB_OMCI_IOC_VLAN:
		if (!g.session || s->nvl >= DP_MAX)
			ret = g.session ? -ENOSPC : -EINVAL;
		else if (copy_from_user(&s->vl[s->nvl], u, sizeof(s->vl[0])))
			ret = -EFAULT;
		else if (!s->vl[s->nvl].action || s->vl[s->nvl].action > G1425MB_VLAN_DROP)
			ret = -EINVAL;
		else
			s->nvl++;
		break;
	case G1425MB_OMCI_IOC_MCAST:
		if (!g.session || s->nmc >= ARRAY_SIZE(s->mc))
			ret = g.session ? -ENOSPC : -EINVAL;
		else if (copy_from_user(&s->mc[s->nmc], u, sizeof(s->mc[0])))
			ret = -EFAULT;
		else
			s->nmc++;
		break;
	case G1425MB_OMCI_IOC_COMMIT:
		if (!g.session) {
			ret = -EINVAL;
			break;
		}
		memcpy(g.committed, s, sizeof(*s));
		g.session = false;
		dp_hand_over();
		break;
	default:
		ret = -ENOTTY;
	}
	mutex_unlock(&g.dp_lock);
	return ret;
}

static const struct file_operations omci_fops = {
	.owner = THIS_MODULE,
	.open = omci_open,
	.release = omci_release,
	.read = omci_read,
	.write = omci_write,
	.poll = omci_poll,
	.unlocked_ioctl = omci_ioctl,
	.compat_ioctl = compat_ptr_ioctl,
};

static struct miscdevice omci_misc = {
	.minor = MISC_DYNAMIC_MINOR,
	.name = "g1425mb-omci",
	.fops = &omci_fops,
	.mode = 0600,
};

/* ------------------------------------------------------------ debugfs */

static int dp_show(struct seq_file *m, void *v)
{
	struct dp_set *c;
	unsigned int i;

	mutex_lock(&g.dp_lock);
	c = g.committed;
	seq_printf(m, "# committed datapath (provider hook %s, %u hand-overs)\n",
		   g.dp_commit ? "registered" : "absent", g.dp_commits);
	for (i = 0; i < c->ntc; i++)
		seq_printf(m, "tcont me=0x%04x alloc=%u\n", c->tc[i].me_id, c->tc[i].alloc_id);
	for (i = 0; i < c->ngem; i++)
		seq_printf(m, "gem port=%u alloc=%u dir=%u role=%u queue=%u\n", c->gem[i].port_id,
			   c->gem[i].alloc_id, c->gem[i].direction, c->gem[i].role,
			   c->gem[i].us_priority_queue);
	for (i = 0; i < c->nvl; i++)
		seq_printf(m, "vlan uni=0x%04x net=0x%04x action=%u pcp=%u/%u dbl=%u gem0=%u\n",
			   c->vl[i].uni_vid, c->vl[i].net_vid, c->vl[i].action, c->vl[i].pcp_mode,
			   c->vl[i].pcp, c->vl[i].double_tagged, c->vl[i].gem_by_pcp[0]);
	for (i = 0; i < c->nmc; i++)
		seq_printf(m, "mcast gem=%u %pI4h-%pI4h\n", c->mc[i].gem_port, &c->mc[i].ip_start,
			   &c->mc[i].ip_end);
	mutex_unlock(&g.dp_lock);
	return 0;
}
DEFINE_SHOW_ATTRIBUTE(dp);

static int __init g1425mb_omci_init(void)
{
	int ret;

	g.rx = kcalloc(RXQ, sizeof(*g.rx), GFP_KERNEL);
	g.staged = kzalloc(sizeof(*g.staged), GFP_KERNEL);
	g.committed = kzalloc(sizeof(*g.committed), GFP_KERNEL);
	if (!g.rx || !g.staged || !g.committed) {
		ret = -ENOMEM;
		goto err;
	}
	ret = misc_register(&omci_misc);
	if (ret)
		goto err;
	g.dbg = debugfs_create_dir("g1425mb-omci", NULL);
	debugfs_create_file("datapath", 0400, g.dbg, NULL, &dp_fops);
	debugfs_create_u32("rx_frames", 0400, g.dbg, &g.rx_frames);
	debugfs_create_u32("rx_dropped", 0400, g.dbg, &g.rx_dropped);
	debugfs_create_u32("tx_frames", 0400, g.dbg, &g.tx_frames);
	debugfs_create_u32("tx_errors", 0400, g.dbg, &g.tx_errors);
	debugfs_create_u32("tx_refused", 0400, g.dbg, &g.tx_refused);
	pr_info("g1425mb-omci: OMCI channel ready\n");
	return 0;
err:
	kfree(g.rx);
	kfree(g.staged);
	kfree(g.committed);
	return ret;
}

static void __exit g1425mb_omci_exit(void)
{
	debugfs_remove_recursive(g.dbg);
	misc_deregister(&omci_misc);
	kfree(g.rx);
	kfree(g.staged);
	kfree(g.committed);
}

module_init(g1425mb_omci_init);
module_exit(g1425mb_omci_exit);
MODULE_DESCRIPTION("Nokia G-1425-MB OMCI channel for omcid");
MODULE_LICENSE("GPL");
