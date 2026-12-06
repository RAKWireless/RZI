/* SPDX-FileCopyrightText: Copyright (c) 2026 RAKwireless */
/* SPDX-License-Identifier: Apache-2.0 */
/**
 * @file
 * @brief Internal contract shared by LoRaWAN AT command groups.
 */
#ifndef RZI_AT_COMMAND_LORAWAN_PRIV_H
#define RZI_AT_COMMAND_LORAWAN_PRIV_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include <zephyr/kernel.h>
#include <zephyr/sys/atomic.h>

#include <rzi/at/at.h>
#include <rzi/lorawan/lorawan.h>

/** Last application downlink retained for AT+RECV. */
struct rzi_at_lorawan_last_downlink {
	/** True while one unread downlink is stored. */
	bool valid;
	/** LoRaWAN application port. */
	uint8_t port;
	/** Number of valid bytes in data. */
	uint8_t size;
	/** Value-owned payload storage. */
	uint8_t data[RZI_LORAWAN_MAX_PAYLOAD];
};

/** Process-wide state owned by the LoRaWAN AT command package. */
struct rzi_at_lorawan_context {
	/** Last confirmed-uplink result exposed by AT+CFS. */
	atomic_t confirmation_status;
	/** Confirmation mode captured for the outstanding uplink. */
	atomic_t tx_confirmed;
	/** Protects retained downlink state. */
	struct k_mutex state_lock;
	/** Most recent unread application downlink. */
	struct rzi_at_lorawan_last_downlink last_downlink;
};

/** One cohesive group of LoRaWAN AT command descriptors. */
struct rzi_at_lorawan_command_group {
	/** Static-lifetime command descriptor array. */
	const struct rzi_at_command *commands;
	/** Number of descriptors in commands. */
	size_t count;
};

/** Shared package state. */
extern struct rzi_at_lorawan_context rzi_at_lorawan_context;
/** Key and identifier command descriptors. */
extern const struct rzi_at_lorawan_command_group rzi_at_lorawan_key_id_group;
/** Join and application-data command descriptors. */
extern const struct rzi_at_lorawan_command_group rzi_at_lorawan_join_send_group;
/** Network management command descriptors. */
extern const struct rzi_at_lorawan_command_group rzi_at_lorawan_network_management_group;
/** Supplementary channel-plan command descriptors. */
extern const struct rzi_at_lorawan_command_group rzi_at_lorawan_supplementary_group;
/** Runtime information command descriptors. */
extern const struct rzi_at_lorawan_command_group rzi_at_lorawan_information_group;
/** Class B command descriptors. */
extern const struct rzi_at_lorawan_command_group rzi_at_lorawan_class_b_group;
/** Multicast command descriptors. */
extern const struct rzi_at_lorawan_command_group rzi_at_lorawan_multicast_group;
/** Certification command descriptors. */
extern const struct rzi_at_lorawan_command_group rzi_at_lorawan_certification_group;

/** Convert an exact-length hexadecimal string into bytes. */
int rzi_at_lorawan_hex_to_bin(const char *hex, uint8_t *out, size_t out_len);

/** Convert bytes into an uppercase, NUL-terminated hexadecimal string. */
void rzi_at_lorawan_bin_to_hex(const uint8_t *in, size_t len, char *out);

/** Parse a base-10 integer command argument. */
int rzi_at_lorawan_parse_long(const char *argument, long *value);

/** Parse a 0/1 boolean command argument. */
int rzi_at_lorawan_parse_bool(const char *argument, bool *value);

/** Read the preselected class before activation or the current class once joined. */
int rzi_at_lorawan_get_class(enum rzi_lorawan_class *device_class);

/** Save a class for the next join or apply it immediately if already joined. */
int rzi_at_lorawan_set_class(enum rzi_lorawan_class device_class);

/** Set the region while no AT startup or LoRaWAN session is active. */
int rzi_at_lorawan_set_region(enum rzi_lorawan_region region);

/** Map one RUI3 AT+BAND number to an RZI region. */
int rzi_at_lorawan_band_to_region(int band, enum rzi_lorawan_region *region);

/** Map one RZI region to its RUI3 AT+BAND number. */
int rzi_at_lorawan_region_to_band(enum rzi_lorawan_region region);

/** Return whether the LoRaWAN service has an active session. */
bool rzi_at_lorawan_is_joined(void);

/** Start one configured join sequence. */
int rzi_at_lorawan_join_start(void);

/** Stop joining, cancel retries, and leave the current session. */
int rzi_at_lorawan_join_stop(void);

#endif /* RZI_AT_COMMAND_LORAWAN_PRIV_H */
