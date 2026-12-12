/* SPDX-FileCopyrightText: Copyright (c) 2026 RAKwireless */
/* SPDX-License-Identifier: Apache-2.0 */
/**
 * @file
 * @brief Optional LoRaWAN service attachment points.
 */
#ifndef RZI_LORAWAN_SERVICE_H
#define RZI_LORAWAN_SERVICE_H

#include <zephyr/sys/iterable_sections.h>

#include "backend/lorawan_backend.h"

/**
 * @brief Hooks implemented by an optional LoRaWAN service.
 *
 * The LoRaWAN service fans these out after start and on every dispatched
 * event. It does not name individual services such as FUOTA.
 */
struct rzi_lorawan_service {
	/** Called after the backend has initialized successfully. */
	void (*on_initialized)(void);
	/** Reject stop while a service owns an operation that cannot be cancelled. */
	int (*on_stopping)(void);
	/** Release transient work and locks after the backend stops. */
	void (*on_stopped)(void);
	/** Release application callback references after stop. */
	void (*on_deinit)(void);
	/** Called for every backend event on the dispatcher thread. */
	void (*on_event)(const struct rzi_lorawan_backend_event *event);
};

/** Define immutable hooks in ROM, available before the first LoRaWAN init. */
#define RZI_LORAWAN_SERVICE_DEFINE(name)                                                           \
	static const STRUCT_SECTION_ITERABLE(rzi_lorawan_service, name)

#endif /* RZI_LORAWAN_SERVICE_H */
