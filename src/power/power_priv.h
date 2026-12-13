/* SPDX-FileCopyrightText: Copyright (c) 2026 RAKwireless */
/* SPDX-License-Identifier: Apache-2.0 */
/**
 * @file
 * @brief Internal Class C system power policy notification.
 */
#ifndef RZI_POWER_PRIV_H
#define RZI_POWER_PRIV_H

#include <stdbool.h>

#if defined(CONFIG_RZI_POWER)
void rzi_power_set_class_c_active(bool active);
#else
static inline void rzi_power_set_class_c_active(bool active)
{
	(void)active;
}
#endif

#endif /* RZI_POWER_PRIV_H */
