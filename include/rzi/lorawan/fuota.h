/* SPDX-FileCopyrightText: Copyright (c) 2026 RAKwireless */
/* SPDX-License-Identifier: Apache-2.0 */
/**
 * @file
 * @brief RZI LoRaWAN FUOTA coordination API.
 */
#ifndef RZI_LORAWAN_FUOTA_H
#define RZI_LORAWAN_FUOTA_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <zephyr/toolchain.h>

#include <rzi/err.h>

#ifdef __cplusplus
extern "C" {
#endif

/** @defgroup rzi_fuota RZI FUOTA service
 *  @brief Backend-independent firmware-update coordination for ChirpStack.
 *
 *  LoRaWAN Clock Synchronization, Remote Multicast Setup and Fragmentation
 *  remain inside the selected backend. On USP the fragmentation descriptor
 *  selects the store. Descriptor 0 writes the MCUboot secondary slot. RAK0
 *  (0x304B4152) writes fuota_delta for patch restoration into the secondary
 *  slot. Both packages wait for the natural multicast timeout. Original Class A
 *  can poll for fragmentation status. Original Class C restores its unicast
 *  RXC and waits for a query. Header refusal leads to a plain reboot after
 *  the exchange.
 *
 *  @since 0.1.0
 *  @version 0.1.0
 *  @{
 */

/** Observable FUOTA session states. */
enum rzi_fuota_state {
	/** Service is not active or the device is not joined. */
	RZI_FUOTA_STATE_IDLE,
	/** Joined and waiting for a ChirpStack or network-server session. */
	RZI_FUOTA_STATE_READY,
	/** A multicast fragment session is active. */
	RZI_FUOTA_STATE_TRANSFERRING,
	/** The backend reconstructed a complete firmware image. */
	RZI_FUOTA_STATE_COMPLETE,
	/** The latest session failed to reconstruct an image. */
	RZI_FUOTA_STATE_FAILED,
	/** Image installation or reboot is in progress. */
	RZI_FUOTA_STATE_APPLYING,
	/** Configuration of clock, multicast and fragmentation sessions. */
	RZI_FUOTA_STATE_PRECONFIG = RZI_FUOTA_STATE_READY,
	/** Class C fragment reception is in progress. */
	RZI_FUOTA_STATE_RECEIVING = RZI_FUOTA_STATE_TRANSFERRING,
	/** Installation includes optional delta restoration and MCUboot TEST. */
	RZI_FUOTA_STATE_INSTALLING = RZI_FUOTA_STATE_APPLYING,
	/** Package verification, standby and status exchange. */
	RZI_FUOTA_STATE_VERIFYING,
	/** New image awaiting confirmation. */
	RZI_FUOTA_STATE_RUNNING_NEW,
	/** Result reporting until acknowledgment. */
	RZI_FUOTA_STATE_REPORTING,
};

/** Reason recorded for the latest failed session. The application maps this to FPort 101. */
enum rzi_fuota_reason {
	RZI_FUOTA_REASON_NONE = 0x00,
	RZI_FUOTA_REASON_FAIL = 0x03,
	RZI_FUOTA_REASON_DELTA_APPLY_FAIL = 0x05,
	RZI_FUOTA_REASON_SIGN_FAIL = 0x06,
	RZI_FUOTA_REASON_FLASH_FAIL = 0x07,
	RZI_FUOTA_REASON_FRAG_INCOMPLETE = 0x08,
	RZI_FUOTA_REASON_HDR_INVALID = 0x11,
	RZI_FUOTA_REASON_HDR_DEVICE = 0x12,
	RZI_FUOTA_REASON_HDR_VERSION = 0x13,
	RZI_FUOTA_REASON_HDR_BASE = 0x14,
	RZI_FUOTA_REASON_HDR_LENGTH = 0x15,
	RZI_FUOTA_REASON_HDR_CRC = 0x16,
};

/** Snapshot returned by @ref rzi_fuota_get_status. */
struct rzi_fuota_status {
	/** Current coordination state. */
	enum rzi_fuota_state state;
	/** True when a reconstructed image can be read or applied. */
	bool image_ready;
	/** Detected or configured image size, or zero when unknown. */
	size_t image_size;
	/** Zero, or the negative RZI_ERR_* from the latest failure. */
	int last_error;
	/** Reason of the latest failure, or RZI_FUOTA_REASON_NONE. */
	enum rzi_fuota_reason reason;
};

/**
 * @brief Asynchronous FUOTA callbacks.
 *
 * Callbacks can run on the dispatcher, the modem thread, or the application
 * thread driving @ref rzi_fuota_process. The process_needed callback can also
 * run on the system workqueue. Return promptly and never call @ref rzi_fuota_apply
 * from a callback.
 *
 */
struct rzi_fuota_callbacks {
	/** Called after every observable state transition. */
	void (*state_changed)(enum rzi_fuota_state state, void *user_data);
	/** Called when a multicast fragment session starts. */
	void (*session_started)(void *user_data);
	/** Zero denotes a successful transfer. A subsequent installation failure is
	 * reported once as a negative RZI_ERR_* after the transition to FAILED.
	 * A pending MCUboot TEST is resolved by a subsequent boot. A transfer
	 * failure or header rejection can also be persisted for the next boot.
	 */
	void (*complete)(int status, void *user_data);
	/** Opaque pointer passed to every callback. */
	void *user_data;
	/** Optional, synchronous thread-context hook after staging and before requesting
	 * MCUboot TEST. Return zero to proceed or a negative RZI error to abort apply.
	 * Called without the service mutex. Do not start another apply from this hook.
	 */
	int (*prepare_test)(void *user_data);
	/** Optional hook before a reboot that does not request a slot swap.
	 * Persist the current failure and return zero to reboot, or a negative
	 * RZI error to stay up. Called without the service mutex.
	 */
	int (*prepare_plain_reboot)(void *user_data);
	/** Process post-multicast work on the application thread. Wake the application
	 * thread to call rzi_fuota_process(). This callback can run on the system
	 * workqueue and must not block or access the modem. Register before reception.
	 */
	void (*process_needed)(void *user_data);
};

/**
 * @brief Process a pending status exchange or installation from the application thread.
 *
 * Call after a process_needed wake. The service owns the deadline and busy retries.
 * Original Class A can poll for 35 seconds from the natural session end, including
 * incomplete reception. For a reconstructed package, original Class C waits up to
 * 35 seconds after unicast RXC restoration. A matching local FragStatusAns permits
 * early completion once the radio and pending control transmissions are idle.
 * @param[out] poll True when the application should attempt one unconfirmed empty
 * uplink immediately. False when idle, busy, installing or awaiting another wake.
 * @return Zero on success or a negative RZI error. Single application thread only;
 * do not call from a callback, an ISR or the system workqueue.
 */
__must_check int rzi_fuota_process(bool *poll);

/**
 * @brief Register optional FUOTA callbacks.
 *
 * The table is copied. Register before @ref rzi_fuota_init to observe the
 * first READY transition.
 *
 * @param callbacks Callback table copied before this function returns.
 *
 * @retval 0 Callbacks stored.
 * @retval -RZI_ERR_INVALID callbacks is NULL or empty.
 * @retval -RZI_ERR_BUSY The active round is entering standby, exchanging status or closing.
 * @retval -RZI_ERR_ISR Called from an ISR.
 *
 * @note Thread context only.
 */
__must_check int rzi_fuota_register_callbacks(const struct rzi_fuota_callbacks *callbacks);

/**
 * @brief Initialize FUOTA coordination.
 *
 * Clock synchronization starts after the next successful LoRaWAN join. The
 * backend then accepts ChirpStack unicast setup and multicast fragments.
 *
 * @retval 0 Coordination initialized or already active.
 * @retval -RZI_ERR_NOT_SUPPORTED The selected backend does not advertise FUOTA.
 * @retval -RZI_ERR_ISR Called from an ISR.
 *
 * @note Thread context only. rzi_init() initializes this service when
 *       CONFIG_RZI_LORAWAN_FUOTA is enabled.
 */
__must_check int rzi_fuota_init(void);

/**
 * @brief Return the current FUOTA session snapshot.
 *
 * @param[out] status Caller-owned status object.
 *
 * @retval 0 Status stored.
 * @retval -RZI_ERR_INVALID status is NULL.
 * @retval -RZI_ERR_ISR Called from an ISR.
 *
 * @note Thread context only.
 */
__must_check int rzi_fuota_get_status(struct rzi_fuota_status *status);

/**
 * @brief Report whether a FUOTA failure is about to reboot without swapping.
 *
 * The application can report the persisted outcome on the following boot.
 *
 * @return True while the service is persisting the failure and requesting
 *         the reboot, otherwise false.
 */
bool rzi_fuota_plain_reboot_pending(void);

/**
 * @brief Set the local device code used to validate package headers.
 *
 * Call before the first FUOTA session.
 *
 * @param device_code Expected device code. Zero disables the model check.
 *
 * @retval 0 Device code stored.
 */
int rzi_fuota_set_device_code(uint8_t device_code);

/**
 * @brief One accepted fragmentation round.
 *
 * storage_errno is zero when no reconstructed-byte write has failed.
 */
struct rzi_fuota_round {
	/** Generation assigned when this setup was accepted. Never zero. */
	uint32_t generation;
	/** True after a reconstructed-byte write has failed. */
	bool write_failed;
	/** First flash error, or zero when the writes succeeded. */
	int storage_errno;
};

/**
 * @brief Copy the accepted fragmentation round.
 *
 * @param[out] out Caller-owned round object.
 *
 * @retval 0 Round copied.
 * @retval -RZI_ERR_INVALID out is NULL.
 * @retval -RZI_ERR_NOT_FOUND No setup has been accepted for the current round.
 * @retval -RZI_ERR_ISR Called from an ISR.
 *
 * @note Thread context only.
 */
__must_check int rzi_fuota_get_round(struct rzi_fuota_round *out);

/**
 * @brief Report whether an application uplink may be sent.
 *
 * Returns false while a multicast fragment window is open, while an upgrade
 * reboot is being requested, and while a fragmentation or multicast answer
 * is still queued.
 *
 * @retval true Application uplinks may be sent.
 * @retval false A FUOTA window or installation owns the radio.
 *
 * @note Thread context only.
 */
bool rzi_fuota_uplink_allowed(void);

/**
 * @brief Optionally override the reconstructed image size in bytes.
 *
 * The service prefers the size reported by the backend, then an MCUboot
 * image header. Call this only when both are unavailable, for example a
 * raw binary on a backend that does not export the fragment session size.
 *
 * @param size Image size in bytes.
 *
 * @retval 0 Size stored.
 * @retval -RZI_ERR_INVALID size is zero.
 * @retval -RZI_ERR_ISR Called from an ISR.
 *
 * @note Thread context only.
 */
__must_check int rzi_fuota_set_expected_size(size_t size);

/**
 * @brief Read bytes from the reconstructed firmware image.
 *
 * @param offset Byte offset from the start of the image.
 * @param buffer Destination buffer.
 * @param size Number of bytes to copy.
 *
 * @retval 0 Bytes copied.
 * @retval -RZI_ERR_INVALID buffer is NULL or size is zero.
 * @retval -RZI_ERR_NOT_FOUND No reconstructed image is available.
 * @retval -RZI_ERR_NOT_SUPPORTED The backend cannot expose the stored image.
 * @retval -RZI_ERR_ISR Called from an ISR.
 *
 * @note Thread context only.
 */
__must_check int rzi_fuota_read_image(size_t offset, void *buffer, size_t size);

/**
 * @brief Request a MCUboot test upgrade and reboot.
 *
 * On USP a descriptor 0 image is already in the secondary slot. This writes
 * the upgrade trailer and reboots. The service opens the
 * installation gate after local StatusAns transmission or the exchange deadline,
 * once the radio and control answers are idle. A delta first restores slot1.
 * A new request is rejected while installation is already active or while
 * the direct-slot finish gate or a control answer is pending. Rejection does
 * not consume or change the stored candidate; automatic installation remains
 * enabled. The function does not return on a successful reboot.
 *
 * @retval -RZI_ERR_NOT_FOUND No reconstructed image is available.
 * @retval -RZI_ERR_NO_DATA The image size is unknown.
 * @retval -RZI_ERR_NOT_SUPPORTED No installer is compiled into this firmware.
 * @retval -RZI_ERR_BUSY Installation is active or its finish gate has not released.
 * @retval -RZI_ERR_IO Copying the image into the secondary slot failed.
 * @retval -RZI_ERR_ISR Called from an ISR.
 *
 * @warning Must not be called from a FUOTA callback.
 * @note Thread context only.
 */
__must_check int rzi_fuota_apply(void);

/** @} */

#ifdef __cplusplus
}
#endif

#endif /* RZI_LORAWAN_FUOTA_H */
