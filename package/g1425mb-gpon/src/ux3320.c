// SPDX-License-Identifier: GPL-2.0-only
/*
 * Xiamen UX UX3320B1 optical frontend, RECEIVE-ONLY build for the Nokia
 * G-1425-MB.
 *
 * Derived from drivers/net/optical/ux/ux3320.c in
 * github.com/Sirherobrine23/airoha_kernel branch airoha_all, commit
 * 83fc64e197ba81758c38054245335d4d81ea7816 (GPL-2.0-only, Matheus Sampaio
 * Queiroga). The A2 lower half is shared; register 0x7f selects the upper
 * 128-byte bank.
 *
 * Changes for the RX-only bring-up (g1425mb_rx_only.h):
 *  - ux3320_write() is the only write path. It allows the bank selector
 *    0x7f, the stock value 0x42 for 0x6e (soft TX disable on) and, through
 *    "rx_init", the receive-side registers of ux3320_rx_reg_ok() (bank 6
 *    APD table, non-TX bank 3 device settings). The laser calibration
 *    image, bias/modulation LUTs (banks 4/5), clearing the soft TX disable
 *    and every other register write are gone;
 *  - ->tx_enable(true) and ->tx_rearm() return -EPERM. ->tx_enable(false)
 *    succeeds without touching the chip: the laser is held off by the
 *    board's TX_DISABLE line (SoC GPIO16, a gpio-hog in the DT);
 *  - the bank selector is restored to its value at probe after every
 *    banked read;
 *  - adds a read-only "status" sysfs file (DDM values, status bits) and a
 *    root-only debugfs "image" file: a read-only readback of the lower page
 *    and banks 0/3/4/5/6 in the layout of gpon/tools/ux3320_emu.py, for
 *    comparison with the offline calibration image. Both contain per-unit
 *    values: never paste them into a public place.
 */
#include <linux/debugfs.h>
#include <linux/i2c.h>
#include <linux/module.h>
#include <linux/mtd/mtd.h>
#include <linux/mutex.h>
#include <linux/optical_frontend.h>
#include <linux/property.h>
#include <linux/slab.h>
#include <linux/unaligned.h>

#include "g1425mb_rx_only.h"
#include "g1425mb_board.h"

#define UX3320_PAGE_SELECT		0x7f
#define UX3320_PAGE_SIZE		128
#define UX3320_IMAGE_SIZE		(6 * UX3320_PAGE_SIZE)
#define UX3320_STATUS			0x6e
#define UX3320_DATA_NOT_READY		BIT(0)
#define UX3320_RX_LOS			BIT(1)
#define UX3320_TX_FAULT			BIT(2)
#define UX3320_SOFT_TX_DISABLE		BIT(6)
#define UX3320_TX_DISABLE		BIT(7)
#define UX3320_CHIP_ID			0xf5
/* stock ux3320_chip_init() writes 0x6e = 0x02, 0x42, 0x02 */
#define UX3320_RX_CTRL_STOCK		0x42
#define UX3320_CHIP_ID_SIZE		8
#define UX3320_ID_BANK			3

/* Image layout of ux3320.c / ux3320_emu.py: lower, then banks 0,3,4,5,6. */
static const u8 ux3320_image_banks[] = { 0, 3, 4, 5, 6 };

struct ux3320 {
	struct i2c_client *client;
	struct optical_frontend *frontend;
	struct dentry *debugfs;
	/* Also protects the bank selector shared by all register accesses. */
	struct mutex lock;
	u8 bank_at_probe;
	int cur_bank;			/* last bank written to 0x7f, -1 unknown */
	unsigned int rx_init_writes;
	bool bosa_read;
	bool bosa_params_ok;
	bool bosa_regtables_ok;
	char chip_id[UX3320_CHIP_ID_SIZE + 1];
};

/* P1: read-only BOSA layout check.  Never writes mtd or the chip. */
static bool read_bosa = true;
module_param(read_bosa, bool, 0444);
MODULE_PARM_DESC(read_bosa, "read mtd \"bosa\" at probe and report the 0x800 layout validity (read-only, default 1)");

