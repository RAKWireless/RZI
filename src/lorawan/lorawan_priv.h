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

#include <rzi/lorawan/lorawan.h>

/** Account for missing modem notifications or missing FIFO frames. */
void rzi_lorawan_note_modem_loss(unsigned int count, bool downlink);

/* Call after checking the setter's input and backend capability. */
int rzi_lorawan_prejoin_set(enum rzi_lorawan_prejoin_setting setting, uint8_t value,
			    const uint8_t *distribution);

/** OTAA credentials copied into the backend before join returns. */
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
	/** Selects the active union member. */
	enum rzi_lorawan_activation activation;
	/** True when channel_mask limits the uplink channels. */
	bool channel_mask_set;
	/**
	 * Uplink channels for the join and the post-join defaults, in the
	 * layout of @ref rzi_lorawan_set_channel_mask. A network LinkADRReq
	 * replaces it until the next join.
	 */
	uint16_t channel_mask[RZI_LORAWAN_CHANNEL_MASK_WORDS];
	union {
		/** Parameters used when activation is OTAA. */
		struct rzi_lorawan_join_otaa otaa;
		/** Parameters used when activation is ABP. */
		struct rzi_lorawan_join_abp abp;
	};
};

/** US915 and AU915: 64 125 kHz uplink channels followed by 8 500 kHz channels. */
#define RZI_LORAWAN_FIXED_PLAN_CHANNELS 72U
/** First 500 kHz channel of US915 and AU915. */
#define RZI_LORAWAN_FIXED_PLAN_WIDE     64U
/** Mask words that cover @ref RZI_LORAWAN_FIXED_PLAN_CHANNELS. */
#define RZI_LORAWAN_FIXED_PLAN_WORDS    5U

/** Return true when region has a channel plan the channel-mask API supports. */
bool rzi_lorawan_region_has_fixed_plan(enum rzi_lorawan_region region);

/**
 * Read the stored channel mask; set reports whether one is stored.
 * mask holds @ref RZI_LORAWAN_CHANNEL_MASK_WORDS words.
 */
int rzi_lorawan_credentials_get_channel_mask(uint16_t *mask, bool *set);

/** Store and persist a validated channel mask, or clear it when mask is NULL. */
int rzi_lorawan_credentials_set_channel_mask(const uint16_t *mask);

int rzi_lorawan_check_region(enum rzi_lorawan_region region);

/* Caller serializes region access with lorawan_session_lock. */
int rzi_lorawan_config_get_region(enum rzi_lorawan_region *region);
int rzi_lorawan_config_set_region(enum rzi_lorawan_region region);
int rzi_lorawan_config_get_net_id(uint32_t *net_id);

int rzi_lorawan_check_thread(void);
/** Require an initialized backend; STARTING is not ready for service APIs. */
int rzi_lorawan_check_ready(void);
/** An accepted join or joined session prevents exclusive radio tests. Lock-free. */
bool rzi_lorawan_owns_session(void);
void rzi_lorawan_note_class(enum rzi_lorawan_class device_class);
enum rzi_lorawan_uplink_mac_request {
	RZI_LORAWAN_UPLINK_LINK_CHECK = 1U << 0,
	RZI_LORAWAN_UPLINK_DEVICE_TIME = 1U << 1,
};

/** Read the optional MAC requests to schedule for an accepted uplink. */
uint8_t rzi_lorawan_get_uplink_mac_requests(void);
/** Fill one backend join configuration from the stored credentials. */
int rzi_lorawan_credentials_build_config(enum rzi_lorawan_region region,
					 struct rzi_lorawan_join_config *config);

/** Mark whether a join sequence currently owns the stored credentials. */
void rzi_lorawan_credentials_set_join_active(bool active);

#endif /* RZI_LORAWAN_PRIV_H */
