/* SPDX-FileCopyrightText: Copyright (c) 2026 RAKwireless */
/* SPDX-License-Identifier: Apache-2.0 */
/**
 * @file
 * @brief Internal backend contract for the RZI LoRaWAN service.
 */
#ifndef RZI_LORAWAN_BACKEND_H
#define RZI_LORAWAN_BACKEND_H

#include "../lorawan_priv.h"

#include "ops/lorawan_certification_ops.h"
#include "ops/lorawan_class_b_ops.h"
#include "ops/lorawan_credentials_ops.h"
#include "ops/lorawan_fuota_ops.h"
#include "ops/lorawan_mac_ops.h"
#include "ops/lorawan_multicast_ops.h"
#include "ops/lorawan_network_ops.h"
#include "ops/lorawan_session_ops.h"

/* Internal phases distinguish an idle service from an in-flight join. */
enum rzi_lorawan_phase {
	RZI_LORAWAN_PHASE_STOPPED,
	RZI_LORAWAN_PHASE_STARTING,
	RZI_LORAWAN_PHASE_READY,
	RZI_LORAWAN_PHASE_JOINING,
	RZI_LORAWAN_PHASE_JOINED,
};

/** Selects a public event or an internal-only notification. */
enum rzi_lorawan_backend_event_kind {
	RZI_LORAWAN_BACKEND_PUBLIC,
	RZI_LORAWAN_BACKEND_STATE_CHANGED,
	RZI_LORAWAN_BACKEND_FUOTA,
};

/** FUOTA session kind carried by RZI_LORAWAN_BACKEND_FUOTA. */
enum rzi_lorawan_backend_fuota_kind {
	/** Application-layer or MAC time has been synchronized. */
	RZI_LORAWAN_BACKEND_FUOTA_CLOCK_SYNCED,
	RZI_LORAWAN_BACKEND_FUOTA_MAC_TIME_SYNCED,
	/** A multicast fragment session has started. */
	RZI_LORAWAN_BACKEND_FUOTA_SESSION_STARTED,
	/** A multicast session has ended. */
	RZI_LORAWAN_BACKEND_FUOTA_SESSION_ENDED,
	/** Fragment reconstruction finished. */
	RZI_LORAWAN_BACKEND_FUOTA_TRANSFER_DONE,
	/** Firmware Management Package requested a reboot. */
	RZI_LORAWAN_BACKEND_FUOTA_REBOOT_REQUESTED,
	/** A FragSessionSetup was accepted and the decoder was started. */
	RZI_LORAWAN_BACKEND_FUOTA_SETUP_ACCEPTED,
	/** Class captured when a Class C window was accepted, before it starts. */
	RZI_LORAWAN_BACKEND_FUOTA_CLASS_CAPTURED,
	/** A fragmentation StatusAns or DeleteAns finished local transmission. */
	RZI_LORAWAN_BACKEND_FUOTA_CONTROL_DONE,
	/** Post-window work for a service without an application worker. */
	RZI_LORAWAN_BACKEND_FUOTA_EXCHANGE_DUE,
};

/** Public notification and the private details used by the dispatcher. */
struct rzi_lorawan_backend_notification {
	struct rzi_lorawan_event event;
	/** Service-owned generation for JOINED and JOINFAIL. */
	uint32_t join_generation;
};

struct rzi_lorawan_backend_fuota_event {
	enum rzi_lorawan_backend_fuota_kind kind;
	bool successful;
	uint32_t image_size;
	/** Fragmentation generation. Zero means the event has none. */
	uint32_t generation;
	/** Class before a Class C window, for CLASS_CAPTURED. */
	enum rzi_lorawan_class original_class;
	/** Multicast group accepted for CLASS_CAPTURED. */
	uint8_t multicast_group;
	/** CONTROL_DONE bits: bit0 StatusAns, bit1 DeleteAns. */
	uint8_t control;
	/** Accepted setup identity, for SETUP_ACCEPTED. */
	uint32_t descriptor;
	uint16_t frag_nb;
	uint8_t frag_size;
	uint8_t padding;
	uint8_t frag_index;
	uint8_t mc_group_bit_mask;
	uint8_t frag_algo;
	uint8_t block_ack_delay;
};

/**
 * @brief Value-copied event passed from a backend to the service.
 *
 * Select the payload member with kind.
 * DOWNDATA only signals a nonempty backend FIFO. The dispatcher reads
 * individual frames with get_downlink() before notifying subscribers.
 */
struct rzi_lorawan_backend_event {
	enum rzi_lorawan_backend_event_kind kind;
	union {
		/** Valid for PUBLIC. */
		struct rzi_lorawan_backend_notification notification;
		/** Valid for STATE_CHANGED. */
		enum rzi_lorawan_phase state;
		/** Valid for FUOTA. */
		struct rzi_lorawan_backend_fuota_event fuota;
	} payload;
};

/**
 * @brief Publish one backend event to the RZI service.
 *
 * The sink is non-blocking and may be called from ISR or thread context. It
 * copies event synchronously and never retains the pointer.
 */
typedef void (*rzi_lorawan_event_sink_t)(const struct rzi_lorawan_backend_event *event);

