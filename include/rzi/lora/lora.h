/* SPDX-FileCopyrightText: Copyright (c) 2026 RAKwireless */
/* SPDX-License-Identifier: Apache-2.0 */
/**
 * @file
 * @brief RZI raw LoRa and FSK service API.
 */
#ifndef RZI_LORA_LORA_H
#define RZI_LORA_LORA_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <zephyr/toolchain.h>

#include <rzi/err.h>

#ifdef __cplusplus
extern "C" {
#endif

/** @defgroup rzi_lora RZI raw LoRa / FSK
 *  @brief Thread-safe C API for P2P LoRa and FSK.
 *  @since 0.1.0
 *  @version 0.1.0
 *  @{
 */

/** Maximum storage reserved for a P2P payload. */
#define RZI_LORA_MAX_PAYLOAD 255

/** Physical modulation selected by rzi_lora_set_modulation(). */
enum rzi_lora_modulation {
	/** LoRa chirp modulation. */
	RZI_LORA_MOD_LORA = 0,
	/** FSK modulation. */
	RZI_LORA_MOD_FSK,
};

/** Radio configuration used by P2P send, receive, and radio tests. */
struct rzi_lora_config {
	/** Carrier frequency in hertz. */
	uint32_t frequency_hz;
	/** LoRa spreading factor, 5 through 12. */
	uint8_t spreading_factor;
	/** LoRa bandwidth index 0 through 9, or FSK bandwidth in hertz. */
	uint32_t bandwidth;
	/** LoRa coding-rate index 0 through 3. */
	uint8_t coding_rate;
	/** Preamble length in symbols. */
	uint16_t preamble_length;
	/** Transmit power in dBm, 5 through 22. */
	int8_t tx_power_dbm;
	/** LoRa sync word. */
	uint16_t sync_word;
	/** Invert IQ when true. */
	bool iq_inverted;
	/** XOR the payload with key and iv when true. */
	bool encrypt;
	/** Payload key used when encrypt is true. */
	uint8_t key[16];
	/** Payload IV used when encrypt is true. */
	uint8_t iv[16];
	/** Request channel activity detection before TX when true. */
	bool cad;
	/** Use a fixed payload length when true. */
	bool fixed_length;
	/** FSK bitrate in bits per second. */
	uint32_t fsk_bitrate;
	/** FSK frequency deviation in hertz. */
	uint32_t fsk_deviation;
	/** Symbol timeout for LoRa receive. */
	uint8_t symbol_timeout;
};

/** Asynchronous P2P results. The table is copied by register_callbacks(). */
struct rzi_lora_callbacks {
	/**
	 * @brief Called after an accepted P2P uplink finishes.
	 *
	 * @param error Zero on success, otherwise a negative RZI_ERR_* value.
	 * @param user_data Pointer from this table.
	 */
	void (*tx_done)(int error, void *user_data);
	/**
	 * @brief Called with one received P2P payload.
	 *
	 * The payload pointer is valid only for the duration of the callback.
	 *
	 * @param data Decrypted payload bytes.
	 * @param size Number of bytes in data.
	 * @param rssi_dbm RSSI in dBm.
	 * @param snr_db SNR in whole dB.
	 * @param user_data Pointer from this table.
	 */
	void (*rx_done)(const uint8_t *data, size_t size, int16_t rssi_dbm, int8_t snr_db,
			void *user_data);
	/** Opaque pointer passed to every callback. */
	void *user_data;
};

/**
 * @brief Register P2P callbacks.
 *
 * The table is copied before this function returns. A NULL function pointer
 * disables that notification. A delivery already in progress retains its
 * previous callback and user_data until the callback returns.
 *
 * Callbacks run automatically on the radio dispatcher thread, shared with
 * LoRaWAN when enabled. Keep them short. They may call the radio API, but
 * must not wait for another radio callback. Set up callback state before
 * submitting a request, as a completion can race the submitting thread.
 *
 * @param callbacks Callback table.
 *
 * @retval 0 Table copied.
 * @retval -RZI_ERR_INVALID callbacks is NULL.
 * @retval -RZI_ERR_ISR Called from an ISR.
 *
 * @note Thread context only.
 */
__must_check int rzi_lora_register_callbacks(const struct rzi_lora_callbacks *callbacks);

/**
 * @brief Select the modulation for subsequent P2P operations.
 *
 * rzi_init() prepares LoRa by default. Selecting the current modulation
 * leaves any receive window intact. A change ends the previous receive.
 *
 * @param modulation LoRa or FSK.
 * @retval 0 Selected successfully.
 * @retval -RZI_ERR_INVALID Unknown modulation.
 * @retval -RZI_ERR_NOT_READY Initialization has not completed.
 * @retval -RZI_ERR_BUSY A test, TX, pending result or RX cancellation prevents a change.
 * @retval -RZI_ERR_ISR Called from an ISR.
 * @return Other negative RZI errors on radio failure.
 * @note Thread context only. Retry after the conflicting operation completes.
 */
__must_check int rzi_lora_set_modulation(enum rzi_lora_modulation modulation);

/**
 * @brief Copy the current P2P configuration.
 *
 * @param config Destination filled before this function returns.
 *
 * @retval 0 Configuration copied.
 * @retval -RZI_ERR_INVALID config is NULL.
 * @retval -RZI_ERR_ISR Called from an ISR.
 *
 * @note Thread context only.
 */
__must_check int rzi_lora_get_config(struct rzi_lora_config *config);

/**
 * @brief Replace the current P2P configuration.
 *
 * The configuration is copied before this function returns. When the service
 * is active, the backend is asked to apply it immediately.
 *
 * @param config Configuration to store.
 *
 * @retval 0 Configuration stored.
 * @retval -RZI_ERR_BUSY A radio test is using the current configuration.
 * @retval -RZI_ERR_INVALID config is NULL or a field is out of range.
 * @retval -RZI_ERR_NOT_SUPPORTED The backend rejected the configuration.
 * @retval -RZI_ERR_ISR Called from an ISR.
 *
 * @note Thread context only.
 */
__must_check int rzi_lora_set_config(const struct rzi_lora_config *config);

/**
 * @brief Send one P2P payload.
 *
 * A return value of zero means the request was accepted. Completion is
 * reported through tx_done(). The payload is copied before this function
 * returns.
 *
 * @param data Payload bytes.
 * @param size Number of bytes in data, 1 through RZI_LORA_MAX_PAYLOAD.
 *
 * @retval 0 Request accepted.
 * @retval -RZI_ERR_INVALID data is NULL or size is zero.
 * @retval -RZI_ERR_TOO_LARGE size exceeds RZI_LORA_MAX_PAYLOAD.
 * @retval -RZI_ERR_NOT_SUPPORTED The backend cannot send.
 * @retval -RZI_ERR_BUSY The radio is busy.
 * @retval -RZI_ERR_NOT_READY Call rzi_init() first.
 * @retval -RZI_ERR_NO_DEVICE The radio device is missing.
 * @retval -RZI_ERR_IO The radio operation failed.
 * @retval -RZI_ERR_ISR Called from an ISR.
 *
 * @note Thread context only.
 */
__must_check int rzi_lora_send(const uint8_t *data, size_t size);

/**
 * @brief Enter or leave P2P receive.
 *
 * @param timeout_ms 0 stops receive, 65535 receives continuously, other
 *        values receive until that timeout.
 *
 * @retval 0 Request accepted.
 * @retval -RZI_ERR_NOT_SUPPORTED The backend cannot receive.
 * @retval -RZI_ERR_BUSY The radio is busy.
 * @retval -RZI_ERR_NOT_READY Call rzi_init() first.
 * @retval -RZI_ERR_NO_DEVICE The radio device is missing.
 * @retval -RZI_ERR_IO The radio operation failed.
 * @retval -RZI_ERR_ISR Called from an ISR.
 *
 * @note Thread context only.
 */
__must_check int rzi_lora_receive(uint32_t timeout_ms);

/**
 * @brief Return whether P2P receive is active.
 *
 * @return True after a successful rzi_lora_receive() with a non-zero timeout.
 *
 * @note May be called from any thread.
 */
bool rzi_lora_receive_active(void);

/**
 * @brief Read the number of P2P packets dropped because the receive queue was full.
 * @return Cumulative count since boot, wrapping at 32 bits. Zero for unbuffered backends.
 */
uint32_t rzi_lora_get_rx_drops(void);

/**
 * @brief Start an RSSI measurement test.
 *
 * USP reserves the radio through RAC at the configured frequency. Read the
 * result with rzi_lora_test_get_rssi().
 *
 * @retval 0 Request accepted.
 * @retval -RZI_ERR_BUSY The radio is already in use.
 * @retval -RZI_ERR_NOT_READY Call rzi_init() first.
 * @retval -RZI_ERR_NOT_SUPPORTED The backend does not implement radio tests.
 * @retval -RZI_ERR_ISR Called from an ISR.
 *
 * @note Thread context only.
 */
__must_check int rzi_lora_test_rssi(void);

/**
 * @brief Read the result of the last RSSI measurement test.
 *
 * The USP backend averages the channel RSSI over 100 ms in a 125 kHz
 * bandwidth.
 *
 * @param[out] rssi_dbm Averaged RSSI in dBm.
 *
 * @retval 0 Value stored.
 * @retval -RZI_ERR_INVALID rssi_dbm is NULL.
 * @retval -RZI_ERR_BUSY The measurement has not finished yet.
 * @retval -RZI_ERR_NOT_READY No measurement available or service uninitialized.
 * @retval -RZI_ERR_IO Measurement failed or was preempted.
 * @retval -RZI_ERR_NOT_SUPPORTED The backend does not implement radio tests.
 * @retval -RZI_ERR_ISR Called from an ISR.
 *
 * @note Thread context only.
 */
__must_check int rzi_lora_test_get_rssi(int16_t *rssi_dbm);

/**
 * @brief Start a continuous-wave tone at the configured frequency and power.
 *
 * The carrier continues until rzi_lora_test_stop() or radio preemption.
 *
 * @retval 0 Request accepted.
 * @retval -RZI_ERR_BUSY The radio is already in use.
 * @retval -RZI_ERR_NOT_READY Call rzi_init() first.
 * @retval -RZI_ERR_NOT_SUPPORTED The backend does not implement radio tests.
 * @retval -RZI_ERR_ISR Called from an ISR.
 *
 * @note Thread context only.
 */
__must_check int rzi_lora_test_tone(void);

/**
 * @brief Transmit packet_count PER test packets.
 *
 * USP submits one 16-byte packet at a time with the current modulation.
 * Completion of a test packet does not trigger the application TX callback.
 *
 * @param packet_count Packets to transmit, or zero to repeat until stopped.
 *
 * @retval 0 Request accepted.
 * @retval -RZI_ERR_BUSY The radio is already in use.
 * @retval -RZI_ERR_NOT_READY Call rzi_init() first.
 * @retval -RZI_ERR_NOT_SUPPORTED The backend does not implement radio tests.
 * @retval -RZI_ERR_ISR Called from an ISR.
 *
 * @note Thread context only.
 */
__must_check int rzi_lora_test_tx(uint32_t packet_count);

/**
 * @brief Receive packet_count PER test packets.
 *
 * USP shares RX with LoRaWAN and delivers packets through rx_done.
 * Timeouts and preemptions do not count toward the requested total.
 *
 * @param packet_count Valid packets to receive, or zero to listen until stopped.
 *
 * @retval 0 Request accepted.
 * @retval -RZI_ERR_BUSY The radio is already in use.
 * @retval -RZI_ERR_NOT_READY Call rzi_init() first.
 * @retval -RZI_ERR_NOT_SUPPORTED The backend does not implement radio tests.
 * @retval -RZI_ERR_ISR Called from an ISR.
 *
 * @note Thread context only.
 */
__must_check int rzi_lora_test_rx(uint32_t packet_count);

/**
 * @brief Start a continuous wave at frequency_hz.
 *
 * @param frequency_hz Carrier frequency in hertz.
 * @param power_dbm Transmit power in dBm.
 * @param duration_ms On USP, milliseconds from the RAC radio grant to the
 *                    stop request. Zero keeps the carrier on until stopped.
 *
 * @retval 0 Request accepted.
 * @retval -RZI_ERR_BUSY The radio is already in use.
 * @retval -RZI_ERR_NOT_READY Call rzi_init() first.
 * @retval -RZI_ERR_NOT_SUPPORTED The backend does not implement radio tests.
 * @retval -RZI_ERR_ISR Called from an ISR.
 *
 * @note Thread context only.
 */
__must_check int rzi_lora_test_cw(uint32_t frequency_hz, int8_t power_dbm, uint32_t duration_ms);

/**
 * @brief Cancel a pending or active radio test.
 *
 * @retval 0 The test has stopped. An ordinary receive window is preserved.
 * @retval -RZI_ERR_BUSY Test cancellation is still pending.
 * @retval -RZI_ERR_IO The backend failed to stop the test.
 * @retval -RZI_ERR_NOT_READY Call rzi_init() first.
 * @retval -RZI_ERR_NOT_SUPPORTED The backend does not implement radio tests.
 * @retval -RZI_ERR_ISR Called from an ISR.
 *
 * @note Thread context only.
 */
__must_check int rzi_lora_test_stop(void);

/** @} */

#ifdef __cplusplus
}
#endif

#endif /* RZI_LORA_LORA_H */
