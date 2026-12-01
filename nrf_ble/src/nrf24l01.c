#include "nrf24l01.h"

#include <errno.h>
#include <string.h>
#include <zephyr/kernel.h>
#include <zephyr/sys/printk.h>

/* nRF24L01 SPI commands */
#define NRF24_CMD_R_REGISTER(reg) (0x00U | ((reg) & 0x1FU))
#define NRF24_CMD_W_REGISTER(reg) (0x20U | ((reg) & 0x1FU))
#define NRF24_CMD_R_RX_PAYLOAD    0x61U
#define NRF24_CMD_W_TX_PAYLOAD    0xA0U
#define NRF24_CMD_FLUSH_TX        0xE1U
#define NRF24_CMD_FLUSH_RX        0xE2U
#define NRF24_CMD_NOP             0xFFU

/* nRF24L01 registers */
#define NRF24_REG_CONFIG      0x00U
#define NRF24_REG_EN_AA       0x01U
#define NRF24_REG_EN_RXADDR   0x02U
#define NRF24_REG_SETUP_AW    0x03U
#define NRF24_REG_SETUP_RETR  0x04U
#define NRF24_REG_RF_CH       0x05U
#define NRF24_REG_RF_SETUP    0x06U
#define NRF24_REG_STATUS      0x07U
#define NRF24_REG_RX_ADDR_P0  0x0AU
#define NRF24_REG_TX_ADDR     0x10U
#define NRF24_REG_RX_PW_P0    0x11U
#define NRF24_REG_FIFO_STATUS 0x17U

/* CONFIG bits */
#define NRF24_CONFIG_MASK_RX_DR  BIT(6)
#define NRF24_CONFIG_MASK_TX_DS  BIT(5)
#define NRF24_CONFIG_MASK_MAX_RT BIT(4)
#define NRF24_CONFIG_EN_CRC      BIT(3)
#define NRF24_CONFIG_CRCO        BIT(2)
#define NRF24_CONFIG_PWR_UP      BIT(1)
#define NRF24_CONFIG_PRIM_RX     BIT(0)

/* STATUS bits */
#define NRF24_STATUS_RX_DR       BIT(6)
#define NRF24_STATUS_TX_DS       BIT(5)
#define NRF24_STATUS_MAX_RT      BIT(4)
#define NRF24_STATUS_IRQ_MASK    (NRF24_STATUS_RX_DR | NRF24_STATUS_TX_DS | NRF24_STATUS_MAX_RT)
#define NRF24_STATUS_RX_P_NO(st) (((st) >> 1) & 0x07U)

/* FIFO_STATUS bits */
#define NRF24_FIFO_RX_EMPTY BIT(0)

static int nrf24_spi_cmd(const struct nrf24_dev *dev, uint8_t cmd,
			 const uint8_t *tx_data, uint8_t *rx_data, size_t len,
			 uint8_t *status_out)
{
	uint8_t status = 0U;
	struct spi_buf tx_bufs[2] = {
		{ .buf = &cmd, .len = 1U },
		{ .buf = (void *)tx_data, .len = len },
	};
	struct spi_buf rx_bufs[2] = {
		{ .buf = &status, .len = 1U },
		{ .buf = rx_data, .len = len },
	};
	struct spi_buf_set tx_set = {
		.buffers = tx_bufs,
		.count = (len > 0U) ? 2U : 1U,
	};
	struct spi_buf_set rx_set = {
		.buffers = rx_bufs,
		.count = (len > 0U) ? 2U : 1U,
	};

	int err = spi_transceive_dt(&dev->spi, &tx_set, &rx_set);

	if ((err == 0) && (status_out != NULL)) {
		*status_out = status;
	}
	return err;
}

static int nrf24_read_reg(const struct nrf24_dev *dev, uint8_t reg, uint8_t *val)
{
	return nrf24_spi_cmd(dev, NRF24_CMD_R_REGISTER(reg), NULL, val, 1U, NULL);
}

static int nrf24_write_reg(const struct nrf24_dev *dev, uint8_t reg, uint8_t val)
{
	return nrf24_spi_cmd(dev, NRF24_CMD_W_REGISTER(reg), &val, NULL, 1U, NULL);
}

static int nrf24_write_reg_buf(const struct nrf24_dev *dev, uint8_t reg,
			       const uint8_t *buf, size_t len)
{
	return nrf24_spi_cmd(dev, NRF24_CMD_W_REGISTER(reg), buf, NULL, len, NULL);
}

int nrf24_get_status(const struct nrf24_dev *dev, uint8_t *status)
{
	if ((dev == NULL) || (status == NULL)) {
		return -EINVAL;
	}
	return nrf24_spi_cmd(dev, NRF24_CMD_NOP, NULL, NULL, 0U, status);
}

int nrf24_rx_available(const struct nrf24_dev *dev, bool *ready)
{
	uint8_t fifo_status = 0U;
	int err;

	if ((dev == NULL) || (ready == NULL)) {
		return -EINVAL;
	}

	err = nrf24_read_reg(dev, NRF24_REG_FIFO_STATUS, &fifo_status);
	if (err != 0) {
		return err;
	}

	*ready = ((fifo_status & NRF24_FIFO_RX_EMPTY) == 0U);
	return 0;
}

