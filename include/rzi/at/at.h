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
	/** Static-lifetime uppercase command name. */
	const char *name;
	/** Static-lifetime one-line help text. */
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
 * @brief Register application AT commands.
 *
 * The array and all referenced command names and help strings must remain
 * valid for the lifetime of the AT service.
 *
 * @param commands Command array, or NULL when count is zero.
 * @param count Number of entries in commands.
 *
 * @retval 0 Commands registered.
 * @retval -RZI_ERR_ALREADY A command name is already registered.
 * @retval -RZI_ERR_INVALID The array, count, name, handler, or capacity is invalid.
 *
 * @note Thread context only. Register before the AT thread is running. The
 *       command table is not locked.
 */
__must_check int rzi_at_register(const struct rzi_at_command *commands, size_t count);

/**
 * @brief Initialize the process-wide AT service with an I/O binding.
 *
 * The I/O table is copied before this function returns. The object referenced
 * by io->user_data must remain valid for the service
 * lifetime.
 *
 * @param io Synchronous output binding.
 *
 * @retval 0 Initialized.
 * @retval -RZI_ERR_INVALID io or write is NULL.
 * @retval -RZI_ERR_ALREADY The service has already been initialized.
 * @retval -RZI_ERR_ISR Called from an ISR.
 *
 * @note Thread context only. Runtime stop and restart are not supported.
 *       Command-package or extension startup may also return a negative
 *       RZI_ERR_* from that package.
 */
__must_check int rzi_at_init(const struct rzi_at_io *io);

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
 * @param password NUL-terminated password, 1 to 8 characters.
 *
 * @retval 0 Password set.
 * @retval -RZI_ERR_INVALID password is NULL, empty, or longer than 8 characters.
 *
 * @note Thread context only. May be called before rzi_at_init().
 */
__must_check int rzi_at_set_password(const char *password);

/** @} */

#ifdef __cplusplus
}
#endif

#endif