/*
 * Receive-side volatile init (owner authorisation 2026-12-01, "volatile
 * optics init writes"; notes/research/gpon.md 12.9). Stock
 * ux3320_chip_init() writes these registers on every boot and a power cycle
 * clears them. Allowed:
 *  - bank 6, 0x80..0xdc: the 93-byte APD bias table that stock
 *    ux3320_update_apd_lut() writes (constants from the stock module);
 *  - bank 3: only device-setting registers that no stock TX helper touches.
 *    Excluded: the per-unit calibration registers (0x83, 0x95, 0x9d,
 *    0xa8..0xcf: bias/modulation/APC words written by the stock TX
 *    calibration ioctls), the closed-loop registers 0x87..0x91 and 0x98
 *    (loop mode 0x89, ux3320_*_closeloop_init), 0xb4..0xbb next to them,
 *    the ADC mux 0xd1, the live ADC/status bytes 0xde..0xea, 0xf0..0xf4
 *    and the chip ID 0xf5..0xfc.
 * Banks 4/5 (laser bias and modulation LUTs), bank 0 and the lower page
 * are never written apart from 0x6e = 0x42 (soft TX disable on).
 */
static bool ux3320_rx_reg_ok(int bank, u8 reg)
{
	if (bank == 6)
		return reg >= 0x80 && reg <= 0xdc;
	if (bank != 3)
		return false;
	switch (reg) {
	case 0x80 ... 0x82:
	case 0x84 ... 0x86:
	case 0x92 ... 0x94:
	case 0x96 ... 0x97:
	case 0x99 ... 0x9c:
	case 0x9e ... 0xa7:
	case 0xd0:
	case 0xd2 ... 0xdd:
	case 0xdf:
	case 0xeb ... 0xef:
	case 0xfd ... 0xff:
		return true;
	default:
		return false;
	}
}

/*
 * The single write path of this driver. RX-only: the bank selector, the
 * stock soft-TX-disable value of 0x6e, and the receive-side registers of
 * ux3320_rx_reg_ok() in the bank currently selected. Nothing else, ever:
 * no laser calibration, no bias/modulation LUT, no NVM.
 */
static int ux3320_write(struct ux3320 *priv, u8 reg, u8 val)
{
	u8 buf[] = { reg, val };
	int ret;

	if (WARN_ON_ONCE(reg != UX3320_PAGE_SELECT &&
			 !(reg == UX3320_STATUS && val == UX3320_RX_CTRL_STOCK) &&
			 !(reg >= 0x80 && ux3320_rx_reg_ok(priv->cur_bank, reg))))
		return -EPERM;

	ret = i2c_master_send(priv->client, buf, sizeof(buf));
	if (reg == UX3320_PAGE_SELECT)
		priv->cur_bank = ret == sizeof(buf) ? val : -1;
	return ret == sizeof(buf) ? 0 : ret < 0 ? ret : -EIO;
}

static int ux3320_read(struct ux3320 *priv, u8 reg, void *data, u16 len)
{
	struct i2c_msg msgs[] = {
		{ .addr = priv->client->addr, .len = 1, .buf = &reg },
		{ .addr = priv->client->addr, .flags = I2C_M_RD,
		  .len = len, .buf = data },
	};
	int ret;

	ret = i2c_transfer(priv->client->adapter, msgs, ARRAY_SIZE(msgs));
	return ret == ARRAY_SIZE(msgs) ? 0 : ret < 0 ? ret : -EIO;
}

/* Caller holds priv->lock. Reads 0x80..0x80+len-1 of @bank, then restores. */
static int ux3320_read_bank(struct ux3320 *priv, u8 bank, u8 *data, u16 len)
{
	int ret, ret2;
	u16 pos, n;

	ret = ux3320_write(priv, UX3320_PAGE_SELECT, bank);
	for (pos = 0; !ret && pos < len; pos += n) {
		n = min_t(u16, 16, len - pos);
		ret = ux3320_read(priv, 0x80 + pos, data + pos, n);
	}
	ret2 = ux3320_write(priv, UX3320_PAGE_SELECT, priv->bank_at_probe);
	return ret ?: ret2;
}

static int ux3320_read_lower(struct ux3320 *priv, u8 *data)
{
	int ret = 0;
	u16 pos;

	for (pos = 0; !ret && pos < UX3320_PAGE_SIZE; pos += 16)
		ret = ux3320_read(priv, pos, data + pos, 16);
	return ret;
}