int nrf24_read_packet(const struct nrf24_dev *dev, uint8_t *buf, size_t *len, uint8_t *pipe)
{
	uint8_t status = 0U;
	int err;

	if ((dev == NULL) || (buf == NULL) || (len == NULL)) {
		return -EINVAL;
	}
	if ((dev->payload_size == 0U) || (dev->payload_size > NRF24_MAX_PAYLOAD_SIZE)) {
		return -EINVAL;
	}

	err = nrf24_spi_cmd(dev, NRF24_CMD_R_RX_PAYLOAD, NULL, buf, dev->payload_size, &status);
	if (err != 0) {
		return err;
	}

	*len = dev->payload_size;
	if (pipe != NULL) {
		*pipe = NRF24_STATUS_RX_P_NO(status);
	}

	return nrf24_write_reg(dev, NRF24_REG_STATUS, NRF24_STATUS_RX_DR);
}

static int nrf24_common_init(struct nrf24_dev *dev, uint8_t channel, uint8_t payload_size,
			     const uint8_t *addr_p0)
{
	uint8_t rf_ch_readback = 0U;
	int err;

	if ((dev == NULL) || (addr_p0 == NULL)) {
		return -EINVAL;
	}
	if ((payload_size == 0U) || (payload_size > NRF24_MAX_PAYLOAD_SIZE)) {
		return -EINVAL;
	}
	if (channel > 125U) {
		return -EINVAL;
	}
	if (!spi_is_ready_dt(&dev->spi) || !gpio_is_ready_dt(&dev->ce)) {
		return -ENODEV;
	}

	dev->payload_size = payload_size;

	err = gpio_pin_configure_dt(&dev->ce, GPIO_OUTPUT_INACTIVE);
	if (err != 0) {
		return err;
	}

	/* Allow nRF24L01 power-on reset to settle before SPI traffic. */
	k_msleep(100);

	/* Verify SPI link by writing and reading back RF_CH. */
	err = nrf24_write_reg(dev, NRF24_REG_RF_CH, channel);
	if (err != 0) {
		return err;
	}
	err = nrf24_read_reg(dev, NRF24_REG_RF_CH, &rf_ch_readback);
	if (err != 0) {
		return err;
	}
	if (rf_ch_readback != channel) {
		return -EIO;
	}

	/* Configure 5-byte address, 1 Mbps @ -18 dBm, no auto-ack (simple TX->RX), 32-byte payload. */
	err = nrf24_write_reg(dev, NRF24_REG_EN_AA, 0x00U);
	if (err != 0) {
		return err;
	}
	err = nrf24_write_reg(dev, NRF24_REG_EN_RXADDR, 0x01U);
	if (err != 0) {
		return err;
	}
	err = nrf24_write_reg(dev, NRF24_REG_SETUP_AW, 0x03U);
	if (err != 0) {
		return err;
	}
	err = nrf24_write_reg(dev, NRF24_REG_SETUP_RETR, 0x00U);
	if (err != 0) {
		return err;
	}
	err = nrf24_write_reg(dev, NRF24_REG_RF_SETUP, 0x00U);
	if (err != 0) {
		return err;
	}
	err = nrf24_write_reg_buf(dev, NRF24_REG_RX_ADDR_P0, addr_p0, NRF24_ADDR_WIDTH);
	if (err != 0) {
		return err;
	}
	err = nrf24_write_reg(dev, NRF24_REG_RX_PW_P0, payload_size);
	if (err != 0) {
		return err;
	}

	/* Clear pending IRQ flags and flush FIFOs. */
	err = nrf24_write_reg(dev, NRF24_REG_STATUS, NRF24_STATUS_IRQ_MASK);
	if (err != 0) {
		return err;
	}
	err = nrf24_spi_cmd(dev, NRF24_CMD_FLUSH_RX, NULL, NULL, 0U, NULL);
	if (err != 0) {
		return err;
	}
	return nrf24_spi_cmd(dev, NRF24_CMD_FLUSH_TX, NULL, NULL, 0U, NULL);
}

int nrf24_init_rx(struct nrf24_dev *dev, const struct nrf24_rx_config *cfg)
{
	uint8_t config_val;
	int err;

	if (cfg == NULL) {
		return -EINVAL;
	}

	err = nrf24_common_init(dev, cfg->channel, cfg->payload_size, cfg->rx_addr_p0);
	if (err != 0) {
		return err;
	}

	/* Power up in PRX mode with 2-byte CRC, exposing only RX_DR on IRQ. */
	config_val = NRF24_CONFIG_MASK_TX_DS | NRF24_CONFIG_MASK_MAX_RT |
		     NRF24_CONFIG_EN_CRC | NRF24_CONFIG_CRCO |
		     NRF24_CONFIG_PWR_UP | NRF24_CONFIG_PRIM_RX;
	err = nrf24_write_reg(dev, NRF24_REG_CONFIG, config_val);
	if (err != 0) {
		return err;
	}

	/* Tpd2stby is 1.5 ms max; wait 2 ms before asserting CE. */
	k_msleep(2);

	return gpio_pin_set_dt(&dev->ce, 1);
}

