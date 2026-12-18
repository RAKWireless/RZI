/* SPDX-FileCopyrightText: Copyright (c) 2026 RAKwireless */
/* SPDX-License-Identifier: Apache-2.0 */
/**
 * @file
 * @brief Transport-independent RUI3-compatible AT service.
 */
#ifndef RZI_AT_AT_H
#define RZI_AT_AT_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <zephyr/toolchain.h>

#include <rzi/err.h>

#ifdef __cplusplus
extern "C" {
#endif

/**
 * @defgroup rzi_at RZI AT service
 * @brief Transport-independent AT command processing.
 * @since 0.1.0
 * @version 0.1.0
 * @{
 */

/** Parsed AT command operation. */
enum rzi_at_operation {
	/** Execute `AT+COMMAND`. */
	RZI_AT_OP_RUN,
	/** Describe `AT+COMMAND?`. */
	RZI_AT_OP_HELP,
	/** Read `AT+COMMAND=?`. */
	RZI_AT_OP_READ,
	/** Write `AT+COMMAND=value`. */
	RZI_AT_OP_WRITE,
};

/** Allow the run operation for a registered command. */
#define RZI_AT_ALLOW_RUN   (1U << RZI_AT_OP_RUN)
/** Allow the read operation for a registered command. */
#define RZI_AT_ALLOW_READ  (1U << RZI_AT_OP_READ)
/** Allow the write operation for a registered command. */
#define RZI_AT_ALLOW_WRITE (1U << RZI_AT_OP_WRITE)

/** Standard RUI3-compatible response status. */
enum rzi_at_status {
	/** Request accepted or synchronous operation completed. */
	RZI_AT_STATUS_OK,
	/** Unclassified command execution error. */
	RZI_AT_STATUS_ERROR,
	/** Invalid or unsupported command parameter. */
	RZI_AT_STATUS_PARAM_ERROR,
	/** A conflicting operation is in progress. */
	RZI_AT_STATUS_BUSY_ERROR,
	/** Uplink requested without an active network session. */
	RZI_AT_STATUS_NO_NETWORK_JOINED,
	/** Input exceeded a configured parser or command limit. */
	RZI_AT_STATUS_TEST_PARAM_OVERFLOW,
};

/** Parsed request passed to a registered command handler. */
struct rzi_at_request {
	/** Operation selected from the received command form. */
	enum rzi_at_operation operation;
	/** Parser-owned, NUL-terminated argument; empty when not applicable. */
	const char *argument;
};

/**
 * @brief Handle one parsed AT request.
 *
 * @param request Request valid only for the duration of this call.
 * @param user_data Opaque pointer from struct rzi_at_command.
 *
 * @return Zero on success or a negative RZI_ERR_* value.
 *
 * @note Handlers execute serially in the AT thread and must not retain request
 *       or request->argument.
 */
typedef int (*rzi_at_command_handler_t)(const struct rzi_at_request *request, void *user_data);

/** Command names exclude the leading "AT+" and use uppercase ASCII. */
struct rzi_at_command {
	/** Uppercase command name, valid for the registration lifetime. */
	const char *name;
	/** Optional one-line help text, valid for the registration lifetime. */
	const char *help;
	/** Bitwise OR of RZI_AT_ALLOW_* values. */
	uint8_t allowed_operations;
	/** Handler invoked serially by the AT execution thread. */
	rzi_at_command_handler_t handler;
	/** Opaque application pointer passed to handler. */
	void *user_data;
};

/** Synchronous output binding used for replies and unsolicited events. */
struct rzi_at_io {
	/**
	 * @brief Write one complete response fragment.
	 *
	 * The implementation must consume data before returning and must not retain
	 * the pointer.
	 */
	int (*write)(const uint8_t *data, size_t size, void *user_data);
	/** Opaque I/O implementation pointer passed to write. */
	void *user_data;
};

/**
 * @brief Initialize the process-wide AT service with an I/O binding.
 *
 * For a custom transport, disable CONFIG_RZI_AT_ADAPTER_UART and call this
 * function after rzi_init(). With that adapter enabled, rzi_init() starts AT.
 *
 * The service copies the I/O binding and borrows the application command
 * array. Keep the descriptors, names, help strings and user data valid for
 * the service lifetime. Command names must be unique across all groups.
 *
 * @param io Synchronous output binding.
 * @param commands Optional array of application commands.
 * @param count Number of commands. Pass NULL and 0 to omit the startup array.
 *
 * @pre Radio services used by the AT worker are ready.
 *
 * @retval 0 Initialized.
 * @retval -RZI_ERR_INVALID Invalid I/O, command array, name or handler.
 * @retval -RZI_ERR_ALREADY The service is active or a command name is duplicated.
 * @retval -RZI_ERR_ISR Called from an ISR.
 *
 * @note Thread context only. Runtime stop and restart are not supported.
 *       Command-package or extension startup may also return a negative
 *       RZI_ERR_* from that package.
 */
__must_check int rzi_at_init(const struct rzi_at_io *io, const struct rzi_at_command *commands,
			     size_t count);

/**
 * @brief Register a complete command array before or after AT initialization.
 *
 * The registry borrows the array. Keep descriptors and strings unchanged and
 * handler contexts valid until @ref rzi_at_unregister_commands succeeds.
 * Registration is all-or-nothing and does not start the AT service. A failed
 * initialization leaves previously registered arrays intact.
 *
 * @param commands Array of commands with unique names across all groups.
 * @param count Number of commands in the array.
 *
 * @retval 0 All commands registered.
 * @retval -RZI_ERR_INVALID NULL array, zero count, invalid name or missing handler.
 * @retval -RZI_ERR_ALREADY A command name is duplicated.
 * @retval -RZI_ERR_NO_RESOURCE CONFIG_RZI_AT_MAX_COMMAND_GROUPS arrays already registered.
 * @retval -RZI_ERR_ISR Called from an ISR.
 *
 * @note Thread context only.
 */
__must_check int rzi_at_register_commands(const struct rzi_at_command *commands, size_t count);

/**
 * @brief Remove one array added by @ref rzi_at_register_commands.
 *
 * Built-ins and the array passed at initialization are permanent. Successful
 * removal ends all AT service access to the array and its handler contexts.
 * On a busy result the array remains registered. Retry after the current
 * command or help listing finishes.
 *
 * @param commands Original array pointer supplied at registration.
 *
 * @retval 0 Array removed.
 * @retval -RZI_ERR_INVALID NULL array.
 * @retval -RZI_ERR_NOT_FOUND No removable group has this array pointer.
 * @retval -RZI_ERR_BUSY The AT thread is using the group.
 * @retval -RZI_ERR_ISR Called from an ISR.
 *
 * @note Thread context only.
 */
__must_check int rzi_at_unregister_commands(const struct rzi_at_command *commands);

/**
 * @brief Supply received bytes to the AT parser.
 *
 * The bytes are copied into the internal ring buffer before this function
 * returns.
 *
 * @param data Input bytes, or NULL when size is zero.
 * @param size Number of bytes to copy.
 *
 * @retval 0 All bytes accepted.
 * @retval -RZI_ERR_NOT_READY The AT service is not active.
 * @retval -RZI_ERR_INVALID data is NULL while size is nonzero.
 * @retval -RZI_ERR_OVERFLOW The ring buffer overflowed.
 *
 * @note This function is ISR-safe and non-blocking.
 */
__must_check int rzi_at_receive(const uint8_t *data, size_t size);

/**
 * @brief Write a standard AT status response.
 *
 * @param status Response status.
 *
 * @return Zero when written, otherwise a negative RZI_ERR_* from validation
 *         or the active I/O binding.
 *
 * @note Thread context only.
 */
__must_check int rzi_at_respond_status(enum rzi_at_status status);

/**
 * @brief Format string for an `AT+<name>=<spec>` value reply.
 *
 * @param name Registered command name, a string literal without `AT+`.
 * @param spec printf text after `=`. An empty literal produces `AT+<name>=`.
 *
 * Both arguments must be string literals so the result stays a format string
 * for rzi_at_respond_value(). Define the name once and use that same token for
 * struct rzi_at_command.name.
 */
#define RZI_AT_VALUE(name, spec) "AT+" name "=" spec

/**
 * @brief Write a formatted AT value followed by OK.
 *
 * @param format printf-style format string.
 * @param ... Values referenced by format.
 *
 * @return Zero when written, otherwise a negative RZI_ERR_* from validation,
 *         formatting, or the active I/O binding.
 *
 * @note Thread context only.
 */
__printf_like(1, 2) __must_check int rzi_at_respond_value(const char *format, ...);

/**
 * @brief Write a formatted unsolicited AT event.
 *
 * @param format printf-style format string.
 * @param ... Values referenced by format.
 *
 * @return Zero when written, otherwise a negative RZI_ERR_* from validation,
 *         formatting, or the active I/O binding.
 *
 * @note Thread context only.
 */
__printf_like(1, 2) __must_check int rzi_at_publish_event(const char *format, ...);

/**
 * @brief Lock or unlock the AT port.
 *
 * While locked, the parser answers `AT_ERROR` to every command except `AT`,
 * `AT+LOCK` and `AT+PWORD`. `AT+PWORD=<password>` unlocks the port.
 *
 * @param locked True to lock, false to unlock.
 *
 * @note ISR-safe and non-blocking. May be called before rzi_at_init(). The
 *       state is kept in RAM only.
 */
void rzi_at_set_locked(bool locked);

/**
 * @brief Check whether the AT port is locked.
 *
 * @return True while the AT port is locked.
 *
 * @note ISR-safe and non-blocking.
 */
bool rzi_at_is_locked(void);

/**
 * @brief Set the password that unlocks the AT port.
 *
 * The password is kept in RAM only. `AT+PWORD` also stores it when
 * CONFIG_RZI_AT_NVM is enabled. Until a password is set, it is `00000000`.
 *
 * @param password NUL-terminated password, 1 to 8 characters other than `?`,
 *                 which `AT+PWORD` cannot send.
 *
 * @retval 0 Password set.
 * @retval -RZI_ERR_INVALID password is NULL, empty, longer than 8 characters,
 *         or contains a `?`.
 *
 * @note Thread context only. May be called before rzi_at_init().
 */
__must_check int rzi_at_set_password(const char *password);

/** @} */

#ifdef __cplusplus
}
#endif

#endif