static int ux3320_set_mode(struct optical_frontend *frontend,
			   const struct optical_frontend_mode *mode)
{
	/* Only the GPON configuration is established by the B1 reference. */
	if (mode->protocol != OPTICAL_FRONTEND_PROTO_GPON ||
	    mode->tx_rate != 1244160000ULL || mode->rx_rate != 2488320000ULL ||
	    mode->flags != OPTICAL_FRONTEND_MODE_BURST_TX)
		return -EOPNOTSUPP;
	return 0;
}

static int ux3320_tx_enable(struct optical_frontend *frontend, bool enable)
{
	struct ux3320 *priv = optical_frontend_get_drvdata(frontend);

	if (enable)
		return g1425mb_tx_refused(&priv->client->dev, "UX3320 TX enable");
	/* TX is held off by the board TX_DISABLE line; nothing to write. */
	return 0;
}

static int ux3320_tx_rearm(struct optical_frontend *frontend)
{
	struct ux3320 *priv = optical_frontend_get_drvdata(frontend);

	return g1425mb_tx_refused(&priv->client->dev, "UX3320 TX rearm");
}

static int ux3320_get_state(struct optical_frontend *frontend,
			    struct optical_frontend_state *state)
{
	struct ux3320 *priv = optical_frontend_get_drvdata(frontend);
	u8 status;
	int ret;

	mutex_lock(&priv->lock);
	ret = ux3320_read(priv, UX3320_STATUS, &status, 1);
	if (!ret) {
		state->valid = OPTICAL_FRONTEND_STATE_F_PRESENT |
			       OPTICAL_FRONTEND_STATE_F_READY |
			       OPTICAL_FRONTEND_STATE_F_RX_LOS |
			       OPTICAL_FRONTEND_STATE_F_TX_FAULT |
			       OPTICAL_FRONTEND_STATE_F_TX_ENABLED;
		state->present = true;
		/* Never "ready": no calibration is loaded by this build. */
		state->ready = false;
		state->rx_los = !!(status & UX3320_RX_LOS);
		state->tx_fault = !!(status & UX3320_TX_FAULT);
		state->tx_enabled = !(status & (UX3320_TX_DISABLE | UX3320_SOFT_TX_DISABLE));
	}
	mutex_unlock(&priv->lock);
	return ret;
}

/* DDM lives in the lower half (0x60..0x6f): no bank select needed. */
static int ux3320_read_ddm(struct ux3320 *priv, u8 ddm[16])
{
	int ret;

	mutex_lock(&priv->lock);
	ret = ux3320_read(priv, 0x60, ddm, 16);
	mutex_unlock(&priv->lock);
	return ret;
}

static int ux3320_get_telemetry(struct optical_frontend *frontend,
				struct optical_frontend_telemetry *telemetry)
{
	struct ux3320 *priv = optical_frontend_get_drvdata(frontend);
	u8 ddm[16];
	int ret;

	ret = ux3320_read_ddm(priv, ddm);
	if (!ret && (ddm[UX3320_STATUS - 0x60] & UX3320_DATA_NOT_READY))
		ret = -EAGAIN;
	if (!ret) {
		telemetry->valid = OPTICAL_FRONTEND_TELEMETRY_F_TEMPERATURE |
			OPTICAL_FRONTEND_TELEMETRY_F_VOLTAGE |
			OPTICAL_FRONTEND_TELEMETRY_F_BIAS |
			OPTICAL_FRONTEND_TELEMETRY_F_TX_POWER |
			OPTICAL_FRONTEND_TELEMETRY_F_RX_POWER;
		telemetry->temperature_mc = (s16)get_unaligned_be16(ddm) * 1000 / 256;
		telemetry->voltage_uv = get_unaligned_be16(ddm + 2) * 100;
		telemetry->bias_ua = get_unaligned_be16(ddm + 4) * 2;
		telemetry->tx_power_nw = get_unaligned_be16(ddm + 6) * 100;
		telemetry->rx_power_nw = get_unaligned_be16(ddm + 8) * 100;
	}
	return ret;
}

