// SPDX-License-Identifier: GPL-2.0-only
/*
 * ZTE zx279128s GPIO controller
 *
 * Copyright (C) 2026 Navid Ghahremani <ghahramani.navid@gmail.com>
 *
 * 6.12 port: the 6.18 driver uses the gpio_generic_chip abstraction added
 * after 6.12. Implement the four register operations directly instead.
 */

#include <linux/bitops.h>
#include <linux/clk.h>
#include <linux/err.h>
#include <linux/gpio/driver.h>
#include <linux/io.h>
#include <linux/module.h>
#include <linux/platform_device.h>

/*
 * Each bank has 16 lines, one bit per line in each register. The registers
 * at 0x04-0x10 and 0x28-0x34 control the interrupts, which are not supported
 * yet.
 */
#define ZX279128S_GPIO_DIR	0x00	/* 1: output */
#define ZX279128S_GPIO_DATA	0x14	/* line level */
#define ZX279128S_GPIO_SET	0x18	/* write 1: drive high */
#define ZX279128S_GPIO_CLEAR	0x1c	/* write 1: drive low */

struct zx279128s_gpio {
	struct gpio_chip gc;
	void __iomem *base;
};

static int zx279128s_gpio_get(struct gpio_chip *gc, unsigned int offset)
{
	struct zx279128s_gpio *bank = gpiochip_get_data(gc);

	return (readl(bank->base + ZX279128S_GPIO_DATA) >> offset) & 1;
}

static void zx279128s_gpio_set(struct gpio_chip *gc, unsigned int offset,
			       int value)
{
	struct zx279128s_gpio *bank = gpiochip_get_data(gc);

	if (value)
		writel(BIT(offset), bank->base + ZX279128S_GPIO_SET);
	else
		writel(BIT(offset), bank->base + ZX279128S_GPIO_CLEAR);
}

static int zx279128s_gpio_get_direction(struct gpio_chip *gc,
					unsigned int offset)
{
	struct zx279128s_gpio *bank = gpiochip_get_data(gc);
	u32 dir = readl(bank->base + ZX279128S_GPIO_DIR);

	return (dir & BIT(offset)) ? GPIO_LINE_DIRECTION_OUT :
				     GPIO_LINE_DIRECTION_IN;
}

static int zx279128s_gpio_direction_input(struct gpio_chip *gc,
					  unsigned int offset)
{
	struct zx279128s_gpio *bank = gpiochip_get_data(gc);
	u32 dir = readl(bank->base + ZX279128S_GPIO_DIR);

	writel(dir & ~BIT(offset), bank->base + ZX279128S_GPIO_DIR);
	return 0;
}

static int zx279128s_gpio_direction_output(struct gpio_chip *gc,
					   unsigned int offset, int value)
{
	struct zx279128s_gpio *bank = gpiochip_get_data(gc);
	u32 dir = readl(bank->base + ZX279128S_GPIO_DIR);

	zx279128s_gpio_set(gc, offset, value);
	writel(dir | BIT(offset), bank->base + ZX279128S_GPIO_DIR);
	return 0;
}

static int zx279128s_gpio_probe(struct platform_device *pdev)
{
	struct device *dev = &pdev->dev;
	struct zx279128s_gpio *bank;
	struct clk *clk;
	int ret;

	bank = devm_kzalloc(dev, sizeof(*bank), GFP_KERNEL);
	if (!bank)
		return -ENOMEM;

	bank->base = devm_platform_ioremap_resource(pdev, 0);
	if (IS_ERR(bank->base))
		return PTR_ERR(bank->base);

	clk = devm_clk_get_enabled(dev, NULL);
	if (IS_ERR(clk))
		return dev_err_probe(dev, PTR_ERR(clk), "failed to get the clock\n");

	bank->gc.base = -1;
	bank->gc.ngpio = 16;
	bank->gc.parent = dev;
	bank->gc.owner = THIS_MODULE;
	bank->gc.label = dev_name(dev);
	bank->gc.get = zx279128s_gpio_get;
	bank->gc.set = zx279128s_gpio_set;
	bank->gc.get_direction = zx279128s_gpio_get_direction;
	bank->gc.direction_input = zx279128s_gpio_direction_input;
	bank->gc.direction_output = zx279128s_gpio_direction_output;

	ret = devm_gpiochip_add_data(dev, &bank->gc, bank);
	if (ret)
		return dev_err_probe(dev, ret, "failed to add the GPIO chip\n");

	return 0;
}

static const struct of_device_id zx279128s_gpio_of_match[] = {
	{ .compatible = "zte,zx279128s-gpio" },
	{ }
};
MODULE_DEVICE_TABLE(of, zx279128s_gpio_of_match);

static struct platform_driver zx279128s_gpio_driver = {
	.probe = zx279128s_gpio_probe,
	.driver = {
		.name = "zx279128s-gpio",
		.of_match_table = zx279128s_gpio_of_match,
	},
};
module_platform_driver(zx279128s_gpio_driver);

MODULE_AUTHOR("Navid Ghahremani <ghahramani.navid@gmail.com>");
MODULE_DESCRIPTION("ZTE zx279128s GPIO controller driver");
MODULE_LICENSE("GPL");