/**
 * @brief Lifecycle, region, traffic, and state operations.
 *
 * Members are required unless marked optional or conditional below.
 * Consume or copy arguments before returning. A zero return from join(),
 * send() or send_tracked() means acceptance. Completion is asynchronous
 * through the event sink.
 *
 * The contract follows LoRa Basics Modem semantics. join() starts an
 * activation sequence. The backend schedules retries and publishes JOINFAIL
 * for each reported failure. A successful leave() stops future retries.
 * The stack owns runtime state such as busy and the current data rate.
 */
struct rzi_lorawan_base_ops {
	/**
	 * Initialize the backend and retain the event sink while active.
	 *
	 * Return zero once the backend can accept configuration, or a negative
	 * RZI_ERR_* on failure. The service then checks for an existing session
	 * and restores settings before entering READY or JOINED.
	 */
	int (*init)(enum rzi_lorawan_region region, rzi_lorawan_event_sink_t event_sink);
	/** Optional. Change the region while the service is active. */
	int (*set_region)(enum rzi_lorawan_region region);
	/** Optional. Without a reader the service reports the configured region. */
	int (*get_region)(enum rzi_lorawan_region *region);
	/** Request activation with the installed OTAA identity or supplied ABP credentials. */
	int (*join)(const struct rzi_lorawan_join_config *config);
	/** Stop activation and retries or leave an established session. */
	int (*leave)(void);
	/** Request an application uplink and copy data before returning. */
	int (*send)(uint8_t port, const uint8_t *data, size_t size,
		    enum rzi_lorawan_message_type type);
	/** Optional. Like send(), with a nonzero request ID echoed in TXDONE. */
	int (*send_tracked)(uint8_t port, const uint8_t *data, size_t size,
			    enum rzi_lorawan_message_type type, uint32_t id);
	/**
	 * Read one frame into data (RZI_LORAWAN_MAX_PAYLOAD bytes) and bind
	 * downlink->data to it. Required for backends that signal DOWNDATA.
	 * Report RSSI in dBm and SNR in whole dB, truncated toward zero.
	 * Return the unread frame count in remaining. A read error ends this drain.
	 */
	int (*get_downlink)(struct rzi_lorawan_downlink *downlink, uint8_t *data,
			    uint8_t *remaining);
	/** Select a device class supported by capabilities. */
	int (*set_class)(enum rzi_lorawan_class device_class);
	/** Optional. Without a reader the service reports the configured class. */
	int (*get_class)(enum rzi_lorawan_class *device_class);
	/** Store the current network-session state in joined. */
	int (*is_joined)(bool *joined);
	/** Store whether the stack is still processing an uplink. */
	int (*is_busy)(bool *busy);
	/** Optional. Store the backend's static version string. */
	int (*get_protocol_version)(const char **version);
};

/** Backend queries used to validate settings staged before joining. */
struct rzi_lorawan_prejoin_ops {
	/** Bit n set when the region intrinsically supports uplink DRn. Required. */
	int (*get_region_data_rates)(uint16_t *mask);
};

/**
 * @brief Operations supplied by exactly one selected LoRaWAN backend.
 *
 * A missing table or optional member yields -RZI_ERR_NOT_SUPPORTED unless
 * the operation documents a fallback. Class B, multicast, and FUOTA tables
 * must be present exactly when their capability bits are set. rzi_init()
 * asserts this. Credentials, network, session, MAC, and certification tables
 * have no capability bit.
 */
struct rzi_lorawan_backend_api {
	/** Bitwise OR of enum rzi_lorawan_capability values. */
	uint32_t capabilities;
	/** Embedded base operations. See rzi_lorawan_base_ops for required members. */
	struct rzi_lorawan_base_ops base;

	/** Identity and provisioning operations, or NULL. */
	const struct rzi_lorawan_credentials_ops *credentials;
	/**
	 * Pre-join staging support, or NULL to apply settings immediately.
	 * Backends that stage data rates or custom ADR also provide
	 * network->get_enabled_data_rates.
	 */
	const struct rzi_lorawan_prejoin_ops *prejoin;

	/** MAC-parameter table, or NULL. */
	const struct rzi_lorawan_network_ops *network;
	/** Session-identity table, or NULL. */
	const struct rzi_lorawan_session_ops *session;
	/** LinkCheckReq / DeviceTimeReq table, or NULL. */
	const struct rzi_lorawan_mac_ops *mac;

	/** Class B table, or NULL. */
	const struct rzi_lorawan_class_b_ops *class_b;
	/** Multicast-session table, or NULL. */
	const struct rzi_lorawan_multicast_ops *multicast;
	/** Certification-mode table, or NULL. */
	const struct rzi_lorawan_certification_ops *certification;
#ifdef CONFIG_RZI_LORAWAN_FUOTA
	/** FUOTA image-access table, or NULL. */
	const struct rzi_lorawan_fuota_ops *fuota;
#endif
};

/** Backend implementation selected by the RZI Kconfig choice. */
extern const struct rzi_lorawan_backend_api rzi_lorawan_backend;

#endif /* RZI_LORAWAN_BACKEND_H */
