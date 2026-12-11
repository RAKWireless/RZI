/* SPDX-FileCopyrightText: Copyright (c) 2026 RAKwireless */
/* SPDX-License-Identifier: Apache-2.0 */
/**
 * @file
 * @brief Public LoRaWAN MAC request implementation.
 */

#include <errno.h>

#include <rzi/lorawan/lorawan.h>
#include <zephyr/sys/atomic.h>

#include "../backend/lorawan_backend.h"
#include "../lorawan_priv.h"

static atomic_t link_check_mode = ATOMIC_INIT(RZI_LORAWAN_LINK_CHECK_DISABLED);
static atomic_t device_time_enabled;

static const struct rzi_lorawan_mac_ops *mac_ops(void)
{
	return rzi_lorawan_backend.mac;
}

static int trig_link_check(void)
{
	const struct rzi_lorawan_mac_ops *ops = mac_ops();

	if (ops == NULL || ops->request_link_check == NULL) {
		return -RZI_ERR_NOT_SUPPORTED;
	}
	return ops->request_link_check();
}

static int trig_device_time(void)
{
	const struct rzi_lorawan_mac_ops *ops = mac_ops();

	if (ops == NULL || ops->request_device_time == NULL) {
		return -RZI_ERR_NOT_SUPPORTED;
	}
	return ops->request_device_time();
}

int rzi_lorawan_get_link_check_mode(enum rzi_lorawan_link_check_mode *mode)
{
	int rc = rzi_lorawan_check_ready();

	if (rc != 0) {
		return rc;
	}
	if (mode == NULL) {
		return -RZI_ERR_INVALID;
	}
	if (mac_ops() == NULL || mac_ops()->request_link_check == NULL) {
		return -RZI_ERR_NOT_SUPPORTED;
	}
	*mode = (enum rzi_lorawan_link_check_mode)atomic_get(&link_check_mode);
	return 0;
}

int rzi_lorawan_request_link_check(enum rzi_lorawan_link_check_mode mode)
{
	int rc = rzi_lorawan_check_ready();

	if (rc != 0) {
		return rc;
	}
	if ((unsigned int)mode > RZI_LORAWAN_LINK_CHECK_EVERY_UPLINK) {
		return -RZI_ERR_INVALID;
	}
	if (mac_ops() == NULL || mac_ops()->request_link_check == NULL) {
		return -RZI_ERR_NOT_SUPPORTED;
	}
	atomic_set(&link_check_mode, mode);
	if (mode == RZI_LORAWAN_LINK_CHECK_DISABLED) {
		return 0;
	}
	rc = trig_link_check();
	if (rc == 0 && mode == RZI_LORAWAN_LINK_CHECK_ONCE) {
		(void)atomic_cas(&link_check_mode, mode, RZI_LORAWAN_LINK_CHECK_DISABLED);
	}
	return rc;
}

int rzi_lorawan_request_ping_slot_info(void)
{
	const struct rzi_lorawan_mac_ops *ops;
	int rc = rzi_lorawan_check_ready();

	if (rc != 0) {
		return rc;
	}
	ops = mac_ops();
	if (ops == NULL || ops->request_ping_slot_info == NULL) {
		return -RZI_ERR_NOT_SUPPORTED;
	}
	return ops->request_ping_slot_info();
}

int rzi_lorawan_get_device_time_enabled(bool *enabled)
{
	int rc = rzi_lorawan_check_ready();

	if (rc != 0) {
		return rc;
	}
	if (enabled == NULL) {
		return -RZI_ERR_INVALID;
	}
	if (mac_ops() == NULL || mac_ops()->request_device_time == NULL) {
		return -RZI_ERR_NOT_SUPPORTED;
	}
	*enabled = atomic_get(&device_time_enabled) != 0;
	return 0;
}

int rzi_lorawan_request_device_time(bool enabled)
{
	int rc = rzi_lorawan_check_ready();

	if (rc != 0) {
		return rc;
	}
	if (mac_ops() == NULL || mac_ops()->request_device_time == NULL) {
		return -RZI_ERR_NOT_SUPPORTED;
	}
	atomic_set(&device_time_enabled, enabled);
	if (!enabled) {
		return 0;
	}
	return trig_device_time();
}

int rzi_lorawan_get_network_time(struct rzi_lorawan_network_time *time)
{
	const struct rzi_lorawan_mac_ops *ops;
	int rc = rzi_lorawan_check_ready();

	if (rc != 0) {
		return rc;
	}
	if (time == NULL) {
		return -RZI_ERR_INVALID;
	}
	ops = mac_ops();
	if (ops == NULL || ops->get_network_time == NULL) {
		return -RZI_ERR_NOT_SUPPORTED;
	}
	return ops->get_network_time(time);
}

uint8_t rzi_lorawan_get_uplink_mac_requests(void)
{
	uint8_t requests = 0;

	if (atomic_get(&link_check_mode) == RZI_LORAWAN_LINK_CHECK_EVERY_UPLINK) {
		requests |= RZI_LORAWAN_UPLINK_LINK_CHECK;
	}
	if (atomic_get(&device_time_enabled) != 0) {
		requests |= RZI_LORAWAN_UPLINK_DEVICE_TIME;
	}
	return requests;
}
