/* SPDX-FileCopyrightText: Copyright (c) 2026 RAKwireless */
/* SPDX-License-Identifier: Apache-2.0 */
/**
 * @file
 * @brief LoRaWAN subscriber registration and delivery.
 */

#include <string.h>
#include <zephyr/kernel.h>

#include "lorawan_callbacks.h"

/* Only scan or copy the bounded slot array here. Invoke subscribers after unlock. */
static struct k_spinlock lorawan_subscribers_lock;
/* A NULL on_event marks an unused slot. */
static struct rzi_lorawan_callbacks callback_slots[CONFIG_RZI_LORAWAN_MAX_CALLBACKS];

static bool same_subscriber(const struct rzi_lorawan_callbacks *registered,
			    const struct rzi_lorawan_callbacks *callbacks)
{
	return registered->on_event == callbacks->on_event &&
	       registered->user_data == callbacks->user_data;
}

int rzi_lorawan_register_callbacks(const struct rzi_lorawan_callbacks *callbacks)
{
	struct rzi_lorawan_callbacks *available = NULL;

	if (k_is_in_isr()) {
		return -RZI_ERR_ISR;
	}
	if (callbacks == NULL || callbacks->on_event == NULL) {
		return -RZI_ERR_INVALID;
	}

	k_spinlock_key_t key = k_spin_lock(&lorawan_subscribers_lock);

	for (size_t i = 0; i < ARRAY_SIZE(callback_slots); ++i) {
		if (callback_slots[i].on_event == NULL) {
			if (available == NULL) {
				available = &callback_slots[i];
			}
			continue;
		}
		if (same_subscriber(&callback_slots[i], callbacks)) {
			k_spin_unlock(&lorawan_subscribers_lock, key);
			return -RZI_ERR_ALREADY;
		}
	}
	if (available == NULL) {
		k_spin_unlock(&lorawan_subscribers_lock, key);
		return -RZI_ERR_NO_RESOURCE;
	}

	*available = *callbacks;
	k_spin_unlock(&lorawan_subscribers_lock, key);
	return 0;
}

int rzi_lorawan_unregister_callbacks(const struct rzi_lorawan_callbacks *callbacks)
{
	int rc = -RZI_ERR_NOT_FOUND;

	if (k_is_in_isr()) {
		return -RZI_ERR_ISR;
	}
	if (callbacks == NULL || callbacks->on_event == NULL) {
		return -RZI_ERR_INVALID;
	}

	k_spinlock_key_t key = k_spin_lock(&lorawan_subscribers_lock);

	for (size_t i = 0; i < ARRAY_SIZE(callback_slots); ++i) {
		if (same_subscriber(&callback_slots[i], callbacks)) {
			memset(&callback_slots[i], 0, sizeof(callback_slots[i]));
			rc = 0;
			break;
		}
	}
	k_spin_unlock(&lorawan_subscribers_lock, key);
	return rc;
}

void rzi_lorawan_callbacks_clear(void)
{
	k_spinlock_key_t key = k_spin_lock(&lorawan_subscribers_lock);

	memset(callback_slots, 0, sizeof(callback_slots));
	k_spin_unlock(&lorawan_subscribers_lock, key);
}

void rzi_lorawan_callbacks_snapshot(struct rzi_lorawan_subscribers *snapshot)
{
	snapshot->count = 0;
	k_spinlock_key_t key = k_spin_lock(&lorawan_subscribers_lock);

	for (size_t i = 0; i < ARRAY_SIZE(callback_slots); ++i) {
		if (callback_slots[i].on_event != NULL) {
			snapshot->entries[snapshot->count++] = callback_slots[i];
		}
	}
	k_spin_unlock(&lorawan_subscribers_lock, key);
}
