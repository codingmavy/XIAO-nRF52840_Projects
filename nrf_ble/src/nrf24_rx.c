#include "nrf24_rx.h"
#include "nrf24l01.h"

#include <zephyr/drivers/gpio.h>
#include <zephyr/drivers/spi.h>
#include <zephyr/kernel.h>
#include <zephyr/sys/printk.h>

#define NRF24_RX_STACK_SIZE 1024
#define NRF24_RX_PRIORITY   6
#define NRF24_RX_CHANNEL    76U
#define NRF24_RX_PAYLOAD    32U
#define NRF24_SPI_OP        (SPI_WORD_SET(8) | SPI_TRANSFER_MSB)

#define NRF24_NODE DT_NODELABEL(nrf24_radio1)
#define NRF24_CE1  DT_ALIAS(nrf_ce1)
#define NRF24_IRQ1 DT_ALIAS(nrf_irq)

static struct nrf24_dev radio1 = {
	.spi = SPI_DT_SPEC_GET(NRF24_NODE, NRF24_SPI_OP),
	.ce = GPIO_DT_SPEC_GET(NRF24_CE1, gpios),
};

static const struct gpio_dt_spec radio1_irq = GPIO_DT_SPEC_GET(NRF24_IRQ1, gpios);
static struct gpio_callback radio1_irq_cb;

K_SEM_DEFINE(nrf24_rx_sem, 0, 1);

static void nrf24_irq_isr(const struct device *dev, struct gpio_callback *cb, uint32_t pins)
{
	ARG_UNUSED(dev);
	ARG_UNUSED(cb);
	ARG_UNUSED(pins);
	k_sem_give(&nrf24_rx_sem);
}

static void print_packet(uint8_t pipe, const uint8_t *buf, size_t len)
{
	char text[NRF24_MAX_PAYLOAD_SIZE + 1U];

	for (size_t i = 0; i < len; i++) {
		text[i] = (buf[i] >= 32U && buf[i] <= 126U) ? (char)buf[i] : '.';
	}
	text[len] = '\0';

	printk("RX (pipe %u): \"%s\"\n", pipe, text);
}

static int setup_irq(void)
{
	int err;

	if (!gpio_is_ready_dt(&radio1_irq)) {
		return -ENODEV;
	}

	err = gpio_pin_configure_dt(&radio1_irq, GPIO_INPUT);
	if (err != 0) {
		return err;
	}

	err = gpio_pin_interrupt_configure_dt(&radio1_irq, GPIO_INT_EDGE_FALLING);
	if (err != 0) {
		return err;
	}

	gpio_init_callback(&radio1_irq_cb, nrf24_irq_isr, BIT(radio1_irq.pin));
	return gpio_add_callback(radio1_irq.port, &radio1_irq_cb);
}

static void nrf24_rx_thread(void *p1, void *p2, void *p3)
{
	ARG_UNUSED(p1);
	ARG_UNUSED(p2);
	ARG_UNUSED(p3);

	const struct nrf24_rx_config cfg = {
		.channel = NRF24_RX_CHANNEL,
		.payload_size = NRF24_RX_PAYLOAD,
		.rx_addr_p0 = { 0xE7, 0xE7, 0xE7, 0xE7, 0xE7 },
	};
	uint8_t rx_buf[NRF24_MAX_PAYLOAD_SIZE];
	int err;

	err = setup_irq();
	if (err != 0) {
		printk("ERR,nrf24_irq_init,%d\n", err);
		return;
	}

	while (nrf24_self_test("radio1", &radio1) != 0) {
		k_msleep(2000);
	}

	while (nrf24_init_rx(&radio1, &cfg) != 0) {
		printk("ERR,nrf24_init_rx,retrying\n");
		k_msleep(2000);
	}

	printk("INFO,nrf24_rx_started,ch=%u,len=%u\n", cfg.channel, cfg.payload_size);

	uint32_t idle_ticks = 0U;

	while (1) {
		bool ready = false;

		/* Wake on IRQ, with a periodic poll fallback in case an edge was missed. */
		k_sem_take(&nrf24_rx_sem, K_MSEC(500));

		while (nrf24_rx_available(&radio1, &ready) == 0 && ready) {
			size_t len = 0U;
			uint8_t pipe = 0U;

			err = nrf24_read_packet(&radio1, rx_buf, &len, &pipe);
			if (err != 0) {
				printk("ERR,nrf24_read_packet,%d\n", err);
				break;
			}
			print_packet(pipe, rx_buf, len);
			idle_ticks = 0U;
		}

		if (++idle_ticks >= 4U) {
			uint8_t st = 0U;
			(void)nrf24_get_status(&radio1, &st);
			printk("RX: waiting (status=0x%02X)\n", st);
			idle_ticks = 0U;
		}
	}
}

K_THREAD_DEFINE(nrf24_rx_thread_id, NRF24_RX_STACK_SIZE, nrf24_rx_thread,
		NULL, NULL, NULL, NRF24_RX_PRIORITY, 0, 0);
