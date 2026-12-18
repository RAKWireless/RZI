/* SPDX-FileCopyrightText: Copyright (c) 2026 RAKwireless */
/* SPDX-License-Identifier: Apache-2.0 */
/**
 * @file
 * @brief Internal contracts shared by RZI AT service components.
 */
#ifndef RZI_AT_PRIV_H
#define RZI_AT_PRIV_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include <rzi/at/at.h>

/**
 * @brief Lifecycle hooks implemented by an internal AT extension.
 *
 * All hooks execute in thread context. A NULL hook is ignored.
 */
struct rzi_at_extension {
	/** Initialize the extension before the AT execution thread starts. */
	int (*init)(void);
	/** Perform optional deferred processing in the AT execution thread. */
	void (*process)(void);
	/** Delete persistent extension state before a factory-reset reboot. */
	int (*factory_reset)(void);
};

/** Command descriptors owned by one source file. */
struct rzi_at_command_group {
	const struct rzi_at_command *commands;
	size_t count;
};

extern const struct rzi_at_command_group rzi_at_system_group;
extern const struct rzi_at_command_group rzi_at_network_mode_group;
extern const struct rzi_at_command_group rzi_at_lorawan_key_id_group;
extern const struct rzi_at_command_group rzi_at_lorawan_join_send_group;
extern const struct rzi_at_command_group rzi_at_lorawan_network_management_group;
extern const struct rzi_at_command_group rzi_at_lorawan_supplementary_group;
extern const struct rzi_at_command_group rzi_at_lorawan_information_group;
extern const struct rzi_at_command_group rzi_at_lorawan_class_b_group;
extern const struct rzi_at_command_group rzi_at_lorawan_multicast_group;
extern const struct rzi_at_command_group rzi_at_lorawan_certification_group;
extern const struct rzi_at_command_group rzi_at_lora_p2p_group;
extern const struct rzi_at_command_group rzi_at_lora_test_group;

extern const struct rzi_at_extension rzi_at_system_extension;
extern const struct rzi_at_extension rzi_at_network_mode_extension;
extern const struct rzi_at_extension rzi_at_lorawan_extension;
extern const struct rzi_at_extension rzi_at_lora_extension;

int rzi_at_registry_init(const struct rzi_at_command *commands, size_t count);
void rzi_at_registry_process_extensions(void);
int rzi_at_registry_factory_reset(void);
void rzi_at_wake(void);
int rzi_at_dispatch(const char *name, enum rzi_at_operation operation, const char *argument);
/** Parse a nonempty decimal field in [0, limit]. Leave the output unchanged on error. */
int rzi_at_parse_uint32(const char *text, uint32_t limit, uint32_t *result);
int rzi_at_parser_feed(uint8_t byte);
void rzi_at_parser_reset(void);
int rzi_at_write_raw(const char *text);
/** Write one help entry, including status framing for a single-command query. */
int rzi_at_write_command_help(const struct rzi_at_command *command, bool standalone);

#if defined(CONFIG_RZI_AT_DEBUG_LOG)
#define RZI_AT_DEBUG_KEY "debug"
/* Restore after AT I/O is ready. Set/query run on the AT command thread. */
void rzi_at_debug_log_init(void);
bool rzi_at_debug_log_enabled(void);
int rzi_at_debug_log_set(bool enable);
#endif

/** Write help for every registered command, then OK. */
int rzi_at_registry_write_all_help(void);

/** True when input echo is enabled. */
bool rzi_at_echo_enabled(void);

/** Enable or disable input echo. */
void rzi_at_set_echo(bool enabled);

/** Compare the serial-port password. */
bool rzi_at_password_matches(const char *password);

/** Current serial-port password, never NULL. */
const char *rzi_at_password(void);

#endif /* RZI_AT_PRIV_H */