static const struct optical_frontend_desc ux3320_desc = {
	.name = "ux3320b1",
	.type = "lddla",
	.vendor_name = "Xiamen UX",
	.part_number = "UX3320B1",
	.protocols = OPTICAL_FRONTEND_PROTO_GPON,
	.capabilities = OPTICAL_FRONTEND_CAP_TEMPERATURE |
		OPTICAL_FRONTEND_CAP_VOLTAGE | OPTICAL_FRONTEND_CAP_BIAS |
		OPTICAL_FRONTEND_CAP_TX_POWER | OPTICAL_FRONTEND_CAP_RX_POWER |
		OPTICAL_FRONTEND_CAP_TX_FAULT | OPTICAL_FRONTEND_CAP_RX_LOS |
		OPTICAL_FRONTEND_CAP_BURST_TX,
	.telemetry_cache_ms = 1000,
};

static const struct optical_frontend_ops ux3320_ops = {
	.set_mode = ux3320_set_mode,
	.tx_enable = ux3320_tx_enable,
	.tx_rearm = ux3320_tx_rearm,
	.get_state = ux3320_get_state,
	.get_telemetry = ux3320_get_telemetry,
};

/*
 * One-file status for the rpcd plugin. Raw SFF-8472 internally calibrated
 * units are converted the same way as ->get_telemetry(). The values are
 * only meaningful if the chip's DDM calibration is loaded (stock loads it
 * at every boot; this build never does), see "ddm_note".
 */
static ssize_t status_show(struct device *dev, struct device_attribute *attr,
			   char *buf)
{
	struct ux3320 *priv = i2c_get_clientdata(to_i2c_client(dev));
	u8 ddm[16], st;
	int ret;

	ret = ux3320_read_ddm(priv, ddm);
	if (ret)
		return ret;
	st = ddm[UX3320_STATUS - 0x60];

	return sysfs_emit(buf,
		"driver=ux3320 " G1425MB_GPON_VERSION "\n"
		"build=" G1425MB_GPON_BUILD "\n"
		"chip_id=%s\n"
		"temperature_mc=%d\n"
		"voltage_uv=%u\n"
		"bias_ua=%u\n"
		"tx_power_nw=%u\n"
		"rx_power_nw=%u\n"
		"status=0x%02x\n"
		"data_not_ready=%u\n"
		"rx_los=%u\n"
		"tx_fault=%u\n"
		"soft_tx_disable=%u\n"
		"tx_disable_pin=%u\n"
		"tx_enabled=%u\n"
		"calibration_loaded=0\n"
		"bosa_read=%u\n"
		"bosa_params_ok=%u\n"
		"bosa_regtables_ok=%u\n"
		"rx_init_writes=%u\n",
		priv->chip_id,
		(s16)get_unaligned_be16(ddm) * 1000 / 256,
		get_unaligned_be16(ddm + 2) * 100,
		get_unaligned_be16(ddm + 4) * 2,
		get_unaligned_be16(ddm + 6) * 100,
		get_unaligned_be16(ddm + 8) * 100,
		st,
		!!(st & UX3320_DATA_NOT_READY),
		!!(st & UX3320_RX_LOS),
		!!(st & UX3320_TX_FAULT),
		!!(st & UX3320_SOFT_TX_DISABLE),
		!!(st & UX3320_TX_DISABLE),
		!(st & (UX3320_TX_DISABLE | UX3320_SOFT_TX_DISABLE)),
		priv->bosa_read, priv->bosa_params_ok, priv->bosa_regtables_ok,
		priv->rx_init_writes);
}
static DEVICE_ATTR_RO(status);

/* echo 1 > rx_ctrl: write 0x42 to 0x6e (stock runtime value, soft TX disable on) */
static ssize_t rx_ctrl_store(struct device *dev, struct device_attribute *attr,
			     const char *buf, size_t count)
{
	struct ux3320 *priv = i2c_get_clientdata(to_i2c_client(dev));
	bool on;
	int ret;

	ret = kstrtobool(buf, &on);
	if (ret)
		return ret;
	if (!on)
		return -EINVAL;
	mutex_lock(&priv->lock);
	ret = ux3320_write(priv, UX3320_STATUS, UX3320_RX_CTRL_STOCK);
	mutex_unlock(&priv->lock);
	if (ret)
		return ret;
	dev_info(dev, "A2 0x6e <- %#x (stock runtime value, soft TX disable kept)\n",
		 UX3320_RX_CTRL_STOCK);
	return count;
}
static DEVICE_ATTR_WO(rx_ctrl);

