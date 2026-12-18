/* SPDX-FileCopyrightText: Copyright (c) 2026 RAKwireless */
/* SPDX-License-Identifier: Apache-2.0 */
/**
 * @file
 * @brief Deliver radio events outside the USP engine and the system workqueue.
 */

#include <zephyr/kernel.h>

#include "radio_services.h"

#ifdef CONFIG_RZI_LORAWAN
#define DISPATCH_STACK_SIZE CONFIG_RZI_LORAWAN_DISPATCHER_STACK_SIZE
#define DISPATCH_PRIORITY   CONFIG_RZI_LORAWAN_DISPATCHER_PRIORITY
#else
#define DISPATCH_STACK_SIZE CONFIG_RZI_LORA_DISPATCHER_STACK_SIZE
#define DISPATCH_PRIORITY   CONFIG_RZI_LORA_DISPATCHER_PRIORITY
#endif

/* Work is stored in the service queues. Multiple wakeups can coalesce. */
static K_SEM_DEFINE(dispatch_wakeup, 0, 1);

void rzi_radio_dispatch_wake(void)
{
	k_sem_give(&dispatch_wakeup);
}

static void dispatcher(void *unused1, void *unused2, void *unused3)
{
	ARG_UNUSED(unused1);
	ARG_UNUSED(unused2);
	ARG_UNUSED(unused3);

	for (;;) {
		bool delivered;

		k_sem_take(&dispatch_wakeup, K_FOREVER);
		/* Give each service a turn even when the other queue stays busy. */
		do {
			delivered = false;
#ifdef CONFIG_RZI_LORAWAN
			delivered = rzi_lorawan_dispatch_one();
#endif
#ifdef CONFIG_RZI_LORA
			delivered |= rzi_lora_dispatch_one();
#endif
		} while (delivered);
	}
}

K_THREAD_DEFINE(rzi_radio_dispatcher, DISPATCH_STACK_SIZE, dispatcher, NULL, NULL, NULL,
		DISPATCH_PRIORITY, 0, 0);
