#ifndef NRF24L01_H
#define NRF24L01_H

#include <zephyr/drivers/gpio.h>
#include <zephyr/drivers/spi.h>
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#define NRF24_MAX_PAYLOAD_SIZE 32U
#define NRF24_ADDR_WIDTH       5U

struct k_sem;

struct nrf24_dev {
	struct spi_dt_spec spi;
	struct gpio_dt_spec ce;
	uint8_t payload_size;
};

struct nrf24_rx_config {
	uint8_t channel;
	uint8_t payload_size;
	uint8_t rx_addr_p0[NRF24_ADDR_WIDTH];
};

struct nrf24_tx_config {
	uint8_t channel;
	uint8_t payload_size;
	uint8_t tx_addr[NRF24_ADDR_WIDTH];
};

/**
 * @brief Initialize the nRF24L01 radio in PRX (receive) mode.
 *
 * @param dev Pointer to the nRF24L01 device descriptor.
 * @param cfg Pointer to the RX configuration.
 * @return 0 on success, negative errno on failure.
 */
int nrf24_init_rx(struct nrf24_dev *dev, const struct nrf24_rx_config *cfg);

/**
 * @brief Initialize the nRF24L01 radio in PTX (transmit) mode.
 *
 * @param dev Pointer to the nRF24L01 device descriptor.
 * @param cfg Pointer to the TX configuration.
 * @return 0 on success, negative errno on failure.
 */
int nrf24_init_tx(struct nrf24_dev *dev, const struct nrf24_tx_config *cfg);

/**
 * @brief Transmit one fixed-size packet and wait for TX_DS or MAX_RT.
 *
 * @param dev Pointer to the nRF24L01 device descriptor.
 * @param buf Payload buffer of dev->payload_size bytes.
 * @param irq_sem Optional semaphore signaled by the TX radio's IRQ ISR (may be NULL).
 * @return 0 on ACK/TX_DS, -ETIMEDOUT on MAX_RT or timeout, or negative errno on SPI error.
 */
int nrf24_send_packet(const struct nrf24_dev *dev, const uint8_t *buf, struct k_sem *irq_sem);

/**
 * @brief Read STATUS register via NOP command.
 *
 * @param dev Pointer to the nRF24L01 device descriptor.
 * @param status Output pointer for STATUS byte.
 * @return 0 on success, negative errno on SPI failure.
 */
int nrf24_get_status(const struct nrf24_dev *dev, uint8_t *status);

/**
 * @brief Check if at least one packet is available in the RX FIFO.
 *
 * @param dev Pointer to the nRF24L01 device descriptor.
 * @param ready Output pointer set to true if RX FIFO is non-empty.
 * @return 0 on success, negative errno on SPI failure.
 */
int nrf24_rx_available(const struct nrf24_dev *dev, bool *ready);

/**
 * @brief Read one packet from the RX FIFO and clear RX_DR.
 *
 * @param dev Pointer to the nRF24L01 device descriptor.
 * @param buf Buffer of at least dev->payload_size bytes.
 * @param len Output pointer for payload length read.
 * @param pipe Optional output pointer for the RX pipe number (0..5).
 * @return 0 on success, negative errno on failure.
 */
int nrf24_read_packet(const struct nrf24_dev *dev, uint8_t *buf, size_t *len, uint8_t *pipe);

/**
 * @brief Run an SPI register read/write self-test and print diagnostics.
 *
 * @param name Human-readable radio name (e.g. "radio1").
 * @param dev Pointer to the nRF24L01 device descriptor.
 * @return 0 if both write/readback checks pass, negative errno otherwise.
 */
int nrf24_self_test(const char *name, const struct nrf24_dev *dev);

#endif /* NRF24L01_H */
