/* SPDX-FileCopyrightText: Copyright (c) 2026 RAKwireless */
/* SPDX-License-Identifier: Apache-2.0 */
/**
 * @file
 * @brief Private helpers shared by LoRaWAN public implementations.
 */
#ifndef RZI_LORAWAN_PRIV_H
#define RZI_LORAWAN_PRIV_H

#include <stdbool.h>
#include <stdint.h>

#include <zephyr/sys/util.h>

#include <rzi/lorawan/lorawan.h>

/* Call after checking the setter's input and backend capability. */
int rzi_lorawan_prejoin_set(enum rzi_lorawan_prejoin_setting setting, uint8_t value,
			    const uint8_t *distribution);

/** Mapped backend fields. One public key may update both key slots. */
enum rzi_lorawan_otaa_field {
	RZI_OTAA_DEV_EUI = BIT(0),
	RZI_OTAA_JOIN_EUI = BIT(1),
	RZI_OTAA_NETWORK_KEY = BIT(2),
	RZI_OTAA_APPLICATION_KEY = BIT(3),
	RZI_OTAA_ALL = RZI_OTAA_DEV_EUI | RZI_OTAA_JOIN_EUI | RZI_OTAA_NETWORK_KEY |
		RZI_OTAA_APPLICATION_KEY,
};

/** OTAA credentials applied at startup and on configuration changes. */
struct rzi_lorawan_join_otaa {
	/** Device EUI in network registration byte order. */
	uint8_t dev_eui[8];
	/** Join EUI in network registration byte order. */
	uint8_t join_eui[8];
	/** LoRaWAN 1.0.x AppKey or 1.1 NwkKey. */
	uint8_t network_key[16];
	/** LoRaWAN 1.0.x GenAppKey or 1.1 AppKey. Defaults to the network key. */
	uint8_t application_key[16];
};

/** ABP session parameters. A backend may report this mode as unsupported. */
struct rzi_lorawan_join_abp {
	/** LoRaWAN device address in host byte order. */
	uint32_t dev_addr;
	/** Network session key. */
	uint8_t network_session_key[16];
	/** Application session key. */
	uint8_t application_session_key[16];
};

/** Network activation parameters passed to one backend. */
struct rzi_lorawan_join_config {
	/** Selects the activation method. */
	enum rzi_lorawan_activation activation;
	/** True when channel_mask limits the uplink channels. */
	bool channel_mask_set;
	/**
	 * Uplink channels for the join and the post-join defaults, in the
	 * layout of @ref rzi_lorawan_set_channel_mask. A network LinkADRReq
	 * replaces it until the next join.
	 */
	uint16_t channel_mask[RZI_LORAWAN_CHANNEL_MASK_WORDS];
	/** Parameters used only for ABP. */
	struct rzi_lorawan_join_abp abp;
};

/** US915 and AU915: 64 125 kHz uplink channels followed by 8 500 kHz channels. */
#define RZI_LORAWAN_FIXED_PLAN_CHANNELS 72U
/** Mask words that cover @ref RZI_LORAWAN_FIXED_PLAN_CHANNELS. */
#define RZI_LORAWAN_FIXED_PLAN_WORDS    5U
/** Eight blocks of eight 125 kHz channels, each paired with a 500 kHz channel. */
#define RZI_LORAWAN_CHANNEL_BLOCKS      8U
/** The extra group bit selects all eight 500 kHz channels. */
#define RZI_LORAWAN_ALL_CHANNEL_GROUPS  BIT_MASK(RZI_LORAWAN_CHANNEL_BLOCKS + 1U)

/** Return true when region has a channel plan the channel-mask API supports. */
bool rzi_lorawan_region_has_fixed_plan(enum rzi_lorawan_region region);

/** Expand a group selection into a complete US915/AU915 mask. Zero selects all channels. */
int rzi_lorawan_channel_mask_from_groups(uint16_t groups,
					 uint16_t mask[RZI_LORAWAN_CHANNEL_MASK_WORDS]);

/** Summarize complete groups, falling back to partial groups if none are complete. */
uint16_t rzi_lorawan_channel_mask_to_groups(const uint16_t mask[RZI_LORAWAN_CHANNEL_MASK_WORDS]);

/**
 * Read the stored channel mask; set reports whether one is stored.
 * mask holds @ref RZI_LORAWAN_CHANNEL_MASK_WORDS words.
 */
int rzi_lorawan_credentials_get_channel_mask(uint16_t *mask, bool *set);

/** Store and persist a validated channel mask, or clear it when mask is NULL. */
int rzi_lorawan_credentials_set_channel_mask(const uint16_t *mask);

int rzi_lorawan_check_region(enum rzi_lorawan_region region);

/* Serialize network settings, region changes, reset and session operations. */
extern struct k_mutex lorawan_session_lock;
int rzi_lorawan_restore_public_network(void);
int rzi_lorawan_restore_network_settings(void);
bool rzi_lorawan_network_settings_valid(void);

/* Caller serializes region access with lorawan_session_lock. */
int rzi_lorawan_config_get_region(enum rzi_lorawan_region *region);
int rzi_lorawan_config_set_region(enum rzi_lorawan_region region);
int rzi_lorawan_config_get_net_id(uint32_t *net_id);

int rzi_lorawan_check_thread(void);
/** Require an initialized backend; STARTING is not ready for service APIs. */
int rzi_lorawan_check_ready(void);
/** True once the service is ready and has finished processing activation. */
bool rzi_lorawan_service_joined(void);
/** An accepted join or joined session prevents exclusive radio tests. Lock-free. */
bool rzi_lorawan_owns_session(void);
void rzi_lorawan_note_class(enum rzi_lorawan_class device_class);
enum rzi_lorawan_uplink_mac_request {
	RZI_LORAWAN_UPLINK_LINK_CHECK = 1U << 0,
	RZI_LORAWAN_UPLINK_DEVICE_TIME = 1U << 1,
};

/** Read the optional MAC requests to schedule for an accepted uplink. */
uint8_t rzi_lorawan_get_uplink_mac_requests(void);
/** Install the stored OTAA credentials before opening the startup gate. */
int rzi_lorawan_credentials_restore(void);

/** Fill one backend join configuration from the stored credentials. */
int rzi_lorawan_credentials_build_config(enum rzi_lorawan_region region,
					 struct rzi_lorawan_join_config *config);

/** Mark whether a join sequence currently owns the stored credentials. */
void rzi_lorawan_credentials_set_join_active(bool active);

#endif /* RZI_LORAWAN_PRIV_H */
