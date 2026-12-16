/* SPDX-FileCopyrightText: Copyright (c) 2026 RAKwireless */
/* SPDX-License-Identifier: Apache-2.0 */
/**
 * @file
 * @brief Service PM locks and controls for Zephyr system PM.
 */

#include <stdbool.h>
#include <stdint.h>

#include <zephyr/kernel.h>
#include <zephyr/pm/policy.h>
#include <zephyr/sys/util.h>

#include <rzi/power/power.h>

#include "power_priv.h"

/* Helpers ending in _locked require the caller to hold power_policy_lock. */
K_MUTEX_DEFINE(power_policy_lock);

/* The runtime switch and Class C each own one independent all-state lock. */
static bool pm_disable_lock_held;
static bool class_c_active;
static uint8_t power_lock_refs[RZI_POWER_LOCK_COUNT];

void rzi_power_set_class_c_active(bool active)
{
	k_mutex_lock(&power_policy_lock, K_FOREVER);
	if (active != class_c_active) {
		if (active) {
			pm_policy_state_all_lock_get();
		} else {
			pm_policy_state_all_lock_put();
		}
		class_c_active = active;
	}
	k_mutex_unlock(&power_policy_lock);
}

static uint32_t get_lock_mask_locked(void)
{
	uint32_t mask = class_c_active ? BIT(RZI_POWER_LOCK_LORAWAN) : 0U;

	for (size_t i = 0; i < ARRAY_SIZE(power_lock_refs); ++i) {
		if (power_lock_refs[i] != 0U) {
			mask |= BIT(i);
		}
	}
	return mask;
}

int rzi_power_set_pm_enabled(bool enabled)
{
	if (k_is_in_isr()) {
		return -RZI_ERR_ISR;
	}
	if (!IS_ENABLED(CONFIG_PM)) {
		return -RZI_ERR_NOT_SUPPORTED;
	}

	k_mutex_lock(&power_policy_lock, K_FOREVER);
	if (!enabled && !pm_disable_lock_held) {
		pm_policy_state_all_lock_get();
		pm_disable_lock_held = true;
	} else if (enabled && pm_disable_lock_held) {
		pm_policy_state_all_lock_put();
		pm_disable_lock_held = false;
	}
	k_mutex_unlock(&power_policy_lock);
	return 0;
}

int rzi_power_get_pm_enabled(bool *enabled)
{
	if (k_is_in_isr()) {
		return -RZI_ERR_ISR;
	}
	if (enabled == NULL) {
		return -RZI_ERR_INVALID;
	}

	k_mutex_lock(&power_policy_lock, K_FOREVER);
	*enabled = IS_ENABLED(CONFIG_PM) && !pm_disable_lock_held;
	k_mutex_unlock(&power_policy_lock);
	return 0;
}

int rzi_power_lock_get(enum rzi_power_lock lock)
{
	int rc = 0;

	if (k_is_in_isr()) {
		return -RZI_ERR_ISR;
	}
	if ((unsigned int)lock >= RZI_POWER_LOCK_COUNT) {
		return -RZI_ERR_INVALID;
	}

	k_mutex_lock(&power_policy_lock, K_FOREVER);
	if (power_lock_refs[lock] == UINT8_MAX) {
		rc = -RZI_ERR_NO_RESOURCE;
	} else {
		pm_policy_state_all_lock_get();
		power_lock_refs[lock]++;
	}
	k_mutex_unlock(&power_policy_lock);
	return rc;
}

int rzi_power_lock_put(enum rzi_power_lock lock)
{
	int rc = 0;

	if (k_is_in_isr()) {
		return -RZI_ERR_ISR;
	}
	if ((unsigned int)lock >= RZI_POWER_LOCK_COUNT) {
		return -RZI_ERR_INVALID;
	}

	k_mutex_lock(&power_policy_lock, K_FOREVER);
	if (power_lock_refs[lock] == 0U) {
		rc = -RZI_ERR_INVALID;
	} else {
		power_lock_refs[lock]--;
		pm_policy_state_all_lock_put();
	}
	k_mutex_unlock(&power_policy_lock);
	return rc;
}

int rzi_power_get_lock_mask(uint32_t *lock_mask)
{
	if (k_is_in_isr()) {
		return -RZI_ERR_ISR;
	}
	if (lock_mask == NULL) {
		return -RZI_ERR_INVALID;
	}

	k_mutex_lock(&power_policy_lock, K_FOREVER);
	*lock_mask = get_lock_mask_locked();
	k_mutex_unlock(&power_policy_lock);
	return 0;
}

int rzi_power_sleep(int64_t timeout_ms)
{
	if (k_is_in_isr()) {
		return -RZI_ERR_ISR;
	}

	k_sleep(timeout_ms < 0 ? K_FOREVER : K_MSEC(timeout_ms));
	return 0;
}