int nrf24_init_tx(struct nrf24_dev *dev, const struct nrf24_tx_config *cfg)
{
	uint8_t config_val;
	int err;

	if (cfg == NULL) {
		return -EINVAL;
	}

	err = nrf24_common_init(dev, cfg->channel, cfg->payload_size, cfg->tx_addr);
	if (err != 0) {
		return err;
	}

	err = nrf24_write_reg_buf(dev, NRF24_REG_TX_ADDR, cfg->tx_addr, NRF24_ADDR_WIDTH);
	if (err != 0) {
		return err;
	}

	/* Power up in PTX mode with 2-byte CRC, exposing TX_DS and MAX_RT on IRQ. */
	config_val = NRF24_CONFIG_MASK_RX_DR | NRF24_CONFIG_EN_CRC |
		     NRF24_CONFIG_CRCO | NRF24_CONFIG_PWR_UP;
	err = nrf24_write_reg(dev, NRF24_REG_CONFIG, config_val);
	if (err != 0) {
		return err;
	}

	k_msleep(2);
	return 0;
}

int nrf24_send_packet(const struct nrf24_dev *dev, const uint8_t *buf, struct k_sem *irq_sem)
{
	uint8_t status = 0U;
	int err;

	if ((dev == NULL) || (buf == NULL)) {
		return -EINVAL;
	}
	if ((dev->payload_size == 0U) || (dev->payload_size > NRF24_MAX_PAYLOAD_SIZE)) {
		return -EINVAL;
	}

	if (irq_sem != NULL) {
		k_sem_reset(irq_sem);
	}

	err = nrf24_write_reg(dev, NRF24_REG_STATUS, NRF24_STATUS_TX_DS | NRF24_STATUS_MAX_RT);
	if (err != 0) {
		return err;
	}

	err = nrf24_spi_cmd(dev, NRF24_CMD_W_TX_PAYLOAD, buf, NULL, dev->payload_size, NULL);
	if (err != 0) {
		return err;
	}

	/* Pulse CE high for >10 us to start transmission. */
	err = gpio_pin_set_dt(&dev->ce, 1);
	if (err != 0) {
		return err;
	}
	k_busy_wait(15);
	err = gpio_pin_set_dt(&dev->ce, 0);
	if (err != 0) {
		return err;
	}

	if (irq_sem != NULL) {
		(void)k_sem_take(irq_sem, K_MSEC(50));
	} else {
		k_msleep(10);
	}

	err = nrf24_get_status(dev, &status);
	if (err != 0) {
		return err;
	}

	if ((status & NRF24_STATUS_TX_DS) != 0U) {
		return nrf24_write_reg(dev, NRF24_REG_STATUS, NRF24_STATUS_TX_DS);
	}

	if ((status & NRF24_STATUS_MAX_RT) != 0U) {
		(void)nrf24_spi_cmd(dev, NRF24_CMD_FLUSH_TX, NULL, NULL, 0U, NULL);
		(void)nrf24_write_reg(dev, NRF24_REG_STATUS, NRF24_STATUS_MAX_RT);
		return -ETIMEDOUT;
	}

	(void)nrf24_spi_cmd(dev, NRF24_CMD_FLUSH_TX, NULL, NULL, 0U, NULL);
	return -ETIMEDOUT;
}

int nrf24_self_test(const char *name, const struct nrf24_dev *dev)
{
	uint8_t status = 0U;
	uint8_t cfg = 0U;
	uint8_t rb1 = 0U;
	uint8_t rb2 = 0U;
	int err;

	if ((name == NULL) || (dev == NULL)) {
		return -EINVAL;
	}
	if (!spi_is_ready_dt(&dev->spi) || !gpio_is_ready_dt(&dev->ce)) {
		printk("TEST,%s,FAIL,spi_or_ce_not_ready\n", name);
		return -ENODEV;
	}

	k_msleep(100);

	err = nrf24_get_status(dev, &status);
	err |= nrf24_read_reg(dev, NRF24_REG_CONFIG, &cfg);
	err |= nrf24_write_reg(dev, NRF24_REG_RF_CH, 0x4CU);
	err |= nrf24_read_reg(dev, NRF24_REG_RF_CH, &rb1);
	err |= nrf24_write_reg(dev, NRF24_REG_RF_CH, 0x2AU);
	err |= nrf24_read_reg(dev, NRF24_REG_RF_CH, &rb2);
	if (err != 0) {
		printk("TEST,%s,FAIL,spi_err=%d\n", name, err);
		return -EIO;
	}

	if ((rb1 != 0x4CU) || (rb2 != 0x2AU)) {
		printk("TEST,%s,FAIL,status=0x%02X,cfg=0x%02X,rb1=0x%02X,rb2=0x%02X\n",
		       name, status, cfg, rb1, rb2);
		return -EIO;
	}

	printk("TEST,%s,PASS,status=0x%02X,cfg=0x%02X\n", name, status, cfg);
	return 0;
}
