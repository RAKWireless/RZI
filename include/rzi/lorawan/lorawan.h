/* SPDX-FileCopyrightText: Copyright (c) 2026 RAKwireless */
/* SPDX-License-Identifier: Apache-2.0 */
/**
 * @file
 * @brief RZI LoRaWAN service API.
 */
#ifndef RZI_LORAWAN_LORAWAN_H
#define RZI_LORAWAN_LORAWAN_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <zephyr/toolchain.h>

#include <rzi/err.h>

#ifdef __cplusplus
extern "C" {
#endif

/** @defgroup rzi_lorawan RZI LoRaWAN service
 *  @brief Thread-safe C API for the RZI LoRaWAN service.
 *  @since 0.1.0
 *  @version 0.1.0
 *  @{
 */

/** @name Constants and types
 *  @{
 */

/** Maximum storage reserved for a LoRaWAN application payload. */
#define RZI_LORAWAN_MAX_PAYLOAD        242
/** Channel-mask words accepted by the channel API; US915 and AU915 use 5 (72 channels). */
#define RZI_LORAWAN_CHANNEL_MASK_WORDS 6

/** LoRaWAN regional parameter selection. */
enum rzi_lorawan_region {
	/** Europe 863-870 MHz. */
	RZI_LORAWAN_REGION_EU_868,
	/** United States 902-928 MHz. */
	RZI_LORAWAN_REGION_US_915,
	/** Australia 915-928 MHz. */
	RZI_LORAWAN_REGION_AU_915,
	/** China 470-510 MHz. */
	RZI_LORAWAN_REGION_CN_470,
	/** AS923 group 1. */
	RZI_LORAWAN_REGION_AS_923_GRP1,
	/** AS923 group 2. */
	RZI_LORAWAN_REGION_AS_923_GRP2,
	/** AS923 group 3. */
	RZI_LORAWAN_REGION_AS_923_GRP3,
	/** AS923 group 4. */
	RZI_LORAWAN_REGION_AS_923_GRP4,
	/** India 865-867 MHz. */
	RZI_LORAWAN_REGION_IN_865,
	/** South Korea 920-923 MHz. */
	RZI_LORAWAN_REGION_KR_920,
	/** Russia 864-870 MHz. */
	RZI_LORAWAN_REGION_RU_864,
};

/** Network activation method. */
enum rzi_lorawan_activation {
	/** Over-the-air activation. */
	RZI_LORAWAN_ACTIVATION_OTAA,
	/** Activation by personalization. */
	RZI_LORAWAN_ACTIVATION_ABP,
};

/** Uplink confirmation policy. */
enum rzi_lorawan_message_type {
	/** Uplink does not request a network acknowledgment. */
	RZI_LORAWAN_MSG_UNCONFIRMED,
	/** Uplink requests a network acknowledgment. */
	RZI_LORAWAN_MSG_CONFIRMED,
};

/** Supported LoRaWAN device classes. */
enum rzi_lorawan_class {
	/** Class A operation. */
	RZI_LORAWAN_CLASS_A,
	/** Beacon-synchronized Class B operation. */
	RZI_LORAWAN_CLASS_B,
	/** Continuously listening Class C operation. */
	RZI_LORAWAN_CLASS_C,
};

/**
 * LoRaWAN MAC data-rate index (4-bit field).
 *
 * These names are the protocol index, not a promise that every value is
 * legal. `rzi_lorawan_set_data_rate()` uses the current region's uplink
 * table;  * @note Reserved for RUI3 compatibility. Every current backend returns
 *       -RZI_ERR_NOT_SUPPORTED: LoRa Basics Modem takes this parameter from
 *       the regional parameters and network MAC commands.
`rzi_lorawan_set_rx2_data_rate()` and multicast use the RX2 /
 * downlink table. Other indexes return `-RZI_ERR_INVALID`.
 */
enum rzi_lorawan_data_rate {
	RZI_LORAWAN_DR_0 = 0,
	RZI_LORAWAN_DR_1,
	RZI_LORAWAN_DR_2,
	RZI_LORAWAN_DR_3,
	RZI_LORAWAN_DR_4,
	RZI_LORAWAN_DR_5,
	RZI_LORAWAN_DR_6,
	RZI_LORAWAN_DR_7,
	RZI_LORAWAN_DR_8,
	RZI_LORAWAN_DR_9,
	RZI_LORAWAN_DR_10,
	RZI_LORAWAN_DR_11,
	RZI_LORAWAN_DR_12,
	RZI_LORAWAN_DR_13,
	RZI_LORAWAN_DR_14,
	RZI_LORAWAN_DR_15,
};

/** Class B states, including values retained for RUI3 compatibility. */
enum rzi_lorawan_class_b_state {
	/** Class B is not ready or is not selected. */
	RZI_LORAWAN_CLASS_B_IDLE,
	/** Beacon acquisition is in progress. Not reported by USP. */
	RZI_LORAWAN_CLASS_B_ACQUIRING_BEACON,
	/** Ping-slot setup is in progress. Not reported by USP. */
	RZI_LORAWAN_CLASS_B_ACQUIRING_PING_SLOT,
	/** Switching the stack into Class B. Not reported by USP. */
	RZI_LORAWAN_CLASS_B_SWITCHING,
	/** Beacon-locked Class B operation. */
	RZI_LORAWAN_CLASS_B_ACTIVE,
};

/**
 * Answer status of a LoRaWAN MAC request, matching SMTC_MODEM_EVENT_MAC_REQUEST_*.
 * Used by LINK_CHECK, CLASS_B_PING_SLOT_INFO and LORAWAN_MAC_TIME.
 */
enum rzi_lorawan_event_mac_request_status {
	/** The network did not answer the request. */
	RZI_LORAWAN_EVENT_MAC_REQUEST_NOT_ANSWERED = 0,
	/** The network answered the request. */
	RZI_LORAWAN_EVENT_MAC_REQUEST_ANSWERED = 1,
};

/** Gateway coordinates carried by a Class B beacon. */
struct rzi_lorawan_beacon_gateway {
	/** True when latitude and longitude are present. */
	bool has_coordinates;
	/** Beacon latitude as reported by the gateway. */
	uint32_t latitude;
	/** Beacon longitude as reported by the gateway. */
	uint32_t longitude;
	/** Network identifier from the beacon. */
	uint32_t net_id;
	/** Gateway identifier from the beacon. */
	uint32_t gateway_id;
};

/** Result of a LinkCheckReq. */
struct rzi_lorawan_link_check_result {
	/** Whether the network answered. Answer data is valid only when answered. */
	enum rzi_lorawan_event_mac_request_status status;
	/** Demodulation margin in dB. */
	uint8_t demod_margin;
	/** Number of gateways that heard the request. */
	uint8_t gateway_count;
	/** RSSI of the associated downlink in dBm, or zero if unknown. */
	int16_t rssi_dbm;
	/** SNR of the associated downlink in whole dB, or zero if unknown. */
	int8_t snr_db;
};

/** Result of a status-only MAC request event. */
struct rzi_lorawan_mac_request_result {
	/** Whether the network answered the request. */
	enum rzi_lorawan_event_mac_request_status status;
};

/** LinkCheckReq scheduling policy. */
enum rzi_lorawan_link_check_mode {
	/** Do not append LinkCheckReq. */
	RZI_LORAWAN_LINK_CHECK_DISABLED,
	/** Append LinkCheckReq to the next uplink only. */
	RZI_LORAWAN_LINK_CHECK_ONCE,
	/** Schedule LinkCheckReq for each accepted uplink. */
	RZI_LORAWAN_LINK_CHECK_EVERY_UPLINK,
};

/** Network time from DeviceTimeAns, GPS epoch. */
struct rzi_lorawan_network_time {
	/** Whole GPS seconds. */
	uint32_t gps_seconds;
	/** Fractional GPS seconds as reported by the stack. */
	uint32_t gps_subseconds;
};

/**
 * @brief Optional packages compiled into the selected backend.
 *
 * These bits follow LoRa Basics Modem's compile-time feature switches.
 * Class B, multicast, and FUOTA are set only when the matching ops table
 * is present. Baseline operations (OTAA, Class A, MAC parameters, the
 * channel mask, session queries, LinkCheck, DeviceTime, and certification)
 * are not advertised here. A backend that does not implement one returns
 * -RZI_ERR_NOT_SUPPORTED from that call.
 */
enum rzi_lorawan_capability {
	/** Backend accepts Class B. Follows CONFIG_LORA_BASICS_MODEM_CLASS_B. */
	RZI_LORAWAN_CAP_CLASS_B = (1U << 0),
	/** Backend accepts Class C. Follows CONFIG_LORA_BASICS_MODEM_CLASS_C. */
	RZI_LORAWAN_CAP_CLASS_C = (1U << 1),
	/** Backend provides multicast sessions. Follows CONFIG_LORA_BASICS_MODEM_MULTICAST. */
	RZI_LORAWAN_CAP_MULTICAST = (1U << 2),
	/** Backend provides the RZI FUOTA contract. Follows CONFIG_RZI_LORAWAN_FUOTA. */
	RZI_LORAWAN_CAP_FUOTA = (1U << 3),
};

/** Result of a completed uplink request. */
enum rzi_lorawan_event_txdone_status {
	/** SMTC_MODEM_EVENT_TXDONE_NOT_SENT. Uplink did not complete successfully. */
	RZI_LORAWAN_EVENT_TXDONE_NOT_SENT = 0,
	/** SMTC_MODEM_EVENT_TXDONE_SENT. Frame sent with no ACK reported. */
	RZI_LORAWAN_EVENT_TXDONE_SENT = 1,
	/** SMTC_MODEM_EVENT_TXDONE_CONFIRMED. Confirmed uplink was acknowledged. */
	RZI_LORAWAN_EVENT_TXDONE_CONFIRMED = 2,
};

/** Detailed result delivered when an asynchronous uplink completes. */
struct rzi_lorawan_tx_result {
	/** Protocol-level transmit result. */
	enum rzi_lorawan_event_txdone_status status;
	/** Zero on normal completion, otherwise a negative RZI_ERR_* value. */
	int error;
	/** Confirmation policy of the accepted uplink. */
	enum rzi_lorawan_message_type message_type;
	/** Request identifier for tracked sends, zero for untracked transmissions. */
	uint32_t id;
};

/** Receive window that carried a downlink. */
enum rzi_lorawan_rx_window {
	/** The backend does not report the window. */
	RZI_LORAWAN_RX_WINDOW_UNKNOWN,
	/** Class A first receive window. */
	RZI_LORAWAN_RX_WINDOW_RX1,
	/** Class A second receive window. */
	RZI_LORAWAN_RX_WINDOW_RX2,
	/** Class C continuous receive window. */
	RZI_LORAWAN_RX_WINDOW_RXC,
	/** Class B ping slot. */
	RZI_LORAWAN_RX_WINDOW_RXB,
};

/** The network has more downlink data pending (FPending bit). */
#define RZI_LORAWAN_DOWNLINK_FPENDING     (1U << 0)
/** Reserved downlink flag. USP reports DeviceTime via RZI_LORAWAN_EVENT_LORAWAN_MAC_TIME. */
#define RZI_LORAWAN_DOWNLINK_TIME_UPDATED (1U << 1)
/** The downlink was received on a multicast session; see multicast_group. */
#define RZI_LORAWAN_DOWNLINK_MULTICAST    (1U << 2)

/** Downlink metadata and payload. Data is valid only for the callback duration. */
struct rzi_lorawan_downlink {
	/** LoRaWAN application port. */
	uint8_t port;
	/** Number of payload bytes referenced by data. */
	size_t size;
	/** Received signal strength in dBm. */
	int16_t rssi_dbm;
	/** Signal-to-noise ratio in whole dB, truncated toward zero. */
	int8_t snr_db;
	/** Bitwise OR of RZI_LORAWAN_DOWNLINK_* flags. */
	uint32_t flags;
	/** Receive window, or RZI_LORAWAN_RX_WINDOW_UNKNOWN. */
	enum rzi_lorawan_rx_window window;
	/** Multicast group index when flags has RZI_LORAWAN_DOWNLINK_MULTICAST. */
	uint8_t multicast_group;
	/** Downlink data rate, or RZI_LORAWAN_DR_0 when unknown. */
	enum rzi_lorawan_data_rate data_rate;
	/** Downlink frequency in hertz, or zero when unknown. */
	uint32_t frequency_hz;
	/** Dispatcher-owned payload valid only during the callback. */
	const uint8_t *data;
};

/** RZI_LORAWAN_EVENT_NO_DOWNLINK_THRESHOLD reasons, matching SMTC_MODEM_EVENT_NO_RX_THRESHOLD_*. */
enum rzi_lorawan_event_no_rx_threshold_status {
	/** ADR backoff ended. */
	RZI_LORAWAN_EVENT_NO_RX_THRESHOLD_ADR_BACKOFF_END = (1U << 0),
	/** The threshold set by rzi_lorawan_set_no_downlink_threshold() was reached. */
	RZI_LORAWAN_EVENT_NO_RX_THRESHOLD_USER_THRESHOLD = (1U << 1),
};

/** Status reported by the USP modem radio test mode. */
enum rzi_lorawan_event_test_mode_status {
	/** Test mode ended. */
	RZI_LORAWAN_EVENT_TEST_MODE_ENDED = 0,
	/** The final packet of the transmit sequence completed. */
	RZI_LORAWAN_EVENT_TEST_MODE_TX_COMPLETED = 1,
	/** A packet completed and another transmit repetition remains. */
	RZI_LORAWAN_EVENT_TEST_MODE_TX_DONE = 2,
	/** Test reception completed. */
	RZI_LORAWAN_EVENT_TEST_MODE_RX_DONE = 3,
	/** Test reception was aborted. */
	RZI_LORAWAN_EVENT_TEST_MODE_RX_ABORTED = 4,
};

/**
 * @brief Events delivered to rzi_lorawan_callbacks.on_event.
 *
 * Events follow the order of the matching SMTC_MODEM_EVENT_* values.
 * FUOTA session progress stays on the FUOTA callback table.
 */
enum rzi_lorawan_event_type {
	/** Network activation succeeded. */
	RZI_LORAWAN_EVENT_JOINED = 1,
	/** An accepted uplink attempt completed, including NOT_SENT. Active member is txdone. */
	RZI_LORAWAN_EVENT_TXDONE,
	/** An application downlink was received. Active member is downlink. */
	RZI_LORAWAN_EVENT_DOWNDATA,
	/** A network join attempt failed. The backend handles retries. */
	RZI_LORAWAN_EVENT_JOINFAIL,
	/** LinkCheck request result. Active member is link_check. */
	RZI_LORAWAN_EVENT_LINK_CHECK,
	/** PingSlotInfo request result. Active member is class_b_ping_slot_info. */
	RZI_LORAWAN_EVENT_CLASS_B_PING_SLOT_INFO,
	/**
	 * Class B state changed. Active member is class_b.state.
	 * USP SMTC_MODEM_EVENT_CLASS_B_READY is delivered as
	 * RZI_LORAWAN_CLASS_B_ACTIVE, and SMTC_MODEM_EVENT_CLASS_B_NOT_READY as
	 * RZI_LORAWAN_CLASS_B_IDLE. Selecting Class B does not itself
	 * emit an event. Switching from ready Class B to Class A or C
	 * also reports IDLE.
	 */
	RZI_LORAWAN_EVENT_CLASS_B_STATUS,
	/** DeviceTime request result. Active member is lorawan_mac_time. */
	RZI_LORAWAN_EVENT_LORAWAN_MAC_TIME,
	/** USP radio test-mode status. Active member is test_mode.status. */
	RZI_LORAWAN_EVENT_TEST_MODE,
	/**
	 * Regional duty cycle started or stopped delaying uplinks. Active member
	 * is regional_duty_cycle.limited.
	 */
	RZI_LORAWAN_EVENT_REGIONAL_DUTY_CYCLE,
	/**
	 * Uplinks went unanswered for too long. Active member is no_downlink.reason_mask,
	 * a bitwise OR of RZI_LORAWAN_EVENT_NO_RX_THRESHOLD_* reasons.
	 */
	RZI_LORAWAN_EVENT_NO_DOWNLINK_THRESHOLD,
};

/**
 * @brief LoRaWAN event delivered to on_event().
 *
 * Check type before reading the union. JOINED and JOINFAIL have no payload.
 * See enum rzi_lorawan_event_type for the member used by each event.
 */
struct rzi_lorawan_event {
	/** Selects the active union member. */
	enum rzi_lorawan_event_type type;

	union {
		/** Radio test result for TEST_MODE. */
		struct {
			enum rzi_lorawan_event_test_mode_status status;
		} test_mode;

		/* Uplink and downlink */
		/** TXDONE result, including NOT_SENT. */
		struct rzi_lorawan_tx_result txdone;
		/** DOWNDATA payload bytes are valid only during on_event(). */
		struct rzi_lorawan_downlink downlink;

		/* MAC request results */
		/** LinkCheck measurements are valid only when the network answered. */
		struct rzi_lorawan_link_check_result link_check;
		/** PingSlotInfo answer status, independent of Class B readiness. */
		struct rzi_lorawan_mac_request_result class_b_ping_slot_info;
		/** DeviceTime answer status. See rzi_lorawan_get_network_time(). */
		struct rzi_lorawan_mac_request_result lorawan_mac_time;

		/* Network status */
		/** Class B readiness reported by CLASS_B_STATUS. */
		struct {
			enum rzi_lorawan_class_b_state state;
		} class_b;

		/** True while the regional duty cycle delays uplinks. */
		struct {
			bool limited;
		} regional_duty_cycle;

		/** Test each RZI_LORAWAN_EVENT_NO_RX_THRESHOLD_* bit independently. */
		struct {
			uint8_t reason_mask;
		} no_downlink;
	};
};

/**
 * @brief Asynchronous service callback.
 *
 * on_event executes serially in the RZI dispatcher thread, never in an ISR
 * or the backend modem callback. Each delivered public event produces one call.
 * Each type has independent space for its first pending result. Downlink
 * frames are read from the modem FIFO at dispatch. A single notification
 * can deliver several frames before the next queued event. Pending Class B
 * and regional duty-cycle updates of the same type collapse to the latest
 * value. Other repeated results share bounded storage.
 * Queued JOINED and JOINFAIL for an ended activation are discarded.
 * Startup failures are returned by rzi_init(). Internal errors and event loss
 * are logged. Use a deadline when waiting for an asynchronous result.
 *
 * Return promptly. Waiting for a later event in this callback prevents the
 * dispatcher from delivering it. Copy any downlink data needed after return
 * and defer lengthy work to another thread.
 *
 * @note A callback may call non-blocking RZI LoRaWAN APIs and may call
 *       rzi_lorawan_leave(). Check its return value before assuming that
 *       retries have stopped or the session has ended.
 */
struct rzi_lorawan_callbacks {
	/** Called once for each delivered public event. */
	void (*on_event)(const struct rzi_lorawan_event *event, void *user_data);
	/** Opaque subscriber pointer passed to on_event. */
	void *user_data;
};

/** @} */

/** @name Lifecycle
 *  @{
 */

/**
 * @brief Register one callback subscriber.
 *
 * The callback table is copied. The caller owns the object referenced by
 * callbacks->user_data and must keep it valid until no callback is in flight
 * after unregistering. A subscriber is identified by its on_event function
 * and user_data pointer.
 *
 * @param callbacks Callback table copied before this function returns.
 *
 * @retval 0 Subscriber registered.
 * @retval -RZI_ERR_INVALID callbacks is NULL or the callback table is empty.
 * @retval -RZI_ERR_ALREADY This on_event and user_data pair is already registered.
 * @retval -RZI_ERR_NO_RESOURCE All callback subscriber slots are occupied.
 * @retval -RZI_ERR_ISR Called from an ISR.
 *
 * @note Thread context only.
 */
__must_check int rzi_lorawan_register_callbacks(const struct rzi_lorawan_callbacks *callbacks);

/**
 * @brief Unregister one callback subscriber.
 *
 * The subscriber is the registration whose on_event and user_data match this
 * table. A callback already present in the dispatcher snapshot may still be
 * in flight when this function returns.
 *
 * @param callbacks Table identifying the subscriber.
 *
 * @retval 0 Subscriber unregistered.
 * @retval -RZI_ERR_INVALID callbacks is NULL or on_event is NULL.
 * @retval -RZI_ERR_NOT_FOUND No subscriber matches this table.
 * @retval -RZI_ERR_ISR Called from an ISR.
 *
 * @note Thread context only.
 */
__must_check int rzi_lorawan_unregister_callbacks(const struct rzi_lorawan_callbacks *callbacks);

/**
 * @brief Select the LoRaWAN region.
 *
 * @param region Region used by the selected backend.
 *
 * @retval 0 Region applied and stored.
 * @retval -RZI_ERR_INVALID Invalid region or incompatible RF band.
 * @retval -RZI_ERR_NOT_SUPPORTED Region not built into the backend.
 * @retval -RZI_ERR_NOT_READY Call rzi_init() first.
 * @retval -RZI_ERR_BUSY A join request, session or exclusive test is active.
 * @retval -RZI_ERR_IO The backend or storage failed.
 * @retval -RZI_ERR_ISR Called from an ISR.
 *
 * @note Thread context only. Use rzi_lorawan_leave() to cancel a pending
 *       join or end a session before changing the region. This call never
 *       starts a join. With CONFIG_RZI_STORAGE the selection persists.
 */
__must_check int rzi_lorawan_set_region(enum rzi_lorawan_region region);

/**
 * @brief Configure the development-only join duty-cycle bypass.
 *
 * @param enabled True to bypass join backoff; false for standards-compliant
 *        behavior.
 *
 * @retval 0 Policy applied.
 * @retval -RZI_ERR_NOT_READY Call rzi_init() first.
 * @retval -RZI_ERR_BUSY The modem is in test mode.
 * @retval -RZI_ERR_NOT_SUPPORTED Backend cannot change this policy.
 * @retval -RZI_ERR_ISR Called from an ISR.
 *
 * @warning Enabling this option may violate regional duty-cycle requirements
 *          and must not be used in production.
 * @note Thread context only.
 */
__must_check int rzi_lorawan_set_join_backoff_bypass(bool enabled);

/**
 * @brief Read the current join backoff bypass switch from the backend.
 *
 * USP resets the switch to false during initialization. Changing certification
 * mode can also change it. A zero remaining backoff does not imply a bypass.
 *
 * @param[out] enabled True if the bypass switch is enabled.
 *
 * @retval 0 Switch value stored.
 * @retval -RZI_ERR_INVALID enabled is NULL.
 * @retval -RZI_ERR_NOT_READY Call rzi_init() first.
 * @retval -RZI_ERR_BUSY The modem is in test mode.
 * @retval -RZI_ERR_NOT_SUPPORTED Backend cannot read this switch.
 * @retval -RZI_ERR_IO The backend query failed.
 * @retval -RZI_ERR_ISR Called from an ISR.
 *
 * @note Thread context only.
 */
__must_check int rzi_lorawan_get_join_backoff_bypass(bool *enabled);

/** @} */

/** @name Shared configuration
 * Thread context only; usable before initialization. With CONFIG_RZI_STORAGE,
 * setters persist before updating RAM and getters restore settings without AT.
 * Storage failures are returned to the caller. Otherwise settings live in RAM.
 * @{
 */

/**
 * Read the default confirmation setting (false until configured).
 *
 * @param[out] enabled Destination for the setting.
 *
 * @retval 0 Value copied.
 * @retval -RZI_ERR_INVALID enabled is NULL.
 * @retval -RZI_ERR_BAD_MESSAGE The stored value is invalid.
 * @retval -RZI_ERR_ISR Called from an ISR.
 */
__must_check int rzi_lorawan_get_confirmed(bool *enabled);

/**
 * Store the default confirmation setting used by AT+SEND.
 * Direct rzi_lorawan_send() calls retain their explicit message type.
 *
 * @param enabled true to send AT+SEND uplinks as confirmed by default.
 *
 * @retval 0 Setting stored.
 * @retval -RZI_ERR_ISR Called from an ISR.
 * @retval -RZI_ERR_IO The setting could not be persisted.
 */
__must_check int rzi_lorawan_set_confirmed(bool enabled);

/**
 * Read the stored AT+RETY policy (0 until configured).
 *
 * @param[out] count Destination for the retry count.
 *
 * @retval 0 Value copied.
 * @retval -RZI_ERR_INVALID count is NULL.
 * @retval -RZI_ERR_BAD_MESSAGE The stored value is invalid.
 * @retval -RZI_ERR_ISR Called from an ISR.
 */
__must_check int rzi_lorawan_get_retries(uint8_t *count);

/**
 * Store the AT+RETY policy, 0-7. This records configuration only; it does not
 * change backend retransmission behavior (nor the separate NbTrans setting).
 *
 * @param count Retry count, 0-7.
 *
 * @retval 0 Setting stored.
 * @retval -RZI_ERR_INVALID count is greater than 7.
 * @retval -RZI_ERR_ISR Called from an ISR.
 * @retval -RZI_ERR_IO The setting could not be persisted.
 */
__must_check int rzi_lorawan_set_retries(uint8_t count);

/**
 * Store a 24-bit NetID fallback for rzi_lorawan_get_net_id().
 * This does not change the NetID assigned by the network or activate a session.
 *
 * @param net_id NetID fallback.
 *
 * @retval 0 Setting stored.
 * @retval -RZI_ERR_INVALID net_id does not fit in 24 bits.
 * @retval -RZI_ERR_ISR Called from an ISR.
 * @retval -RZI_ERR_IO The setting could not be persisted.
 */
__must_check int rzi_lorawan_set_net_id(uint32_t net_id);

/**
 * Clear the idle backend's EUIs, root keys, unicast session keys and DevAddr,
 * then delete registered settings in the lorawan namespace. Before backend
 * startup only storage and caches need clearing. Leave an active session first.
 * Protocol-stack NVM (including DevNonce), multicast and AT system keys remain.
 *
 * A backend error prevents deletion. Retry storage failures in this boot.
 * After a restart, the first settings access finishes any marked deletion.
 * After success, reconfigure OTAA or reboot before another OTAA join.
 *
 * @retval 0 Credentials cleared and settings deleted.
 * @retval -RZI_ERR_BUSY Joining or joined. Call rzi_lorawan_leave() first.
 * @retval -RZI_ERR_NOT_SUPPORTED The backend cannot clear credentials.
 * @retval -RZI_ERR_IO Backend or storage failure. Retry the reset.
 * @retval -RZI_ERR_ISR Called from an ISR.
 */
__must_check int rzi_lorawan_clear_settings(void);

/** @} */

/** @name Credentials
 *  @{
 */

/**
 * @brief Read the provisioned DevEUI.
 *
 * Before initialization, read the saved value. Once ready, USP reads the
 * modem. An unconfigured identifier still returns -RZI_ERR_NO_DATA.
 *
 * @param[out] eui Destination for the 8-byte identifier.
 * @param len Size of eui. Must be 8.
 *
 * @retval 0 Identifier copied.
 * @retval -RZI_ERR_INVALID eui is NULL or len is not 8.
 * @retval -RZI_ERR_NO_DATA No DevEUI has been stored.
 * @retval -RZI_ERR_ISR Called from an ISR.
 * @retval -RZI_ERR_IO The stored credentials or modem could not be read.
 * @retval -RZI_ERR_NOT_READY The previous credential rollback failed.
 * @retval -RZI_ERR_BUSY The modem is busy.
 *
 * @note Thread context only.
 */
__must_check int rzi_lorawan_get_dev_eui(uint8_t *eui, size_t len);

/**
 * @brief Store the DevEUI used by the next join.
 *
 * @param eui 8-byte identifier copied before this function returns.
 * @param len Size of eui. Must be 8.
 *
 * @retval 0 Identifier stored.
 * @retval -RZI_ERR_INVALID eui is NULL or len is not 8.
 * @retval -RZI_ERR_BUSY Joining or joined. Call rzi_lorawan_leave() first.
 * @retval -RZI_ERR_NOT_READY Call rzi_init() first.
 * @retval -RZI_ERR_NOT_SUPPORTED The backend cannot install OTAA credentials.
 * @retval -RZI_ERR_ISR Called from an ISR.
 * @retval -RZI_ERR_IO Applying, saving or restoring credentials failed.
 *
 * @note Thread context only. Applies immediately. With CONFIG_RZI_STORAGE,
 *       persists the change before returning success.
 */
__must_check int rzi_lorawan_set_dev_eui(const uint8_t *eui, size_t len);

/**
 * @brief Read the provisioned AppEUI.
 *
 * Before initialization, read the saved value. Once ready, USP reads the
 * modem. An unconfigured identifier still returns -RZI_ERR_NO_DATA.
 *
 * AppEUI is the RUI3 name for the LoRaWAN JoinEUI.
 *
 * @param[out] eui Destination for the 8-byte identifier.
 * @param len Size of eui. Must be 8.
 *
 * @retval 0 Identifier copied.
 * @retval -RZI_ERR_INVALID eui is NULL or len is not 8.
 * @retval -RZI_ERR_NO_DATA No AppEUI has been stored.
 * @retval -RZI_ERR_ISR Called from an ISR.
 * @retval -RZI_ERR_IO The stored credentials or modem could not be read.
 * @retval -RZI_ERR_NOT_READY The previous credential rollback failed.
 * @retval -RZI_ERR_BUSY The modem is busy.
 *
 * @note Thread context only.
 */
__must_check int rzi_lorawan_get_app_eui(uint8_t *eui, size_t len);

/**
 * @brief Store the AppEUI used by the next join.
 *
 * AppEUI is the RUI3 name for the LoRaWAN JoinEUI.
 *
 * @param eui 8-byte identifier copied before this function returns.
 * @param len Size of eui. Must be 8.
 *
 * @retval 0 Identifier stored.
 * @retval -RZI_ERR_INVALID eui is NULL or len is not 8.
 * @retval -RZI_ERR_BUSY Joining or joined. Call rzi_lorawan_leave() first.
 * @retval -RZI_ERR_NOT_READY Call rzi_init() first.
 * @retval -RZI_ERR_NOT_SUPPORTED The backend cannot install OTAA credentials.
 * @retval -RZI_ERR_ISR Called from an ISR.
 * @retval -RZI_ERR_IO Applying, saving or restoring credentials failed.
 *
 * @note Thread context only. Applies immediately. With CONFIG_RZI_STORAGE,
 *       persists the change before returning success.
 */
__must_check int rzi_lorawan_set_app_eui(const uint8_t *eui, size_t len);

/**
 * @brief Read the stored AppKey.
 *
 * @param[out] key Destination for the 16-byte key.
 * @param len Size of key. Must be 16.
 *
 * @retval 0 Key copied.
 * @retval -RZI_ERR_INVALID key is NULL or len is not 16.
 * @retval -RZI_ERR_NO_DATA No AppKey has been stored.
 * @retval -RZI_ERR_ISR Called from an ISR.
 * @retval -RZI_ERR_IO Stored credentials could not be loaded.
 *
 * @note Thread context only.
 */
__must_check int rzi_lorawan_get_app_key(uint8_t *key, size_t len);

/**
 * @brief Store the AppKey used by the next join.
 *
 * LoRaWAN 1.0.4 uses this value for join authentication. When no GenAppKey
 * is stored, the backend also uses it as the application key.
 *
 * @param key 16-byte key copied before this function returns.
 * @param len Size of key. Must be 16.
 *
 * @retval 0 Key stored.
 * @retval -RZI_ERR_INVALID key is NULL or len is not 16.
 * @retval -RZI_ERR_BUSY Joining or joined. Call rzi_lorawan_leave() first.
 * @retval -RZI_ERR_NOT_READY Call rzi_init() first.
 * @retval -RZI_ERR_NOT_SUPPORTED The backend cannot install OTAA credentials.
 * @retval -RZI_ERR_ISR Called from an ISR.
 * @retval -RZI_ERR_IO Applying, saving or restoring credentials failed.
 *
 * @note Thread context only. Applies immediately. With CONFIG_RZI_STORAGE,
 *       persists the change before returning success.
 */
__must_check int rzi_lorawan_set_app_key(const uint8_t *key, size_t len);

/**
 * @brief Read the independent network root key.
 *
 * @param[out] key Output buffer, unchanged on failure.
 * @param len Buffer size, exactly 16 bytes.
 *
 * @retval -RZI_ERR_NOT_SUPPORTED LoRaWAN 1.0.4 has no independent NwkKey.
 * @retval -RZI_ERR_INVALID Invalid buffer or length.
 * @retval -RZI_ERR_ISR Called from an ISR.
 *
 * @note Use @ref rzi_lorawan_get_app_key for LoRaWAN 1.0.4.
 */
__must_check int rzi_lorawan_get_nwk_key(uint8_t *key, size_t len);

/**
 * @brief Set the independent network root key.
 *
 * @param key Network root key. This call never changes AppKey.
 * @param len Key size, exactly 16 bytes.
 *
 * @retval -RZI_ERR_NOT_SUPPORTED LoRaWAN 1.0.4 has no independent NwkKey.
 * @retval -RZI_ERR_INVALID Invalid buffer or length.
 * @retval -RZI_ERR_NOT_READY Service not initialized.
 * @retval -RZI_ERR_ISR Called from an ISR.
 *
 * @note Use @ref rzi_lorawan_set_app_key for LoRaWAN 1.0.4.
 */
__must_check int rzi_lorawan_set_nwk_key(const uint8_t *key, size_t len);

/**
 * @brief Read the stored GenAppKey.
 *
 * @param[out] key Destination for the 16-byte key.
 * @param len Size of key. Must be 16.
 *
 * @retval 0 Key copied.
 * @retval -RZI_ERR_INVALID key is NULL or len is not 16.
 * @retval -RZI_ERR_NO_DATA No GenAppKey has been stored.
 * @retval -RZI_ERR_ISR Called from an ISR.
 * @retval -RZI_ERR_IO Stored credentials could not be loaded.
 *
 * @note Thread context only.
 */
__must_check int rzi_lorawan_get_gen_app_key(uint8_t *key, size_t len);

/**
 * @brief Store the GenAppKey used by the next OTAA join.
 *
 * Leave it unset to reuse the AppKey.
 *
 * @param key 16-byte key copied before this function returns.
 * @param len Size of key. Must be 16.
 *
 * @retval 0 Key stored.
 * @retval -RZI_ERR_INVALID key is NULL or len is not 16.
 * @retval -RZI_ERR_BUSY Joining or joined. Call rzi_lorawan_leave() first.
 * @retval -RZI_ERR_NOT_READY Call rzi_init() first.
 * @retval -RZI_ERR_NOT_SUPPORTED The backend cannot install OTAA credentials.
 * @retval -RZI_ERR_ISR Called from an ISR.
 * @retval -RZI_ERR_IO Applying, saving or restoring credentials failed.
 *
 * @note Thread context only. Applies immediately. With CONFIG_RZI_STORAGE,
 *       persists the change before returning success.
 */
__must_check int rzi_lorawan_set_gen_app_key(const uint8_t *key, size_t len);

/**
 * @brief Read the device address.
 *
 * ABP returns the stored address. OTAA returns 0 until the device has
 * joined, then the address assigned by the network.
 *
 * @param[out] dev_addr Device address in host byte order.
 *
 * @retval 0 Address copied.
 * @retval -RZI_ERR_INVALID dev_addr is NULL.
 * @retval -RZI_ERR_NO_DATA ABP is selected and no address has been stored.
 * @retval -RZI_ERR_NOT_SUPPORTED OTAA is joined and this backend cannot read the address.
 * @retval -RZI_ERR_ISR Called from an ISR.
 * @retval -RZI_ERR_IO The stack read failed, or stored credentials could not be loaded.
 *
 * @note Thread context only.
 */
__must_check int rzi_lorawan_get_dev_addr(uint32_t *dev_addr);

/**
 * @brief Store the ABP device address used by the next join.
 *
 * @param dev_addr Device address in host byte order.
 *
 * @retval 0 Address stored.
 * @retval -RZI_ERR_BUSY A join sequence is in progress.
 * @retval -RZI_ERR_ISR Called from an ISR.
 * @retval -RZI_ERR_IO The address could not be persisted.
 *
 * @note Thread context only. The value is applied on the next ABP join.
 */
__must_check int rzi_lorawan_set_dev_addr(uint32_t dev_addr);

/**
 * @brief Read the network session key.
 *
 * ABP returns the stored NwkSKey. OTAA returns 16 zero bytes until the
 * device has joined, then NwkSEncKey from the active stack.
 *
 * @param[out] key Destination for the 16-byte key.
 * @param len Size of key. Must be 16.
 *
 * @retval 0 Key copied.
 * @retval -RZI_ERR_INVALID key is NULL or len is not 16.
 * @retval -RZI_ERR_NO_DATA ABP is selected and no key has been stored.
 * @retval -RZI_ERR_NOT_SUPPORTED OTAA is joined and this backend cannot export the key.
 * @retval -RZI_ERR_ISR Called from an ISR.
 * @retval -RZI_ERR_IO The stack read failed, or stored credentials could not be loaded.
 *
 * @note Thread context only.
 */
__must_check int rzi_lorawan_get_nwk_skey(uint8_t *key, size_t len);

/**
 * @brief Store the ABP network session key used by the next join.
 *
 * @param key 16-byte key copied before this function returns.
 * @param len Size of key. Must be 16.
 *
 * @retval 0 Key stored.
 * @retval -RZI_ERR_INVALID key is NULL or len is not 16.
 * @retval -RZI_ERR_BUSY A join sequence is in progress.
 * @retval -RZI_ERR_ISR Called from an ISR.
 * @retval -RZI_ERR_IO The key could not be persisted.
 *
 * @note Thread context only. The value is applied on the next ABP join.
 */
__must_check int rzi_lorawan_set_nwk_skey(const uint8_t *key, size_t len);

/**
 * @brief Read the application session key.
 *
 * ABP returns the stored AppSKey. OTAA returns 16 zero bytes until the
 * device has joined, then AppSKey from the active stack.
 *
 * @param[out] key Destination for the 16-byte key.
 * @param len Size of key. Must be 16.
 *
 * @retval 0 Key copied.
 * @retval -RZI_ERR_INVALID key is NULL or len is not 16.
 * @retval -RZI_ERR_NO_DATA ABP is selected and no key has been stored.
 * @retval -RZI_ERR_NOT_SUPPORTED OTAA is joined and this backend cannot export the key.
 * @retval -RZI_ERR_ISR Called from an ISR.
 * @retval -RZI_ERR_IO The stack read failed, or stored credentials could not be loaded.
 *
 * @note Thread context only.
 */
__must_check int rzi_lorawan_get_app_skey(uint8_t *key, size_t len);

/**
 * @brief Store the ABP application session key used by the next join.
 *
 * @param key 16-byte key copied before this function returns.
 * @param len Size of key. Must be 16.
 *
 * @retval 0 Key stored.
 * @retval -RZI_ERR_INVALID key is NULL or len is not 16.
 * @retval -RZI_ERR_BUSY A join sequence is in progress.
 * @retval -RZI_ERR_ISR Called from an ISR.
 * @retval -RZI_ERR_IO The key could not be persisted.
 *
 * @note Thread context only. The value is applied on the next ABP join.
 */
__must_check int rzi_lorawan_set_app_skey(const uint8_t *key, size_t len);

/** @} */

/** @name Join
 *  @{
 */

/**
 * @brief Read the stored activation method.
 *
 * @param[out] mode OTAA or ABP. OTAA until a caller stores another method.
 *
 * @retval 0 Mode copied.
 * @retval -RZI_ERR_INVALID mode is NULL.
 * @retval -RZI_ERR_ISR Called from an ISR.
 * @retval -RZI_ERR_IO Stored credentials could not be loaded.
 *
 * @note Thread context only.
 */
__must_check int rzi_lorawan_get_activation(enum rzi_lorawan_activation *mode);

/**
 * @brief Store the activation method used by the next join.
 *
 * @param mode OTAA or ABP.
 *
 * @retval 0 Mode stored.
 * @retval -RZI_ERR_INVALID mode is not OTAA or ABP.
 * @retval -RZI_ERR_NOT_SUPPORTED The selected backend does not implement ABP.
 * @retval -RZI_ERR_BUSY A join sequence is in progress.
 * @retval -RZI_ERR_ISR Called from an ISR.
 * @retval -RZI_ERR_IO The mode could not be persisted.
 *
 * @note Thread context only. Every current backend accepts OTAA and ABP.
 *       A backend can still reject ABP with -RZI_ERR_NOT_SUPPORTED.
 */
__must_check int rzi_lorawan_set_activation(enum rzi_lorawan_activation mode);

/**
 * @brief Read the remaining join backoff in seconds.
 *
 * This is a snapshot of the stack's join-backoff restriction, with one-second
 * resolution. Zero means no remaining join backoff, the restriction is
 * bypassed, or the device is already joined. It does not mean that a join is
 * scheduled or that the radio can transmit immediately. Random delay,
 * regional duty cycle, radio arbitration, and application retry delays are
 * not included. This is not a countdown to the next Join-Request.
 *
 * @param[out] remaining_s Remaining join backoff in seconds, written on success only.
 *
 * @retval 0 Snapshot stored.
 * @retval -RZI_ERR_INVALID remaining_s is NULL.
 * @retval -RZI_ERR_NOT_READY The service or backend is not ready.
 * @retval -RZI_ERR_NOT_SUPPORTED The backend cannot report join backoff.
 * @retval -RZI_ERR_BUSY The modem is in test mode.
 * @retval -RZI_ERR_IO The backend query failed.
 * @retval -RZI_ERR_ISR Called from an ISR.
 *
 * @note Thread context only. May be called before, during, or after joining
 *       once rzi_init() has returned.
 */
__must_check int rzi_lorawan_get_join_backoff(uint32_t *remaining_s);

/**
 * @brief Start joining with the configured activation mode and credentials.
 *
 * Zero means the backend accepted the request. on_event() reports
 * RZI_LORAWAN_EVENT_JOINED on success and RZI_LORAWAN_EVENT_JOINFAIL
 * for each failed attempt the backend reports. The backend owns retries
 * until activation succeeds or the application calls rzi_lorawan_leave().
 *
 * @retval 0 Request accepted.
 * @retval -RZI_ERR_NOT_READY Service unavailable, OTAA cleared, or credentials,
 *         region, network mode, LBT or CSMA need recovery after a failed rollback.
 * @retval -RZI_ERR_BUSY A join or network session is already active.
 * @retval -RZI_ERR_NOT_SUPPORTED The stored activation mode is unsupported.
 * @retval -RZI_ERR_IO Credentials could not be loaded or the backend failed.
 * @retval -RZI_ERR_ISR Called from an ISR.
 *
 * @pre rzi_init() has returned successfully.
 * @note Thread context only. USP uses the LBM regional join backoff.
 */
__must_check int rzi_lorawan_join(void);

/**
 * @brief Stop a pending join and its retries or leave the active network.
 *
 * Cancellation is allowed before the first OTAA attempt and between retries.
 * An attempt in progress (TX through RX1/RX2) returns -RZI_ERR_BUSY. A busy
 * request is not deferred. Retry during the next waiting interval.
 *
 * If activation completes while its JOINED event is still queued, this call
 * ends that session too. Successful leave discards queued JOINED and JOINFAIL
 * results for that activation. Leave does not wait for the dispatcher.
 * A callback already in progress may finish, and queued TXDONE and DOWNDATA
 * events can still be delivered.
 * The service remains initialized and can join again.
 *
 * @retval 0 The service left the network or was already idle.
 * @retval -RZI_ERR_NOT_READY The service or backend is not ready.
 * @retval -RZI_ERR_BUSY An uplink is outstanding or the modem is busy.
 * @retval -RZI_ERR_INVALID The backend rejected the current session state.
 * @retval -RZI_ERR_NOT_SUPPORTED The selected backend cannot leave a session.
 * @retval -RZI_ERR_IO The backend operation failed.
 * @retval -RZI_ERR_ISR Called from an ISR.
 *
 * @note Thread context only. May be called from a LoRaWAN event callback.
 */
__must_check int rzi_lorawan_leave(void);

/** @} */

/** @name Uplink
 *  @{
 */

/**
 * @brief Request an application uplink.
 *
 * @param port LoRaWAN application port in the range 1 through 223.
 * @param data Payload copied by the backend before returning.
 * @param size Number of payload bytes.
 * @param type Confirmed or unconfirmed message type.
 * A return value of zero means the payload was copied and accepted, not that
 * it has been transmitted. Completion is reported through on_event() as
 * RZI_LORAWAN_EVENT_TXDONE. Only one outstanding uplink is currently supported.
 *
 * @retval 0 Request accepted.
 * @retval -RZI_ERR_INVALID The port, payload pointer, or message type is invalid.
 * @retval -RZI_ERR_TOO_LARGE The payload exceeds RZI_LORAWAN_MAX_PAYLOAD or
 *         the current data rate.
 * @retval -RZI_ERR_NOT_READY Service unavailable or network mode, LBT or CSMA needs recovery.
 * @retval -RZI_ERR_NOT_JOINED No network session is active.
 * @retval -RZI_ERR_BUSY Another uplink is outstanding.
 * @retval -RZI_ERR_NOT_SUPPORTED The backend cannot send.
 * @retval -RZI_ERR_IO The backend operation failed.
 * @retval -RZI_ERR_ISR Called from an ISR.
 *
 * @note Thread context only. The backend copies data before returning.
 */
__must_check int rzi_lorawan_send(uint8_t port, const uint8_t *data, size_t size,
				  enum rzi_lorawan_message_type type);

/**
 * @brief Request an application uplink and return its completion ID.
 *
 * Match the ID against the TXDONE event's `txdone.id` field.
 *
 * @param port LoRaWAN application port in the range 1 through 223.
 * @param data Payload copied by the backend before returning.
 * @param size Number of payload bytes.
 * @param type Confirmed or unconfirmed message type.
 * @param[out] id Nonzero ID stored on acceptance. Unchanged on failure.
 *
 * @retval 0 Request accepted.
 * @retval -RZI_ERR_INVALID The ID pointer, port, payload pointer, or message type is invalid.
 * @retval -RZI_ERR_NOT_SUPPORTED The backend does not support tagged completions.
 * @return Other errors as documented for rzi_lorawan_send().
 *
 * @note Thread context only.
 */
__must_check int rzi_lorawan_send_tracked(uint8_t port, const uint8_t *data, size_t size,
					  enum rzi_lorawan_message_type type, uint32_t *id);

/** @} */

/** @name Link check and device time
 *  @{
 */

/**
 * @brief Read the current LinkCheckReq mode.
 *
 * @param[out] mode Stored mode.
 *
 * @retval 0 Value stored.
 * @retval -RZI_ERR_INVALID mode is NULL.
 * @retval -RZI_ERR_NOT_READY The service is not active.
 * @retval -RZI_ERR_NOT_SUPPORTED The backend does not support LinkCheckReq.
 * @retval -RZI_ERR_ISR Called from an ISR.
 *
 * @note Thread context only.
 */
__must_check int rzi_lorawan_get_link_check_mode(enum rzi_lorawan_link_check_mode *mode);

/**
 * @brief Request LinkCheckReq according to mode.
 *
 * The result is reported as RZI_LORAWAN_EVENT_LINK_CHECK. Read
 * link_check.status to check whether the network answered. The other
 * link_check fields are valid for an answered result. If the backend cannot
 * read the answer data, it logs the failure and skips this result.
 * ONCE and EVERY_UPLINK trigger a request immediately. On successful
 * submission, ONCE returns to DISABLED. EVERY_UPLINK also schedules a
 * request for each subsequent uplink accepted by the backend.
 *
 * @param mode Scheduling policy.
 *
 * @retval 0 Mode applied or the immediate request was accepted.
 * @retval -RZI_ERR_INVALID mode is invalid.
 * @retval -RZI_ERR_NOT_READY The service is not active.
 * @retval -RZI_ERR_NOT_SUPPORTED The backend does not support LinkCheckReq.
 * @retval -RZI_ERR_ISR Called from an ISR.
 *
 * @note Thread context only.
 */
__must_check int rzi_lorawan_request_link_check(enum rzi_lorawan_link_check_mode mode);

/**
 * @brief Submit an explicit PingSlotInfoReq.
 *
 * The modem reports the network result through on_event() as
 * RZI_LORAWAN_EVENT_CLASS_B_PING_SLOT_INFO, with the answer status in
 * class_b_ping_slot_info.status. The request leaves the configured
 * periodicity and the current device class unchanged.
 *
 * @retval 0 Request accepted by the backend.
 * @retval -RZI_ERR_NOT_READY The service or backend is not ready.
 * @retval -RZI_ERR_NOT_SUPPORTED The backend does not support this request.
 * @retval -RZI_ERR_NOT_JOINED The device has no active network session.
 * @retval -RZI_ERR_ISR Called from an ISR.
 * @return Another negative RZI error if the backend rejects the request.
 *
 * @note Thread context only. Join the network before requesting PingSlotInfo.
 */
__must_check int rzi_lorawan_request_ping_slot_info(void);

/**
 * @brief Read whether DeviceTimeReq is enabled.
 *
 * @param[out] enabled True when DeviceTimeReq is scheduled.
 *
 * @retval 0 Value stored.
 * @retval -RZI_ERR_INVALID enabled is NULL.
 * @retval -RZI_ERR_NOT_READY The service is not active.
 * @retval -RZI_ERR_NOT_SUPPORTED The backend does not support DeviceTimeReq.
 * @retval -RZI_ERR_ISR Called from an ISR.
 *
 * @note Thread context only.
 */
__must_check int rzi_lorawan_get_device_time_enabled(bool *enabled);

/**
 * @brief Enable or disable DeviceTimeReq on subsequent accepted uplinks.
 *
 * Enabling also requests the time immediately.
 * Completion is reported through on_event() as RZI_LORAWAN_EVENT_LORAWAN_MAC_TIME.
 * Read lorawan_mac_time.status to check whether the network answered.
 *
 * @param enabled True to request network time.
 *
 * @retval 0 Setting stored.
 * @retval -RZI_ERR_NOT_READY The service is not active.
 * @retval -RZI_ERR_NOT_SUPPORTED The backend does not support DeviceTimeReq.
 * @retval -RZI_ERR_ISR Called from an ISR.
 *
 * @note Thread context only.
 */
__must_check int rzi_lorawan_request_device_time(bool enabled);

/**
 * @brief Read the last DeviceTimeAns.
 *
 * @param[out] time Stored GPS time.
 *
 * @retval 0 Time stored.
 * @retval -RZI_ERR_INVALID time is NULL.
 * @retval -RZI_ERR_NOT_READY The service is not active or the clock is unsynchronized.
 * @retval -RZI_ERR_NOT_SUPPORTED The backend does not support DeviceTimeReq.
 * @retval -RZI_ERR_ISR Called from an ISR.
 *
 * @note Thread context only.
 */
__must_check int rzi_lorawan_get_network_time(struct rzi_lorawan_network_time *time);

/** @} */

/** @name Class
 *  @{
 */

/**
 * @brief Change the LoRaWAN device class.
 *
 * @param device_class Requested Class A, B, or C operation.
 *
 * @retval 0 Accepted for the next session before join, or applied to the active session.
 * @retval -RZI_ERR_INVALID The class value is invalid.
 * @retval -RZI_ERR_NOT_READY The service or backend is not ready.
 * @retval -RZI_ERR_IO The backend operation failed.
 * @retval -RZI_ERR_NOT_SUPPORTED The selected backend does not support the class.
 * @retval -RZI_ERR_BUSY A join is in progress for a supported setting.
 * @retval -RZI_ERR_ISR Called from an ISR.
 *
 * @see rzi_lorawan_get_prejoin_result() for one-shot application at JOINED.
 * @note Thread context only.
 *       Class B and Class C require the matching capability bit.
 */
__must_check int rzi_lorawan_set_class(enum rzi_lorawan_class device_class);

/**
 * @brief Query whether stack 0 has an active network session.
 *
 * The backend can report true while the service is still applying prejoin
 * settings. Wait for RZI_LORAWAN_EVENT_JOINED before the first uplink.
 *
 * @param[out] joined Set to true when the stack is joined.
 *
 * @retval 0 State returned.
 * @retval -RZI_ERR_INVALID joined is NULL.
 * @retval -RZI_ERR_NOT_READY The service or backend is not ready.
 * @retval -RZI_ERR_IO The backend operation failed.
 * @retval -RZI_ERR_ISR Called from an ISR.
 *
 * @note Thread context only.
 */
__must_check int rzi_lorawan_is_joined(bool *joined);

/**
 * @brief Return the optional packages compiled into the selected backend.
 *
 * @return Bitwise OR of values from enum rzi_lorawan_capability.
 */
uint32_t rzi_lorawan_get_capabilities(void);

/** @} */

/** @name MAC parameters
 *  @{
 */

/**
 * @brief Read the current modem region or the selected region before startup.
 *
 * @param[out] region Effective region, unchanged on error.
 *
 * @retval 0 Region copied.
 * @retval -RZI_ERR_NOT_READY Region setup or recovery is incomplete.
 * @retval -RZI_ERR_NOT_SUPPORTED No public region matches the modem value.
 * @retval -RZI_ERR_BUSY The modem is busy.
 * @retval -RZI_ERR_IO A storage or modem read failed.
 * @retval -RZI_ERR_INVALID region is NULL.
 * @retval -RZI_ERR_ISR Called from an ISR.
 *
 * @note Thread context only. May be called before rzi_init().
 */
__must_check int rzi_lorawan_get_region(enum rzi_lorawan_region *region);

/**
 * @brief Read the pending class before activation or the current session class.
 *
 * Backends with pre-join settings return the pending value, or Class A by
 * default, before and during join. Reading does not consume the setting.
 * After activation the backend reports the class. If the backend cannot
 * query it, RZI returns the last successfully applied class.
 *
 * @param[out] device_class Class on success.
 *
 * @retval 0 Class stored.
 * @retval -RZI_ERR_BUSY The modem is busy.
 * @retval -RZI_ERR_IO The class query failed.
 * @retval -RZI_ERR_INVALID device_class is NULL.
 * @retval -RZI_ERR_NOT_READY The service is not active.
 * @retval -RZI_ERR_ISR Called from an ISR.
 *
 * @note Thread context only.
 */
__must_check int rzi_lorawan_get_class(enum rzi_lorawan_class *device_class);

/**
 * @brief Read whether ADR is enabled.
 *
 * @param[out] enabled True when ADR is enabled.
 *
 * @retval 0 Value stored.
 * @retval -RZI_ERR_INVALID enabled is NULL.
 * @retval -RZI_ERR_NOT_READY The service is not active.
 * @retval -RZI_ERR_NOT_SUPPORTED The backend does not support network management.
 * @retval -RZI_ERR_ISR Called from an ISR.
 *
 * @note Thread context only.
 */
__must_check int rzi_lorawan_get_adr(bool *enabled);

/**
 * @brief Enable or disable ADR.
 *
 * @param enabled True to enable network-controlled ADR.
 *
 * @retval 0 Accepted for the next session before join, or applied to the active session.
 * @retval -RZI_ERR_NOT_READY The service is not active.
 * @retval -RZI_ERR_NOT_SUPPORTED The backend does not support network management.
 * @retval -RZI_ERR_BUSY A join is in progress for a supported setting.
 * @retval -RZI_ERR_ISR Called from an ISR.
 *
 * @see rzi_lorawan_get_prejoin_result() for one-shot application at JOINED.
 * @note Thread context only.
 */
__must_check int rzi_lorawan_set_adr(bool enabled);

/**
 * @brief Read the current uplink data rate.
 *
 * @param[out] data_rate Stored data-rate index.
 *
 * @retval 0 Value stored.
 * @retval -RZI_ERR_INVALID data_rate is NULL.
 * @retval -RZI_ERR_NOT_READY The service is not active.
 * @retval -RZI_ERR_NOT_SUPPORTED The backend does not support this query.
 * @retval -RZI_ERR_ISR Called from an ISR.
 *
 * @note Thread context only.
 */
__must_check int rzi_lorawan_get_data_rate(enum rzi_lorawan_data_rate *data_rate);

/**
 * @brief Set the uplink data rate used when ADR is off.
 *
 * @param data_rate Uplink data-rate index legal for the current region.
 *
 * @retval 0 Accepted for the next session before join, or applied to the active session.
 * @retval -RZI_ERR_INVALID The data-rate value is invalid.
 * @retval -RZI_ERR_NOT_READY The service is not active.
 * @retval -RZI_ERR_NOT_SUPPORTED The backend does not support this setting.
 * @retval -RZI_ERR_BUSY A join is in progress for a supported setting.
 * @retval -RZI_ERR_ISR Called from an ISR.
 *
 * @see rzi_lorawan_get_prejoin_result() for one-shot application at JOINED.
 * @note Thread context only.
 */
__must_check int rzi_lorawan_set_data_rate(enum rzi_lorawan_data_rate data_rate);

/**
 * @brief Read the next transmit power in LBM format.
 *
 * @param[out] tx_power Raw LBM byte. Cast to int8_t for signed dBm.
 *
 * @retval 0 Value stored.
 * @retval -RZI_ERR_INVALID tx_power is NULL.
 * @retval -RZI_ERR_NOT_READY The service is not active.
 * @retval -RZI_ERR_NOT_SUPPORTED The backend does not support this query.
 * @retval -RZI_ERR_ISR Called from an ISR.
 *
 * @note Thread context only.
 */
__must_check int rzi_lorawan_get_tx_power(uint8_t *tx_power);

/**
 * @brief Set the LoRaWAN transmit-power index.
 *
 * @param tx_power Power index in the range 0 through 15.
 *
 * @retval 0 Setting applied.
 * @retval -RZI_ERR_INVALID tx_power is out of range.
 * @retval -RZI_ERR_NOT_READY The service is not active.
 * @retval -RZI_ERR_NOT_SUPPORTED The backend does not support this setting.
 * @retval -RZI_ERR_ISR Called from an ISR.
 *
 * @note Thread context only.
 * @note Reserved for RUI3 compatibility. Every current backend returns
 *       -RZI_ERR_NOT_SUPPORTED: LoRa Basics Modem takes this parameter from
 *       the regional parameters and network MAC commands.
 */
__must_check int rzi_lorawan_set_tx_power(uint8_t tx_power);

/**
 * @brief Read whether duty-cycle limiting is enabled.
 *
 * @param[out] enabled True when duty-cycle limiting is enabled.
 *
 * @retval 0 Value stored.
 * @retval -RZI_ERR_INVALID enabled is NULL.
 * @retval -RZI_ERR_NOT_READY The service is not active.
 * @retval -RZI_ERR_NOT_SUPPORTED The backend does not support this query.
 * @retval -RZI_ERR_ISR Called from an ISR.
 *
 * @note Thread context only. USP reads the modem state. A temporary internal
 *       suspension, such as during certification, is reported as disabled.
 */
__must_check int rzi_lorawan_get_duty_cycle(bool *enabled);

/**
 * @brief Enable or disable duty-cycle limiting.
 *
 * @param enabled True to enforce the regional duty cycle.
 *
 * @retval 0 Setting applied.
 * @retval -RZI_ERR_NOT_READY The service is not active, or the region has no
 *         duty-cycle bands yet so the limit cannot be enabled.
 * @retval -RZI_ERR_NOT_SUPPORTED The backend does not support this setting.
 * @retval -RZI_ERR_BUSY The modem is in test mode.
 * @retval -RZI_ERR_ISR Called from an ISR.
 *
 * @note Thread context only. USP can disable the limit before bands exist.
 *       Enabling waits until the regional bands are configured.
 */
__must_check int rzi_lorawan_set_duty_cycle(bool enabled);

/**
 * @brief Read RX1 delay in milliseconds.
 *
 * @param[out] delay_ms Stored delay.
 *
 * @retval 0 Value stored.
 * @retval -RZI_ERR_INVALID delay_ms is NULL.
 * @retval -RZI_ERR_NOT_READY The service is not active.
 * @retval -RZI_ERR_NOT_SUPPORTED The backend does not support this query.
 * @retval -RZI_ERR_ISR Called from an ISR.
 *
 * @note Thread context only.
 */
__must_check int rzi_lorawan_get_rx1_delay(uint32_t *delay_ms);

/**
 * @brief Set RX1 delay in milliseconds.
 *
 * @param delay_ms Receive-window delay.
 *
 * @retval 0 Setting applied.
 * @retval -RZI_ERR_INVALID delay_ms is zero.
 * @retval -RZI_ERR_NOT_READY The service is not active.
 * @retval -RZI_ERR_NOT_SUPPORTED The backend does not support this setting.
 * @retval -RZI_ERR_ISR Called from an ISR.
 *
 * @note Thread context only.
 * @note Reserved for RUI3 compatibility. Every current backend returns
 *       -RZI_ERR_NOT_SUPPORTED: LoRa Basics Modem takes this parameter from
 *       the regional parameters and network MAC commands.
 */
__must_check int rzi_lorawan_set_rx1_delay(uint32_t delay_ms);

/**
 * @brief Read RX2 delay in milliseconds.
 *
 * @param[out] delay_ms Stored delay.
 *
 * @retval 0 Value stored.
 * @retval -RZI_ERR_INVALID delay_ms is NULL.
 * @retval -RZI_ERR_NOT_READY The service is not active.
 * @retval -RZI_ERR_NOT_SUPPORTED The backend does not support this query.
 * @retval -RZI_ERR_ISR Called from an ISR.
 *
 * @note Thread context only.
 */
__must_check int rzi_lorawan_get_rx2_delay(uint32_t *delay_ms);

/**
 * @brief Set RX2 delay in milliseconds.
 *
 * @param delay_ms Receive-window delay.
 *
 * @retval 0 Setting applied.
 * @retval -RZI_ERR_INVALID delay_ms is zero.
 * @retval -RZI_ERR_NOT_READY The service is not active.
 * @retval -RZI_ERR_NOT_SUPPORTED The backend does not support this setting.
 * @retval -RZI_ERR_ISR Called from an ISR.
 *
 * @note Thread context only.
 * @note Reserved for RUI3 compatibility. Every current backend returns
 *       -RZI_ERR_NOT_SUPPORTED: LoRa Basics Modem takes this parameter from
 *       the regional parameters and network MAC commands.
 */
__must_check int rzi_lorawan_set_rx2_delay(uint32_t delay_ms);

/**
 * @brief Read the RX2 data rate.
 *
 * @param[out] data_rate Stored data-rate index.
 *
 * @retval 0 Value stored.
 * @retval -RZI_ERR_INVALID data_rate is NULL.
 * @retval -RZI_ERR_NOT_READY The service is not active.
 * @retval -RZI_ERR_NOT_SUPPORTED The backend does not support this query.
 * @retval -RZI_ERR_ISR Called from an ISR.
 *
 * @note Thread context only.
 */
__must_check int rzi_lorawan_get_rx2_data_rate(enum rzi_lorawan_data_rate *data_rate);

/**
 * @brief Set the RX2 data rate.
 *
 * @param data_rate RX2 data-rate index legal for the current region.
 *
 * @retval 0 Setting applied.
 * @retval -RZI_ERR_INVALID The data-rate value is invalid.
 * @retval -RZI_ERR_NOT_READY The service is not active.
 * @retval -RZI_ERR_NOT_SUPPORTED The backend does not support this setting.
 * @retval -RZI_ERR_ISR Called from an ISR.
 *
 * @note Thread context only.
 */
__must_check int rzi_lorawan_set_rx2_data_rate(enum rzi_lorawan_data_rate data_rate);

/**
 * @brief Read the RX2 frequency in hertz.
 *
 * @param[out] frequency_hz Stored frequency.
 *
 * @retval 0 Value stored.
 * @retval -RZI_ERR_INVALID frequency_hz is NULL.
 * @retval -RZI_ERR_NOT_READY The service is not active.
 * @retval -RZI_ERR_NOT_SUPPORTED The backend does not support this query.
 * @retval -RZI_ERR_ISR Called from an ISR.
 *
 * @note Thread context only.
 */
__must_check int rzi_lorawan_get_rx2_frequency(uint32_t *frequency_hz);

/**
 * @brief Set the RX2 frequency in hertz.
 *
 * @param frequency_hz RX2 frequency.
 *
 * @retval 0 Setting applied.
 * @retval -RZI_ERR_INVALID frequency_hz is zero.
 * @retval -RZI_ERR_NOT_READY The service is not active.
 * @retval -RZI_ERR_NOT_SUPPORTED The backend does not support this setting.
 * @retval -RZI_ERR_ISR Called from an ISR.
 *
 * @note Thread context only.
 * @note Reserved for RUI3 compatibility. Every current backend returns
 *       -RZI_ERR_NOT_SUPPORTED: LoRa Basics Modem takes this parameter from
 *       the regional parameters and network MAC commands.
 */
__must_check int rzi_lorawan_set_rx2_frequency(uint32_t frequency_hz);

/**
 * @brief Read Join-Accept delay 1 in milliseconds.
 *
 * @param[out] delay_ms Stored delay.
 *
 * @retval 0 Value stored.
 * @retval -RZI_ERR_INVALID delay_ms is NULL.
 * @retval -RZI_ERR_NOT_READY The service is not active.
 * @retval -RZI_ERR_NOT_SUPPORTED The backend does not support this query.
 * @retval -RZI_ERR_ISR Called from an ISR.
 *
 * @note Thread context only.
 */
__must_check int rzi_lorawan_get_join_accept_delay1(uint32_t *delay_ms);

/**
 * @brief Set Join-Accept delay 1 in milliseconds.
 *
 * @param delay_ms Join-accept window delay.
 *
 * @retval 0 Setting applied.
 * @retval -RZI_ERR_INVALID delay_ms is zero.
 * @retval -RZI_ERR_NOT_READY The service is not active.
 * @retval -RZI_ERR_NOT_SUPPORTED The backend does not support this setting.
 * @retval -RZI_ERR_ISR Called from an ISR.
 *
 * @note Thread context only.
 * @note Reserved for RUI3 compatibility. Every current backend returns
 *       -RZI_ERR_NOT_SUPPORTED: LoRa Basics Modem takes this parameter from
 *       the regional parameters and network MAC commands.
 */
__must_check int rzi_lorawan_set_join_accept_delay1(uint32_t delay_ms);

/**
 * @brief Read Join-Accept delay 2 in milliseconds.
 *
 * @param[out] delay_ms Stored delay.
 *
 * @retval 0 Value stored.
 * @retval -RZI_ERR_INVALID delay_ms is NULL.
 * @retval -RZI_ERR_NOT_READY The service is not active.
 * @retval -RZI_ERR_NOT_SUPPORTED The backend does not support this query.
 * @retval -RZI_ERR_ISR Called from an ISR.
 *
 * @note Thread context only.
 */
__must_check int rzi_lorawan_get_join_accept_delay2(uint32_t *delay_ms);

/**
 * @brief Set Join-Accept delay 2 in milliseconds.
 *
 * @param delay_ms Join-accept window delay.
 *
 * @retval 0 Setting applied.
 * @retval -RZI_ERR_INVALID delay_ms is zero.
 * @retval -RZI_ERR_NOT_READY The service is not active.
 * @retval -RZI_ERR_NOT_SUPPORTED The backend does not support this setting.
 * @retval -RZI_ERR_ISR Called from an ISR.
 *
 * @note Thread context only.
 * @note Reserved for RUI3 compatibility. Every current backend returns
 *       -RZI_ERR_NOT_SUPPORTED: LoRa Basics Modem takes this parameter from
 *       the regional parameters and network MAC commands.
 */
__must_check int rzi_lorawan_set_join_accept_delay2(uint32_t delay_ms);

/**
 * @brief Read whether public-network sync words are used.
 *
 * @param[out] enabled True for public network mode.
 *
 * @retval 0 Value stored.
 * @retval -RZI_ERR_INVALID enabled is NULL.
 * @retval -RZI_ERR_NOT_READY The service is not active.
 * @retval -RZI_ERR_NOT_SUPPORTED The backend does not support this query.
 * @retval -RZI_ERR_ISR Called from an ISR.
 *
 * @note Thread context only.
 */
__must_check int rzi_lorawan_get_public_network(bool *enabled);

/**
 * @brief Select public or private network mode.
 *
 * A region change reapplies the saved network selection.
 * With CONFIG_RZI_STORAGE, a failed save triggers rollback. If rollback
 * fails, retry this setting before joining or sending.
 *
 * @param enabled True for public-network sync words.
 *
 * @retval 0 Applied and saved when storage is enabled.
 * @retval -RZI_ERR_BUSY The modem is busy.
 * @retval -RZI_ERR_IO Modem operation, save or rollback failed.
 * @retval -RZI_ERR_NOT_READY The service is not active.
 * @retval -RZI_ERR_NOT_SUPPORTED The backend does not support this setting.
 * @retval -RZI_ERR_ISR Called from an ISR.
 *
 * @note Thread context only.
 */
__must_check int rzi_lorawan_set_public_network(bool enabled);

/**
 * @brief Read whether LBT is enabled.
 *
 * @param[out] enabled True when listen-before-talk is enabled.
 *
 * @retval 0 Value stored.
 * @retval -RZI_ERR_INVALID enabled is NULL.
 * @retval -RZI_ERR_NOT_READY The service is not active.
 * @retval -RZI_ERR_NOT_SUPPORTED The backend does not support this query.
 * @retval -RZI_ERR_ISR Called from an ISR.
 *
 * @note Thread context only.
 */
__must_check int rzi_lorawan_get_lbt(bool *enabled);

/**
 * @brief Enable or disable LBT.
 *
 * Toggling LBT preserves the threshold, scan time and bandwidth.
 * With CONFIG_RZI_STORAGE, a failed save triggers rollback. If rollback
 * fails, retry this setting before joining or sending.
 *
 * @param enabled True to enable listen-before-talk.
 *
 * @retval 0 Applied and saved when storage is enabled.
 * @retval -RZI_ERR_BUSY The modem is busy.
 * @retval -RZI_ERR_IO Modem operation, save or rollback failed.
 * @retval -RZI_ERR_NOT_READY The service is not active.
 * @retval -RZI_ERR_NOT_SUPPORTED The backend does not support this setting.
 * @retval -RZI_ERR_ISR Called from an ISR.
 *
 * @note Thread context only.
 */
__must_check int rzi_lorawan_set_lbt(bool enabled);

/**
 * @brief Read the LBT RSSI threshold in dBm.
 *
 * @param[out] rssi_dbm Stored threshold.
 *
 * @retval 0 Value stored.
 * @retval -RZI_ERR_INVALID rssi_dbm is NULL.
 * @retval -RZI_ERR_NOT_READY The service is not active.
 * @retval -RZI_ERR_NOT_SUPPORTED The backend does not support this query.
 * @retval -RZI_ERR_ISR Called from an ISR.
 *
 * @note Thread context only.
 */
__must_check int rzi_lorawan_get_lbt_rssi(int16_t *rssi_dbm);

/**
 * @brief Set the LBT RSSI threshold in dBm.
 *
 * Preserves the scan time and bandwidth.
 * With CONFIG_RZI_STORAGE, a failed save triggers rollback. If rollback
 * fails, retry this setting before joining or sending.
 *
 * @param rssi_dbm Threshold used while listening.
 *
 * @retval 0 Applied and saved when storage is enabled.
 * @retval -RZI_ERR_BUSY The modem is busy.
 * @retval -RZI_ERR_IO Modem operation, save or rollback failed.
 * @retval -RZI_ERR_NOT_READY The service is not active.
 * @retval -RZI_ERR_NOT_SUPPORTED The backend does not support this setting.
 * @retval -RZI_ERR_ISR Called from an ISR.
 *
 * @note Thread context only.
 */
__must_check int rzi_lorawan_set_lbt_rssi(int16_t rssi_dbm);

/**
 * @brief Read the LBT listen duration in milliseconds.
 *
 * @param[out] time_ms Stored duration.
 *
 * @retval 0 Value stored.
 * @retval -RZI_ERR_INVALID time_ms is NULL.
 * @retval -RZI_ERR_NOT_READY The service is not active.
 * @retval -RZI_ERR_NOT_SUPPORTED The backend does not support this query.
 * @retval -RZI_ERR_ISR Called from an ISR.
 *
 * @note Thread context only.
 */
__must_check int rzi_lorawan_get_lbt_scan_time(uint32_t *time_ms);

/**
 * @brief Set the LBT listen duration in milliseconds.
 *
 * Preserves the threshold and bandwidth.
 * With CONFIG_RZI_STORAGE, a failed save triggers rollback. If rollback
 * fails, retry this setting before joining or sending.
 *
 * @param time_ms Listen duration.
 *
 * @retval 0 Applied and saved when storage is enabled.
 * @retval -RZI_ERR_BUSY The modem is busy.
 * @retval -RZI_ERR_IO Modem operation, save or rollback failed.
 * @retval -RZI_ERR_INVALID time_ms is zero.
 * @retval -RZI_ERR_NOT_READY The service is not active.
 * @retval -RZI_ERR_NOT_SUPPORTED The backend does not support this setting.
 * @retval -RZI_ERR_ISR Called from an ISR.
 *
 * @note Thread context only.
 */
__must_check int rzi_lorawan_set_lbt_scan_time(uint32_t time_ms);

/** @} */

/** @name Link control
 *
 * Uplink-strategy controls modeled on LoRa Basics Modem. Every function
 * returns -RZI_ERR_NOT_SUPPORTED when the backend lacks the control.
 *  @{
 */

/**
 * Number of slots in a custom ADR or join data-rate distribution. Each slot
 * holds a data rate (0 through 15); the stack picks the data rate of each
 * frame from the slots, so a data rate's share is the number of slots holding
 * it. Slots holding a data rate illegal for the region are ignored.
 */
#define RZI_LORAWAN_DR_DISTRIBUTION_LENGTH 16U

/** Bit positions used by the pre-join settings result. */
enum rzi_lorawan_prejoin_setting {
	RZI_LORAWAN_PREJOIN_ADR,                   /**< ADR switch. */
	RZI_LORAWAN_PREJOIN_ADR_PROFILE,           /**< ADR profile. */
	RZI_LORAWAN_PREJOIN_DATA_RATE,             /**< Fixed uplink data rate. */
	RZI_LORAWAN_PREJOIN_NB_TRANS,              /**< Unconfirmed transmissions. */
	RZI_LORAWAN_PREJOIN_CLASS,                 /**< Device class. */
	RZI_LORAWAN_PREJOIN_PING_SLOT_PERIODICITY, /**< Class B ping period. */
	RZI_LORAWAN_PREJOIN_SETTING_COUNT,         /**< Number of settings. */
};

/** Results of applying the one-shot settings to the current session. */
struct rzi_lorawan_prejoin_result {
	uint32_t requested; /**< Settings selected before joining. */
	uint32_t attempted; /**< Settings whose backend setter was called. */
	int errors[RZI_LORAWAN_PREJOIN_SETTING_COUNT]; /**< Per requested bit: zero or RZI error. */
};

/**
 * @brief Copy the result of applying the current session's pre-join settings.
 * @param result Output copy, preserved on error. May be read in the JOINED callback.
 * @return Zero on success, or a negative RZI error.
 * @retval -RZI_ERR_NO_DATA No batch was consumed for this session.
 * @retval -RZI_ERR_NOT_SUPPORTED Backend does not stage pre-join settings.
 * @retval -RZI_ERR_NOT_READY Service is not ready.
 * @retval -RZI_ERR_ISR Called from interrupt context.
 * @retval -RZI_ERR_INVALID Output is NULL.
 */
__must_check int rzi_lorawan_get_prejoin_result(struct rzi_lorawan_prejoin_result *result);

/** Uplink data-rate strategy. */
enum rzi_lorawan_adr_profile {
	/** The network controls data rate and NbTrans through ADR. */
	RZI_LORAWAN_ADR_NETWORK,
	/** Device-side strategy favoring range (low data rates). */
	RZI_LORAWAN_ADR_MOBILE_LONG_RANGE,
	/** Device-side strategy favoring battery life (high data rates). */
	RZI_LORAWAN_ADR_MOBILE_LOW_POWER,
	/** Device-side strategy from a user distribution. */
	RZI_LORAWAN_ADR_CUSTOM,
};

/** CSMA (channel activity detection before transmit) parameters. */
struct rzi_lorawan_csma_params {
	/** Channel changes allowed before giving up on a busy channel. */
	uint8_t max_channel_changes;
	/** Back off on the same channel before changing channel. */
	bool backoff_enabled;
	/** Maximum number of back-offs per channel. */
	uint8_t max_backoffs;
};

/**
 * @brief Read the uplink data-rate strategy.
 *
 * @param[out] profile Stored profile.
 *
 * @retval 0 Value stored.
 * @retval -RZI_ERR_INVALID profile is NULL.
 * @retval -RZI_ERR_NOT_READY The service is not active.
 * @retval -RZI_ERR_NOT_SUPPORTED The backend does not support ADR profiles.
 * @retval -RZI_ERR_ISR Called from an ISR.
 *
 * @note Thread context only.
 */
__must_check int rzi_lorawan_get_adr_profile(enum rzi_lorawan_adr_profile *profile);

/**
 * @brief Select the uplink data-rate strategy.
 *
 * @param profile Strategy to apply.
 * @param distribution For RZI_LORAWAN_ADR_CUSTOM, RZI_LORAWAN_DR_DISTRIBUTION_LENGTH
 *        data-rate slots as described there. Ignored for the other profiles
 *        and may be NULL.
 *
 * @retval 0 Accepted for the next session before join, or applied to the active session.
 * @retval -RZI_ERR_INVALID The profile is unknown, or CUSTOM has a NULL
 *         distribution or no slot legal for the region.
 * @retval -RZI_ERR_NOT_READY The service is not active.
 * @retval -RZI_ERR_NOT_SUPPORTED The backend does not support ADR profiles.
 * @retval -RZI_ERR_BUSY A join is in progress for a supported setting.
 * @retval -RZI_ERR_ISR Called from an ISR.
 *
 * @see rzi_lorawan_get_prejoin_result() for one-shot application at JOINED.
 * @note Thread context only. rzi_lorawan_set_adr() and
 *       rzi_lorawan_set_data_rate() select the network profile and a custom
 *       profile pinned to one data rate respectively.
 */
__must_check int rzi_lorawan_set_adr_profile(enum rzi_lorawan_adr_profile profile,
					     const uint8_t *distribution);

/**
 * @brief Read the number of transmissions of each unconfirmed uplink.
 *
 * @param[out] nb_trans Stored NbTrans, 1 through 15.
 *
 * @retval 0 Value stored.
 * @retval -RZI_ERR_INVALID nb_trans is NULL.
 * @retval -RZI_ERR_NOT_READY The service is not active.
 * @retval -RZI_ERR_NOT_SUPPORTED The backend does not support this query.
 * @retval -RZI_ERR_ISR Called from an ISR.
 *
 * @note Thread context only.
 */
__must_check int rzi_lorawan_get_nb_trans(uint8_t *nb_trans);

/**
 * @brief Set the number of transmissions of each unconfirmed uplink.
 *
 * @param nb_trans NbTrans, 1 through 15.
 *
 * @retval 0 Accepted for the next session before join, or applied to the active session.
 * @retval -RZI_ERR_INVALID nb_trans is out of range or the ADR profile is
 *         network-controlled, where the network owns NbTrans.
 * @retval -RZI_ERR_NOT_READY The service is not active.
 * @retval -RZI_ERR_NOT_SUPPORTED The backend does not support this setting.
 * @retval -RZI_ERR_BUSY A join is in progress for a supported setting.
 * @retval -RZI_ERR_ISR Called from an ISR.
 *
 * @see rzi_lorawan_get_prejoin_result() for one-shot application at JOINED.
 * @note Thread context only.
 */
__must_check int rzi_lorawan_set_nb_trans(uint8_t nb_trans);

/**
 * @brief Read the ADR back-off parameters.
 *
 * @param[out] limit ADR_ACK_LIMIT uplinks.
 * @param[out] delay ADR_ACK_DELAY uplinks.
 *
 * @retval 0 Values stored.
 * @retval -RZI_ERR_INVALID A pointer is NULL.
 * @retval -RZI_ERR_NOT_READY The service is not active.
 * @retval -RZI_ERR_NOT_SUPPORTED The backend does not support this query.
 * @retval -RZI_ERR_ISR Called from an ISR.
 *
 * @note Thread context only.
 */
__must_check int rzi_lorawan_get_adr_ack(uint8_t *limit, uint8_t *delay);

/**
 * @brief Set the ADR back-off parameters.
 *
 * @param limit ADR_ACK_LIMIT, 2 through 127 uplinks.
 * @param delay ADR_ACK_DELAY, 2 through 127 uplinks.
 *
 * @retval 0 Setting applied.
 * @retval -RZI_ERR_INVALID A value is out of range.
 * @retval -RZI_ERR_NOT_READY The service is not active.
 * @retval -RZI_ERR_NOT_SUPPORTED The backend does not support this setting.
 * @retval -RZI_ERR_ISR Called from an ISR.
 *
 * @note Thread context only.
 */
__must_check int rzi_lorawan_set_adr_ack(uint8_t limit, uint8_t delay);

/**
 * @brief Set the data-rate distribution used by join requests.
 *
 * @param distribution RZI_LORAWAN_DR_DISTRIBUTION_LENGTH data-rate slots, as
 *        for rzi_lorawan_set_adr_profile().
 *
 * @retval 0 Setting applied.
 * @retval -RZI_ERR_INVALID distribution is NULL or illegal for the region.
 * @retval -RZI_ERR_BUSY A join is in progress or a session is active.
 * @retval -RZI_ERR_NOT_READY The service is not active.
 * @retval -RZI_ERR_NOT_SUPPORTED The backend does not support this setting.
 * @retval -RZI_ERR_ISR Called from an ISR.
 *
 * @note Thread context only.
 */
__must_check int rzi_lorawan_set_join_data_rates(const uint8_t *distribution);

/**
 * @brief Read the regional duty-cycle budget.
 *
 * @param[out] time_ms Positive: transmit time still available. Negative:
 *             time to wait before the next uplink is allowed.
 *
 * @retval 0 Value stored.
 * @retval -RZI_ERR_INVALID time_ms is NULL.
 * @retval -RZI_ERR_NOT_READY The service is not active.
 * @retval -RZI_ERR_NOT_SUPPORTED The backend does not track duty cycle.
 * @retval -RZI_ERR_ISR Called from an ISR.
 *
 * @note Thread context only. RZI_LORAWAN_EVENT_REGIONAL_DUTY_CYCLE reports changes.
 */
__must_check int rzi_lorawan_get_duty_cycle_status(int32_t *time_ms);

/**
 * @brief Read whether CSMA is enabled.
 *
 * @param[out] enabled True when CSMA is enabled.
 *
 * @retval 0 Value stored.
 * @retval -RZI_ERR_INVALID enabled is NULL.
 * @retval -RZI_ERR_NOT_READY The service is not active.
 * @retval -RZI_ERR_NOT_SUPPORTED The backend or build lacks CSMA.
 * @retval -RZI_ERR_ISR Called from an ISR.
 *
 * @note Thread context only.
 */
__must_check int rzi_lorawan_get_csma(bool *enabled);

/**
 * @brief Enable or disable CSMA.
 *
 * Toggling CSMA preserves the separately configured parameters.
 * With CONFIG_RZI_STORAGE, a failed save triggers rollback. If rollback
 * fails, retry this setting before joining or sending.
 *
 * @param enabled True to run channel activity detection before each uplink.
 *
 * @retval 0 Applied and saved when storage is enabled.
 * @retval -RZI_ERR_BUSY The modem is busy.
 * @retval -RZI_ERR_IO Modem operation, save or rollback failed.
 * @retval -RZI_ERR_NOT_READY The service is not active.
 * @retval -RZI_ERR_NOT_SUPPORTED The backend or build lacks CSMA.
 * @retval -RZI_ERR_ISR Called from an ISR.
 *
 * @note Thread context only.
 */
__must_check int rzi_lorawan_set_csma(bool enabled);

/**
 * @brief Read the CSMA parameters.
 *
 * @param[out] params Stored parameters.
 *
 * @retval 0 Values stored.
 * @retval -RZI_ERR_INVALID params is NULL.
 * @retval -RZI_ERR_NOT_READY The service is not active.
 * @retval -RZI_ERR_NOT_SUPPORTED The backend or build lacks CSMA.
 * @retval -RZI_ERR_ISR Called from an ISR.
 *
 * @note Thread context only.
 */
__must_check int rzi_lorawan_get_csma_params(struct rzi_lorawan_csma_params *params);

/**
 * @brief Set the CSMA parameters.
 *
 * Both counts must be 1 to 6, even with backoff disabled.
 * With CONFIG_RZI_STORAGE, a failed save triggers rollback. If rollback
 * fails, retry this setting before joining or sending.
 *
 * @param params Parameters to apply.
 *
 * @retval 0 Applied and saved when storage is enabled.
 * @retval -RZI_ERR_BUSY The modem is busy.
 * @retval -RZI_ERR_IO Modem operation, save or rollback failed.
 * @retval -RZI_ERR_INVALID params is NULL or out of range.
 * @retval -RZI_ERR_NOT_READY The service is not active.
 * @retval -RZI_ERR_NOT_SUPPORTED The backend or build lacks CSMA.
 * @retval -RZI_ERR_ISR Called from an ISR.
 *
 * @note Thread context only.
 */
__must_check int rzi_lorawan_set_csma_params(const struct rzi_lorawan_csma_params *params);

/**
 * @brief Read the number of uplinks sent since the last downlink.
 *
 * @param[out] count Stored counter.
 *
 * @retval 0 Value stored.
 * @retval -RZI_ERR_INVALID count is NULL.
 * @retval -RZI_ERR_NOT_READY The service is not active.
 * @retval -RZI_ERR_NOT_SUPPORTED The backend does not track this counter.
 * @retval -RZI_ERR_ISR Called from an ISR.
 *
 * @note Thread context only.
 */
__must_check int rzi_lorawan_get_lost_connection_count(uint16_t *count);

/**
 * @brief Read the number of unanswered uplinks that raises
 *        RZI_LORAWAN_EVENT_NO_DOWNLINK_THRESHOLD with
 * RZI_LORAWAN_EVENT_NO_RX_THRESHOLD_USER_THRESHOLD.
 *
 * @param[out] uplinks Stored threshold; zero means disabled.
 *
 * @retval 0 Value stored.
 * @retval -RZI_ERR_INVALID uplinks is NULL.
 * @retval -RZI_ERR_NOT_READY The service is not active.
 * @retval -RZI_ERR_NOT_SUPPORTED The backend does not support this setting.
 * @retval -RZI_ERR_ISR Called from an ISR.
 *
 * @note Thread context only.
 */
__must_check int rzi_lorawan_get_no_downlink_threshold(uint16_t *uplinks);

/**
 * @brief Set the number of unanswered uplinks that raises
 *        RZI_LORAWAN_EVENT_NO_DOWNLINK_THRESHOLD with
 * RZI_LORAWAN_EVENT_NO_RX_THRESHOLD_USER_THRESHOLD.
 *
 * @param uplinks Threshold; zero disables the event.
 *
 * @retval 0 Setting applied.
 * @retval -RZI_ERR_NOT_READY The service is not active.
 * @retval -RZI_ERR_NOT_SUPPORTED The backend does not support this setting.
 * @retval -RZI_ERR_ISR Called from an ISR.
 *
 * @note Thread context only.
 */
__must_check int rzi_lorawan_set_no_downlink_threshold(uint16_t uplinks);

/**
 * @brief Read the crystal error compensated in receive windows.
 *
 * @param[out] ppm Stored error in parts per million.
 *
 * @retval 0 Value stored.
 * @retval -RZI_ERR_INVALID ppm is NULL.
 * @retval -RZI_ERR_NOT_READY The service is not active.
 * @retval -RZI_ERR_NOT_SUPPORTED The backend does not support this query.
 * @retval -RZI_ERR_ISR Called from an ISR.
 *
 * @note Thread context only.
 */
__must_check int rzi_lorawan_get_crystal_error(uint32_t *ppm);

/**
 * @brief Set the crystal error compensated in receive windows.
 *
 * @param ppm Error in parts per million.
 *
 * @retval 0 Setting applied.
 * @retval -RZI_ERR_NOT_READY The service is not active.
 * @retval -RZI_ERR_NOT_SUPPORTED The backend does not support this setting.
 * @retval -RZI_ERR_ISR Called from an ISR.
 *
 * @note Thread context only.
 */
__must_check int rzi_lorawan_set_crystal_error(uint32_t ppm);

/**
 * @brief Request an uplink without application payload.
 *
 * Use it to flush MAC answers or open receive windows. Completion is reported
 * as RZI_LORAWAN_EVENT_TXDONE, like rzi_lorawan_send().
 *
 * @param with_port Include FPort; false sends a frame with no FPort.
 * @param port FPort, 1 through 223, used when with_port is true.
 * @param type Unconfirmed or confirmed uplink.
 *
 * @retval 0 Request accepted.
 * @retval -RZI_ERR_INVALID port or type is invalid.
 * @retval -RZI_ERR_NOT_JOINED No network session is active.
 * @retval -RZI_ERR_BUSY Another uplink is outstanding.
 * @retval -RZI_ERR_NOT_READY The service is not active.
 * @retval -RZI_ERR_NOT_SUPPORTED The backend does not support empty uplinks.
 * @retval -RZI_ERR_ISR Called from an ISR.
 *
 * @note Thread context only.
 */
__must_check int rzi_lorawan_send_empty(bool with_port, uint8_t port,
					enum rzi_lorawan_message_type type);

/** @} */

/** @name Channels
 *
 * US915 and AU915 only. Bit n of word n / 16 is uplink channel n: channels
 * 0-63 are the 125 kHz channels and 64-71 the 500 kHz channels. The core
 * stores one channel mask, persists it with the credentials, and hands it to
 * the backend at the next join; sub-band and fixed-channel calls are views of
 * it. A channel mask from the network (LinkADRReq) replaces it until the next
 * join. Other regions, including CN470, return -RZI_ERR_NOT_SUPPORTED.
 *  @{
 */

/**
 * @brief Read the channel mask used at the next join.
 *
 * @param[out] mask Buffer of at least 5 words; extra words are cleared.
 * @param words Number of 16-bit words in mask.
 *
 * @retval 0 Mask copied; every channel is set when no mask is stored.
 * @retval -RZI_ERR_INVALID mask is NULL or words is less than 5.
 * @retval -RZI_ERR_NOT_SUPPORTED The region or backend does not support channel masks.
 * @retval -RZI_ERR_ISR Called from an ISR.
 *
 * @note Thread context only. Works before rzi_init().
 */
__must_check int rzi_lorawan_get_channel_mask(uint16_t *mask, size_t words);

/**
 * @brief Store the channel mask used from the next join on.
 *
 * A mask with every channel set removes the restriction.
 *
 * @param mask Channel-mask words copied before return.
 * @param words Number of 16-bit words in mask, 5 or 6.
 *
 * @retval 0 Mask stored.
 * @retval -RZI_ERR_INVALID mask is NULL, words is out of range, no channel
 *         is set, or a channel above 71 is set.
 * @retval -RZI_ERR_BUSY A join sequence is running.
 * @retval -RZI_ERR_NOT_SUPPORTED The region or backend does not support channel masks.
 * @retval -RZI_ERR_ISR Called from an ISR.
 *
 * @note Thread context only. Works before rzi_init().
 */
__must_check int rzi_lorawan_set_channel_mask(const uint16_t *mask, size_t words);

/**
 * @brief Read the LoRaWAN frequency sub-band (FSB) of the stored mask.
 *
 * @param[out] sub_band 0 when every channel is enabled, or 1 through 8.
 *
 * @retval 0 Value stored.
 * @retval -RZI_ERR_INVALID sub_band is NULL.
 * @retval -RZI_ERR_NO_DATA The mask is not exactly one sub-band.
 * @retval -RZI_ERR_NOT_SUPPORTED The region or backend does not support channel masks.
 * @retval -RZI_ERR_ISR Called from an ISR.
 *
 * @note Thread context only.
 */
__must_check int rzi_lorawan_get_sub_band(uint8_t *sub_band);

/**
 * @brief Select a LoRaWAN frequency sub-band (FSB).
 *
 * Sub-band n enables 125 kHz channels 8(n-1) to 8(n-1)+7 and 500 kHz
 * channel 63+n. RUI3 AT+CHE uses blocks without the 500 kHz channel; the AT
 * layer builds those masks with @ref rzi_lorawan_set_channel_mask.
 *
 * @param sub_band 0 for all channels, or 1 through 8.
 *
 * @retval 0 Setting stored.
 * @retval -RZI_ERR_INVALID sub_band is greater than 8.
 * @retval -RZI_ERR_BUSY A join sequence is running.
 * @retval -RZI_ERR_NOT_SUPPORTED The region or backend does not support channel masks.
 * @retval -RZI_ERR_ISR Called from an ISR.
 *
 * @note Thread context only.
 */
__must_check int rzi_lorawan_set_sub_band(uint8_t sub_band);

/**
 * @brief Read the fixed uplink channel in hertz.
 *
 * @param[out] frequency_hz Frequency of the only enabled channel, or zero
 *             when more than one channel is enabled.
 *
 * @retval 0 Value stored.
 * @retval -RZI_ERR_INVALID frequency_hz is NULL.
 * @retval -RZI_ERR_NOT_SUPPORTED The region or backend does not support channel masks.
 * @retval -RZI_ERR_ISR Called from an ISR.
 *
 * @note Thread context only.
 */
__must_check int rzi_lorawan_get_fixed_channel(uint32_t *frequency_hz);

/**
 * @brief Restrict uplinks to one channel.
 *
 * US915: 902.3 MHz + 200 kHz * n (n = 0-63) and 903.0 MHz + 1.6 MHz * (n - 64).
 * AU915: 915.2 MHz + 200 kHz * n and 915.9 MHz + 1.6 MHz * (n - 64).
 *
 * @param frequency_hz Channel frequency, or zero to enable every channel.
 *
 * @retval 0 Setting stored.
 * @retval -RZI_ERR_INVALID The frequency is not a regional uplink channel.
 * @retval -RZI_ERR_BUSY A join sequence is running.
 * @retval -RZI_ERR_NOT_SUPPORTED The region or backend does not support channel masks.
 * @retval -RZI_ERR_ISR Called from an ISR.
 *
 * @note Thread context only.
 */
__must_check int rzi_lorawan_set_fixed_channel(uint32_t frequency_hz);

/** @} */

/** @name Status
 *  @{
 */

/**
 * @brief Read RSSI of the last application downlink.
 *
 * @param[out] rssi_dbm Stored RSSI in dBm.
 *
 * @retval 0 Value stored.
 * @retval -RZI_ERR_INVALID rssi_dbm is NULL.
 * @retval -RZI_ERR_NO_DATA No downlink has been received.
 * @retval -RZI_ERR_ISR Called from an ISR.
 *
 * @note Thread context only.
 */
__must_check int rzi_lorawan_get_last_rssi(int16_t *rssi_dbm);

/**
 * @brief Read SNR of the last application downlink in whole dB.
 *
 * @param[out] snr_db SNR in dB, truncated toward zero.
 *
 * @retval 0 Value stored.
 * @retval -RZI_ERR_INVALID snr_db is NULL.
 * @retval -RZI_ERR_NO_DATA No downlink has been received.
 * @retval -RZI_ERR_ISR Called from an ISR.
 *
 * @note Thread context only.
 */
__must_check int rzi_lorawan_get_last_snr(int8_t *snr_db);

/**
 * @brief Return the LoRaWAN specification implemented by the selected backend.
 *
 * The USP backend includes the build-time LoRa Basics Modem version,
 * for example "LoRaWAN 1.0.4 (LBM 4.9.0)". The string is available even
 * in modem test mode. Other backends may report the specification alone.
 *
 * @param[out] version Pointer to a static NUL-terminated string.
 *
 * @retval 0 Pointer stored.
 * @retval -RZI_ERR_INVALID version is NULL.
 * @retval -RZI_ERR_NOT_SUPPORTED This backend does not report a version.
 * @retval -RZI_ERR_ISR Called from an ISR.
 *
 * @note Thread context only. Initialization is not required. After success,
 *       the pointer remains valid for the process lifetime.
 */
__must_check int rzi_lorawan_get_protocol_version(const char **version);

/**
 * @brief Read the active session NetID, falling back to the configured NetID.
 *
 * USP reads the 24-bit NetID from the accepted OTAA join. Before join and
 * during ABP it uses the configured fallback. Reads never persist the result.
 *
 * @param[out] net_id Destination for the 24-bit NetID.
 * @retval 0 Value copied.
 * @retval -RZI_ERR_INVALID net_id is NULL or stored data is invalid.
 * @retval -RZI_ERR_NO_DATA No active NetID or configured fallback is available.
 * @retval -RZI_ERR_BUSY The modem is busy.
 * @retval -RZI_ERR_IO The session status or stored setting could not be read.
 * @retval -RZI_ERR_ISR Called from an ISR.
 * @note Thread context only. Works before initialization. Storage errors propagate.
 */
__must_check int rzi_lorawan_get_net_id(uint32_t *net_id);

/**
 * @brief Read the current LBM DevNonce counter.
 *
 * @param[out] dev_nonce Unmodified counter, including 0xffff.
 *
 * @retval 0 Value stored.
 * @retval -RZI_ERR_INVALID dev_nonce is NULL.
 * @retval -RZI_ERR_NOT_READY The service is not active.
 * @retval -RZI_ERR_NOT_SUPPORTED The backend lacks a DevNonce query.
 * @retval -RZI_ERR_ISR Called from an ISR.
 *
 * @note Thread context only.
 */
__must_check int rzi_lorawan_get_dev_nonce(uint16_t *dev_nonce);

/**
 * @brief Query whether an uplink of size bytes can be sent now.
 *
 * @param size Payload length to test.
 *
 * @retval 0 The payload fits the current data rate.
 * @retval -RZI_ERR_TOO_LARGE The payload is too large.
 * @retval -RZI_ERR_NOT_READY The service is not active.
 * @retval -RZI_ERR_NOT_SUPPORTED The backend cannot report payload limits.
 * @retval -RZI_ERR_ISR Called from an ISR.
 *
 * @note Thread context only.
 */
__must_check int rzi_lorawan_query_tx_possible(size_t size);

/**
 * @brief Query whether startup or backend activity keeps the stack busy.
 *
 * Before startup the service reports false. Startup reports true. A running service
 * reports backend activity only. Wait for TXDONE to know when a previous
 * uplink result has been delivered.
 *
 * @param[out] busy Destination for the busy indication.
 *
 * @retval 0 Value stored.
 * @retval -RZI_ERR_INVALID busy is NULL.
 * @retval -RZI_ERR_ISR Called from an ISR.
 *
 * @note Thread context only.
 */
__must_check int rzi_lorawan_is_busy(bool *busy);

/** @} */

/** @name Class B
 *  @{
 */

/**
 * @brief Read Class B ping-slot periodicity.
 *
 * @param[out] periodicity Periodicity in the range 0 through 7.
 *
 * @retval 0 Value stored.
 * @retval -RZI_ERR_INVALID periodicity is NULL.
 * @retval -RZI_ERR_NOT_READY The service is not active.
 * @retval -RZI_ERR_NOT_SUPPORTED The backend does not support Class B.
 * @retval -RZI_ERR_ISR Called from an ISR.
 *
 * @note Thread context only.
 */
__must_check int rzi_lorawan_get_ping_slot_periodicity(uint8_t *periodicity);

/**
 * @brief Set Class B ping-slot periodicity.
 *
 * @param periodicity Periodicity in the range 0 through 7.
 *
 * @retval 0 Accepted for the next session before join, or applied to the active session.
 * @retval -RZI_ERR_INVALID periodicity is greater than 7.
 * @retval -RZI_ERR_NOT_READY The service is not active.
 * @retval -RZI_ERR_NOT_SUPPORTED The backend does not support Class B.
 * @retval -RZI_ERR_BUSY A join is in progress for a supported setting.
 * @retval -RZI_ERR_ISR Called from an ISR.
 *
 * @see rzi_lorawan_get_prejoin_result() for one-shot application at JOINED.
 * @note Thread context only.
 */
__must_check int rzi_lorawan_set_ping_slot_periodicity(uint8_t periodicity);

/**
 * @brief Read the Class B beacon frequency in hertz.
 *
 * @param[out] frequency_hz Override, fixed channel or next hopping channel.
 *
 * @retval 0 Value stored.
 * @retval -RZI_ERR_INVALID frequency_hz is NULL.
 * @retval -RZI_ERR_NOT_READY The service is not active.
 * @retval -RZI_ERR_NO_DATA Hopping requires a beacon epoch or synchronized clock.
 * @retval -RZI_ERR_NOT_SUPPORTED The backend does not support this query.
 * @retval -RZI_ERR_ISR Called from an ISR.
 *
 * @note Thread context only.
 */
__must_check int rzi_lorawan_get_beacon_frequency(uint32_t *frequency_hz);

/**
 * @brief Read the last beacon GPS time.
 *
 * @param[out] gps_time GPS seconds from the last beacon.
 *
 * @retval 0 Value stored.
 * @retval -RZI_ERR_INVALID gps_time is NULL.
 * @retval -RZI_ERR_NOT_READY The service is not active.
 * @retval -RZI_ERR_NO_DATA No valid beacon time in the current session.
 * @retval -RZI_ERR_NOT_SUPPORTED The backend does not support this query.
 * @retval -RZI_ERR_ISR Called from an ISR.
 *
 * @note Thread context only.
 */
__must_check int rzi_lorawan_get_beacon_time(uint32_t *gps_time);

/**
 * @brief Read the Class B beacon data rate.
 *
 * @param[out] data_rate Stored data-rate index.
 *
 * @retval 0 Value stored.
 * @retval -RZI_ERR_INVALID data_rate is NULL.
 * @retval -RZI_ERR_NOT_READY The service is not active.
 * @retval -RZI_ERR_NOT_SUPPORTED The backend does not support this query.
 * @retval -RZI_ERR_ISR Called from an ISR.
 *
 * @note Thread context only.
 */
__must_check int rzi_lorawan_get_beacon_data_rate(enum rzi_lorawan_data_rate *data_rate);

/**
 * @brief Read gateway information from the last Class B beacon.
 *
 * @param[out] gateway Raw 24-bit coordinates or network and gateway IDs.
 *
 * @retval 0 Value stored.
 * @retval -RZI_ERR_INVALID gateway is NULL.
 * @retval -RZI_ERR_NOT_READY The service is not active.
 * @retval -RZI_ERR_NO_DATA Missing, corrupt or unknown gateway fields.
 * @retval -RZI_ERR_NOT_SUPPORTED The backend does not support this query.
 * @retval -RZI_ERR_ISR Called from an ISR.
 *
 * @note Thread context only.
 */
__must_check int rzi_lorawan_get_beacon_gateway(struct rzi_lorawan_beacon_gateway *gateway);

/**
 * @brief Read the Class B state.
 *
 * USP reports IDLE until the modem confirms Class B is ready.
 *
 * @param[out] state Stored Class B state.
 *
 * @retval 0 Value stored.
 * @retval -RZI_ERR_INVALID state is NULL.
 * @retval -RZI_ERR_NOT_READY The service is not active.
 * @retval -RZI_ERR_NOT_SUPPORTED The backend does not support Class B.
 * @retval -RZI_ERR_ISR Called from an ISR.
 *
 * @note Thread context only.
 */
__must_check int rzi_lorawan_get_class_b_state(enum rzi_lorawan_class_b_state *state);

/**
 * @brief Stop Class B and return to Class A.
 *
 * @retval 0 Class B stopped.
 * @retval -RZI_ERR_NOT_READY The service is not active.
 * @retval -RZI_ERR_NOT_SUPPORTED The backend does not support Class B.
 * @retval -RZI_ERR_ISR Called from an ISR.
 *
 * @note Thread context only.
 */
__must_check int rzi_lorawan_stop_class_b(void);

/** @} */

/** @} */

#ifdef __cplusplus
}
#endif
#endif
