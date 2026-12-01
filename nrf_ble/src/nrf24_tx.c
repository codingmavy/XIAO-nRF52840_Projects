#include "nrf24l01.h"

#include <stdio.h>
#include <string.h>
#include <zephyr/drivers/gpio.h>
#include <zephyr/drivers/spi.h>
#include <zephyr/kernel.h>
#include <zephyr/sys/printk.h>

#define NRF24_TX_STACK_SIZE  1024
#define NRF24_TX_PRIORITY    7
#define NRF24_TX_CHANNEL     76U
#define NRF24_TX_PAYLOAD     32U
#define NRF24_TX_INTERVAL_MS 2000
#define NRF24_SPI_OP         (SPI_WORD_SET(8) | SPI_TRANSFER_MSB)

#define NRF24_NODE2 DT_NODELABEL(nrf24_radio2)
#define NRF24_CE2   DT_ALIAS(nrf_ce2)
#define NRF24_IRQ2  DT_ALIAS(nrf_irq2)

static struct nrf24_dev radio2 = {
	.spi = SPI_DT_SPEC_GET(NRF24_NODE2, NRF24_SPI_OP),
	.ce = GPIO_DT_SPEC_GET(NRF24_CE2, gpios),
};

static const struct gpio_dt_spec radio2_irq = GPIO_DT_SPEC_GET(NRF24_IRQ2, gpios);
static struct gpio_callback radio2_irq_cb;

K_SEM_DEFINE(nrf24_tx_sem, 0, 1);

static void nrf24_tx_irq_isr(const struct device *dev, struct gpio_callback *cb, uint32_t pins)
{
	ARG_UNUSED(dev);
	ARG_UNUSED(cb);
	ARG_UNUSED(pins);
	k_sem_give(&nrf24_tx_sem);
}

static int setup_tx_irq(void)
{
	int err;

	if (!gpio_is_ready_dt(&radio2_irq)) {
		return -ENODEV;
	}

	err = gpio_pin_configure_dt(&radio2_irq, GPIO_INPUT);
	if (err != 0) {
		return err;
	}

	err = gpio_pin_interrupt_configure_dt(&radio2_irq, GPIO_INT_EDGE_FALLING);
	if (err != 0) {
		return err;
	}

	gpio_init_callback(&radio2_irq_cb, nrf24_tx_irq_isr, BIT(radio2_irq.pin));
	return gpio_add_callback(radio2_irq.port, &radio2_irq_cb);
}

static void nrf24_tx_thread(void *p1, void *p2, void *p3)
{
	ARG_UNUSED(p1);
	ARG_UNUSED(p2);
	ARG_UNUSED(p3);

	const struct nrf24_tx_config cfg = {
		.channel = NRF24_TX_CHANNEL,
		.payload_size = NRF24_TX_PAYLOAD,
		.tx_addr = { 0xE7, 0xE7, 0xE7, 0xE7, 0xE7 },
	};
	uint8_t tx_buf[NRF24_TX_PAYLOAD];
	uint32_t seq = 0U;
	int err;

	/* Stagger startup slightly so Radio 1 RX is ready before the first packet. */
	k_msleep(250);

	err = setup_tx_irq();
	if (err != 0) {
		printk("ERR,nrf24_tx_irq_init,%d\n", err);
		return;
	}

	while (nrf24_self_test("radio2", &radio2) != 0) {
		k_msleep(2000);
	}

	err = nrf24_init_tx(&radio2, &cfg);
	if (err != 0) {
		printk("ERR,nrf24_init_tx,%d\n", err);
		return;
	}

	printk("INFO,nrf24_tx_started,ch=%u,len=%u\n", cfg.channel, cfg.payload_size);

	while (1) {
		memset(tx_buf, 0, sizeof(tx_buf));
		snprintk((char *)tx_buf, sizeof(tx_buf), "hello");

		err = nrf24_send_packet(&radio2, tx_buf, &nrf24_tx_sem);
		if (err == 0) {
			printk("TX: sent \"hello\" (#%lu)\n", (unsigned long)seq);
		} else {
			printk("ERR,nrf24_tx_send,#%lu,%d\n", (unsigned long)seq, err);
		}

		seq++;
		k_msleep(NRF24_TX_INTERVAL_MS);
	}
}

K_THREAD_DEFINE(nrf24_tx_thread_id, NRF24_TX_STACK_SIZE, nrf24_tx_thread,
		NULL, NULL, NULL, NRF24_TX_PRIORITY, 0, 0);