/* Laser-off check on the chip: soft TX disable on, bias and TX power 0. */
static int ux3320_laser_off_check(struct ux3320 *priv)
{
	u8 ddm[16];
	int ret = ux3320_read(priv, 0x60, ddm, sizeof(ddm));

	if (ret)
		return ret;
	if (!(ddm[UX3320_STATUS - 0x60] & UX3320_SOFT_TX_DISABLE) ||
	    get_unaligned_be16(ddm + 4) || get_unaligned_be16(ddm + 6))
		return -EPERM;
	return 0;
}

#define UX3320_RX_INIT_MAX	256

/*
 * echo "B RR VV" lines (hex: bank, register, value) > rx_init
 *
 * Receive-side volatile init, one batch per write. Every triple must pass
 * ux3320_rx_reg_ok() before anything is written. The registers are read
 * first; after every single write the laser-off check runs (soft TX disable
 * on, bias 0, TX power 0), and if it fails or an I2C error occurs every
 * register written so far is put back to the value read before. Values are
 * never logged.
 */
static ssize_t rx_init_store(struct device *dev, struct device_attribute *attr,
			     const char *buf, size_t count)
{
	struct ux3320 *priv = i2c_get_clientdata(to_i2c_client(dev));
	u8 (*t)[3], *old;
	const char *p = buf;
	int n = 0, i, done = 0, ret = 0, cur = -1;

	t = kcalloc(UX3320_RX_INIT_MAX, sizeof(*t), GFP_KERNEL);
	old = kzalloc(UX3320_RX_INIT_MAX, GFP_KERNEL);
	if (!t || !old) {
		ret = -ENOMEM;
		goto out_free;
	}
	while (*p) {
		unsigned int b, r, v;
		int used;

		if (sscanf(p, " %x %x %x%n", &b, &r, &v, &used) != 3)
			break;
		p += used;
		if (n == UX3320_RX_INIT_MAX || b > 0xff || r > 0xff || v > 0xff ||
		    !ux3320_rx_reg_ok(b, r)) {
			dev_warn(dev, "rx_init: entry %d refused (bank %u reg %#x)\n", n, b, r);
			ret = -EPERM;
			goto out_free;
		}
		t[n][0] = b; t[n][1] = r; t[n][2] = v;
		n++;
		while (*p == ' ' || *p == '\n' || *p == '\t')
			p++;
	}
	if (*p || !n) {
		ret = -EINVAL;
		goto out_free;
	}

	mutex_lock(&priv->lock);
	ret = ux3320_laser_off_check(priv);
	if (ret) {
		dev_warn(dev, "rx_init: laser-off check failed before writing (%d)\n", ret);
		goto out_unlock;
	}
	/* Snapshot. */
	for (i = 0; !ret && i < n; i++) {
		if (t[i][0] != cur) {
			ret = ux3320_write(priv, UX3320_PAGE_SELECT, t[i][0]);
			cur = t[i][0];
		}
		if (!ret)
			ret = ux3320_read(priv, t[i][1], &old[i], 1);
	}
	/* Write, checking the laser after every byte. */
	for (i = 0; !ret && i < n; i++) {
		if (t[i][0] != cur) {
			ret = ux3320_write(priv, UX3320_PAGE_SELECT, t[i][0]);
			cur = t[i][0];
			if (ret)
				break;
		}
		ret = ux3320_write(priv, t[i][1], t[i][2]);
		if (!ret)
			done = i + 1;
		/* DDM and 0x6e are in the lower page: no bank change needed. */
		if (!ret)
			ret = ux3320_laser_off_check(priv);
	}
	if (ret && done) {
		int r2 = 0;

		dev_crit(dev, "rx_init: stopped at entry %d (%d); restoring %d register(s)\n",
			 i, ret, done);
		for (i = done - 1; i >= 0; i--) {
			r2 = ux3320_write(priv, UX3320_PAGE_SELECT, t[i][0]);
			if (!r2)
				r2 = ux3320_write(priv, t[i][1], old[i]);
			if (r2)
				dev_crit(dev, "rx_init: restore of entry %d failed (%d)\n", i, r2);
		}
		done = 0;
	}
	ux3320_write(priv, UX3320_PAGE_SELECT, priv->bank_at_probe);
	if (!ret) {
		priv->rx_init_writes += done;
		dev_info(dev, "rx_init: %d receive-side register(s) written, laser-off check passed after each\n",
			 done);
	}
out_unlock:
	mutex_unlock(&priv->lock);
out_free:
	kfree(t);
	kfree(old);
	return ret ?: count;
}
static DEVICE_ATTR_WO(rx_init);

