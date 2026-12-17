/* SPDX-FileCopyrightText: Copyright (c) 2026 RAKwireless */
/* SPDX-License-Identifier: Apache-2.0 */
/**
 * @file
 * @brief RZI LoRaWAN multicast-session API.
 */
#ifndef RZI_LORAWAN_MULTICAST_H
#define RZI_LORAWAN_MULTICAST_H

#include <stddef.h>
#include <stdint.h>
#include <zephyr/toolchain.h>

#include <rzi/lorawan/lorawan.h>
#include <rzi/err.h>

#ifdef __cplusplus
extern "C" {
#endif

/** @ingroup rzi_lorawan
 *  @{
 */

/** Class B and Class C share the same group slots. */
#define RZI_LORAWAN_MAX_MULTICAST_SESSIONS 4

/** Receive state of a listed multicast session. */
enum rzi_lorawan_multicast_state {
	/** Class B is waiting for a beacon before reception can start. */
	RZI_LORAWAN_MULTICAST_WAITING_BEACON,
	/** The multicast receive session has started. */
	RZI_LORAWAN_MULTICAST_RUNNING,
};

/** Public metadata for one entry in a multicast snapshot. No session keys. */
struct rzi_lorawan_multicast_info {
	/** Multicast device address in host byte order. */
	uint32_t dev_addr;
	/** Downlink frequency in hertz. */
	uint32_t frequency_hz;
	/** Class B or Class C receive class. */
	enum rzi_lorawan_class device_class;
	/** Downlink data rate. */
	enum rzi_lorawan_data_rate data_rate;
	/** Current receive state. */
	enum rzi_lorawan_multicast_state state;
	/** Class B ping-slot periodicity, zero for Class C. */
	uint16_t periodicity;
	/** Actual group identifier (0 through 3), independent of the list index. */
	uint8_t group_id;
};

/** One multicast session. Keys are copied before add returns. */
struct rzi_lorawan_multicast_session {
	/** Class B or Class C receive class. */
	enum rzi_lorawan_class device_class;
	/** Multicast device address in host byte order. */
	uint32_t dev_addr;
	/** Multicast application session key. */
	uint8_t application_session_key[16];
	/** Multicast network session key. */
	uint8_t network_session_key[16];
	/** Downlink frequency in hertz. */
	uint32_t frequency_hz;
	/** Downlink data rate. */
	enum rzi_lorawan_data_rate data_rate;
	/** Class B ping-slot periodicity (0 through 7), ignored for Class C. */
	uint16_t periodicity;
	/** Group identifier in the range 0 through 3, or -1 to allocate. */
	int8_t group_id;
};

/**
 * @brief Add and start one multicast session.
 *
 * On USP, join and select the requested class first. A running or pending
 * session occupies its group even when started by a modem package.
 *
 * @param session Session parameters copied before this function returns.
 *
 * @retval 0 Session started.
 * @retval -RZI_ERR_INVALID Invalid session, including a Class B periodicity above 7.
 * @retval -RZI_ERR_NOT_READY The service or requested receive class is not active.
 * @retval -RZI_ERR_ALREADY The DevAddr is already registered, including in another group.
 * @retval -RZI_ERR_NO_RESOURCE No group slot remains.
 * @retval -RZI_ERR_BUSY The modem is busy.
 * @retval -RZI_ERR_IO A modem operation failed.
 * @retval -RZI_ERR_NOT_SUPPORTED The backend does not support multicast.
 * @retval -RZI_ERR_ISR Called from an ISR.
 *
 * @note Thread context only.
 */
__must_check int
rzi_lorawan_add_multicast_session(const struct rzi_lorawan_multicast_session *session);

/**
 * @brief Stop and remove the multicast session with dev_addr.
 *
 * @param dev_addr Multicast device address in host byte order.
 *
 * @retval 0 Session removed.
 * @retval -RZI_ERR_NOT_FOUND No session uses this address.
 * @retval -RZI_ERR_NOT_READY The service is not active.
 * @retval -RZI_ERR_BUSY The modem is busy.
 * @retval -RZI_ERR_IO A modem operation failed.
 * @retval -RZI_ERR_NOT_SUPPORTED The backend does not support multicast.
 * @retval -RZI_ERR_ISR Called from an ISR.
 *
 * @note Thread context only.
 */
__must_check int rzi_lorawan_remove_multicast_session(uint32_t dev_addr);

/**
 * @brief Return the current number of multicast sessions.
 *
 * USP includes sessions waiting for a Class B beacon and sessions created
 * by modem packages. Stopped groups and groups without a session are excluded.
 *
 * @param[out] count Current session count. Errors leave it unchanged.
 *
 * @retval 0 Count stored.
 * @retval -RZI_ERR_INVALID count is NULL.
 * @retval -RZI_ERR_NOT_READY The service is not active.
 * @retval -RZI_ERR_BUSY The modem is busy.
 * @retval -RZI_ERR_IO A modem operation failed.
 * @retval -RZI_ERR_NOT_SUPPORTED The backend does not support multicast.
 * @retval -RZI_ERR_ISR Called from an ISR.
 *
 * @note Thread context only.
 */
__must_check int rzi_lorawan_get_multicast_count(size_t *count);

/**
 * @brief Copy one multicast session by index.
 *
 * USP lists current groups in ascending group ID order. Indices can change
 * between calls. Use rzi_lorawan_list_multicast_sessions() to read a consistent
 * list. Session keys are never returned. Key fields are zeroed.
 *
 * @param index Session index in the range 0 through count-1.
 * @param[out] session Current session without keys. Errors leave it unchanged.
 *
 * @retval 0 Session stored.
 * @retval -RZI_ERR_INVALID session is NULL or index is out of range.
 * @retval -RZI_ERR_NOT_READY The service is not active.
 * @retval -RZI_ERR_BUSY The modem is busy.
 * @retval -RZI_ERR_IO A modem operation failed.
 * @retval -RZI_ERR_NOT_SUPPORTED The backend does not support multicast.
 * @retval -RZI_ERR_ISR Called from an ISR.
 *
 * @note Thread context only.
 */
__must_check int rzi_lorawan_get_multicast_session(size_t index,
						   struct rzi_lorawan_multicast_session *session);

/**
 * @brief Read all current multicast sessions in one snapshot.
 *
 * Entries are ordered by group ID. USP includes modem package sessions and
 * Class B sessions waiting for a beacon. A ready device without a network
 * session or in Class A returns an empty list. Only the first *count entries
 * are written on success. Errors leave the array unchanged.
 *
 * @param[out] sessions Destination array. Use RZI_LORAWAN_MAX_MULTICAST_SESSIONS
 *             entries to hold all groups.
 * @param capacity Number of entries available in sessions.
 * @param[out] count Entries returned, or required capacity on -RZI_ERR_NO_RESOURCE.
 *             Other errors leave this value unchanged.
 *
 * @retval 0 Snapshot stored.
 * @retval -RZI_ERR_INVALID sessions or count is NULL.
 * @retval -RZI_ERR_NO_RESOURCE The array is too small for the snapshot.
 * @retval -RZI_ERR_NOT_READY The service is not active.
 * @retval -RZI_ERR_BUSY The modem is busy.
 * @retval -RZI_ERR_IO A modem operation failed.
 * @retval -RZI_ERR_NOT_SUPPORTED The backend cannot list sessions.
 * @retval -RZI_ERR_ISR Called from an ISR.
 *
 * @note Thread context only.
 */
__must_check int rzi_lorawan_list_multicast_sessions(struct rzi_lorawan_multicast_info *sessions,
						     size_t capacity, size_t *count);

/**
 * @brief Stop and remove every multicast session.
 *
 * @retval 0 Sessions cleared.
 * @retval -RZI_ERR_NOT_READY The service is not active.
 * @retval -RZI_ERR_BUSY The modem is busy.
 * @retval -RZI_ERR_IO A modem operation failed.
 * @retval -RZI_ERR_NOT_SUPPORTED The backend does not support multicast.
 * @retval -RZI_ERR_ISR Called from an ISR.
 *
 * @note Thread context only.
 */
__must_check int rzi_lorawan_clear_multicast_sessions(void);

/** @} */

#ifdef __cplusplus
}
#endif

#endif /* RZI_LORAWAN_MULTICAST_H */
