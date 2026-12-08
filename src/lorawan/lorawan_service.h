/* SPDX-FileCopyrightText: Copyright (c) 2026 RAKwireless */
/* SPDX-License-Identifier: Apache-2.0 */
/**
 * @file
 * @brief Optional LoRaWAN service attachment points.
 */
#ifndef RZI_LORAWAN_SERVICE_H
#define RZI_LORAWAN_SERVICE_H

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

/** Post a service event to the dispatcher without blocking. Returns -RZI_ERR_BUSY
 * if the queue is full and the caller should retry. */
int rzi_lorawan_service_post(const struct rzi_lorawan_backend_event *event);

/**
 * @brief Attach one optional LoRaWAN service.
 *
 * @param service Static-lifetime hook table.
 * @return Zero on success, otherwise a negative RZI_ERR_* value.
 */
int rzi_lorawan_register_service(const struct rzi_lorawan_service *service);

#endif /* RZI_LORAWAN_SERVICE_H */