static struct attribute *ux3320_attrs[] = {
	&dev_attr_rx_ctrl.attr,
	&dev_attr_rx_init.attr,
	&dev_attr_status.attr,
	NULL,
};
ATTRIBUTE_GROUPS(ux3320);

/* debugfs "image": read-only register readback, 768 bytes, root only. */
static ssize_t ux3320_image_read(struct file *file, char __user *ubuf,
				 size_t count, loff_t *ppos)
{
	struct ux3320 *priv = file->private_data;
	ssize_t ret;
	u8 *img;
	int i, err;

	img = kzalloc(UX3320_IMAGE_SIZE, GFP_KERNEL);
	if (!img)
		return -ENOMEM;

	mutex_lock(&priv->lock);
	err = ux3320_read_lower(priv, img);
	for (i = 0; !err && i < ARRAY_SIZE(ux3320_image_banks); i++)
		err = ux3320_read_bank(priv, ux3320_image_banks[i],
				       img + UX3320_PAGE_SIZE * (i + 1),
				       UX3320_PAGE_SIZE);
	mutex_unlock(&priv->lock);

	ret = err ?: simple_read_from_buffer(ubuf, count, ppos, img,
					     UX3320_IMAGE_SIZE);
	kfree_sensitive(img);
	return ret;
}

static const struct file_operations ux3320_image_fops = {
	.owner = THIS_MODULE,
	.open = simple_open,
	.read = ux3320_image_read,
	.llseek = default_llseek,
};

static void ux3320_debugfs_remove(void *data)
{
	struct ux3320 *priv = data;

	debugfs_remove_recursive(priv->debugfs);
}

static void ux3320_bosa_probe(struct device *dev, struct ux3320 *priv)
{
	struct mtd_info *mtd;
	u8 *buf;
	size_t got = 0;
	int ret;

	if (!read_bosa)
		return;
	mtd = get_mtd_device_nm("bosa");
	if (IS_ERR(mtd)) {
		dev_warn(dev, "bosa: mtd not available (%ld), layout not checked\n",
			 PTR_ERR(mtd));
		return;
	}
	buf = kzalloc(G1425MB_BOSA_LEN, GFP_KERNEL);
	if (!buf) {
		put_mtd_device(mtd);
		return;
	}
	ret = mtd_read(mtd, 0, G1425MB_BOSA_LEN, &got, buf);
	put_mtd_device(mtd);
	if (mtd_is_bitflip(ret))
		ret = 0;
	if (ret || got != G1425MB_BOSA_LEN) {
		dev_warn(dev, "bosa: read failed (%d, %zu bytes), layout not checked\n",
			 ret, got);
		kfree_sensitive(buf);
		return;
	}
	priv->bosa_read = true;
	priv->bosa_params_ok = g1425mb_bosa_params_ok(buf);
	priv->bosa_regtables_ok = g1425mb_bosa_regtables_ok(buf);
	dev_info(dev, "bosa: 0x800 read, params %s, 0x400 regtables %s (no values, read-only)\n",
		 priv->bosa_params_ok ? "ok" : "invalid",
		 priv->bosa_regtables_ok ? "ok" : "invalid");
	kfree_sensitive(buf);
}

static int ux3320_probe(struct i2c_client *client)
{
	struct device *dev = &client->dev;
	struct ux3320 *priv;
	u8 id[UX3320_CHIP_ID_SIZE];
	int i, ret;

	if (!i2c_check_functionality(client->adapter, I2C_FUNC_I2C))
		return -EOPNOTSUPP;
	priv = devm_kzalloc(dev, sizeof(*priv), GFP_KERNEL);
	if (!priv)
		return -ENOMEM;
	priv->client = client;
	mutex_init(&priv->lock);
	priv->cur_bank = -1;
	i2c_set_clientdata(client, priv);

	/* Remember the bank the chip is in, and put it back after each read. */
	ret = ux3320_read(priv, UX3320_PAGE_SELECT, &priv->bank_at_probe, 1);
	if (ret)
		return dev_err_probe(dev, ret, "no answer at 0x%02x\n", client->addr);
	priv->cur_bank = priv->bank_at_probe;

	mutex_lock(&priv->lock);
	ret = ux3320_write(priv, UX3320_PAGE_SELECT, UX3320_ID_BANK);
	if (!ret)
		ret = ux3320_read(priv, UX3320_CHIP_ID, id, sizeof(id));
	if (ux3320_write(priv, UX3320_PAGE_SELECT, priv->bank_at_probe) && !ret)
		ret = -EIO;
	mutex_unlock(&priv->lock);
	if (ret)
		return dev_err_probe(dev, ret, "chip ID read failed\n");

	for (i = 0; i < UX3320_CHIP_ID_SIZE; i++)
		priv->chip_id[i] = (id[i] >= 0x20 && id[i] < 0x7f) ? id[i] : '.';
	/*
	 * Upstream refuses UX3320S because its calibration programming
	 * differs. This build programs nothing, and the G-1425-MB carries a
	 * UX3320S0 (stock bosa_ux3320.ko selects deviceSettingsFlash_3320s
	 * for exactly that ID; the A2 DDM/status bytes are common), so any
	 * UX3320 variant is accepted for read-only access. So is a unit whose
	 * ID bytes read all 0xFF (its stock driver never reads the ID; see
	 * ux3320-onu.c): the status then reports chip_id=blank.
	 */
	if (!memchr_inv(id, 0xff, sizeof(id))) {
		strscpy(priv->chip_id, "blank", sizeof(priv->chip_id));
		dev_warn(dev, "chip ID not programmed (all 0xff)\n");
	} else if (memcmp(id, "UX3320", 6)) {
		return dev_err_probe(dev, -ENODEV, "unexpected chip ID \"%s\"\n",
				     priv->chip_id);
	}

	priv->frontend = devm_optical_frontend_register(dev, &ux3320_desc,
							&ux3320_ops, priv);
	if (IS_ERR(priv->frontend))
		return PTR_ERR(priv->frontend);
	ret = devm_optical_frontend_hwmon_register(priv->frontend);
	if (ret)
		return ret;

	priv->debugfs = debugfs_create_dir(dev_name(dev), NULL);
	debugfs_create_file("image", 0400, priv->debugfs, priv, &ux3320_image_fops);
	ret = devm_add_action_or_reset(dev, ux3320_debugfs_remove, priv);
	if (ret)
		return ret;

	ux3320_bosa_probe(dev, priv);

	dev_info(dev, "%s, bank select %u at probe, " G1425MB_GPON_BUILD
		 " build: no laser calibration; writes: 0x7f, 0x6e=0x42, rx_init (RX registers only)\n",
		 priv->chip_id, priv->bank_at_probe);
	return 0;
}

static const struct of_device_id ux3320_of_match[] = {
	{ .compatible = "ux,ux3320b1" },
	{ }
};
MODULE_DEVICE_TABLE(of, ux3320_of_match);

static const struct i2c_device_id ux3320_i2c_ids[] = {
	{ "ux3320b1" },
	{ }
};
MODULE_DEVICE_TABLE(i2c, ux3320_i2c_ids);

static struct i2c_driver ux3320_driver = {
	.driver = {
		.name = "ux3320b1",
		.of_match_table = ux3320_of_match,
		.dev_groups = ux3320_groups,
	},
	.probe = ux3320_probe,
	.id_table = ux3320_i2c_ids,
};
module_i2c_driver(ux3320_driver);

MODULE_DESCRIPTION("Xiamen UX UX3320B1 optical frontend (G-1425-MB RX-only build)");
MODULE_VERSION(G1425MB_GPON_VERSION);
MODULE_LICENSE("GPL");
