/* SPDX-FileCopyrightText: Copyright (c) 2026 RAKwireless */
/* SPDX-License-Identifier: Apache-2.0 */
#include <zephyr/ztest.h>
#include <rzi/init.h>
#include <rzi/lorawan/lorawan.h>
#include <rzi/storage/storage.h>
#include <string.h>
#include "backend/lorawan_backend.h"
#include "lorawan_priv.h"

extern enum rzi_lorawan_region fake_region;
extern unsigned int fake_network_sets;
extern unsigned int fake_network_fail_at;
extern struct rzi_lorawan_join_otaa fake_otaa;
extern struct rzi_lorawan_credentials_ops fake_credentials_ops;
extern unsigned int fake_otaa_calls;
extern unsigned int fake_otaa_fail_at;
static const uint8_t boot_dev_eui[8] = {0x15};
static const uint8_t boot_join_eui[8] = {0x26};
static const uint8_t boot_key[16] = {0x51};
static unsigned int applied_at_write;
static const char *last_write_key;
static bool fail_write;
static bool fail_marker_read;
static const char *fail_delete_key;
static unsigned int deletes;
static const struct rzi_lorawan_join_otaa empty_otaa;
static unsigned int reads;
static unsigned int writes;
int __real_rzi_storage_read(const char *ns, const char *key, void *value, size_t size);
int __real_rzi_storage_delete(const char *ns, const char *key);

int __wrap_rzi_storage_read(const char *ns, const char *key, void *value, size_t size)
{
	reads++;
	if (fail_marker_read && strcmp(key, "clearing") == 0) {
		return -RZI_ERR_IO;
	}
	return __real_rzi_storage_read(ns, key, value, size);
}

int __wrap_rzi_storage_delete(const char *ns, const char *key)
{
	if (strcmp(ns, "lorawan") == 0) {
		deletes++;
		zassert_mem_equal(&fake_otaa, &empty_otaa, sizeof(fake_otaa));
		if (fail_delete_key != NULL && strcmp(key, fail_delete_key) == 0) {
			return -RZI_ERR_IO;
		}
	}
	return __real_rzi_storage_delete(ns, key);
}

int __real_rzi_storage_write(const char *ns, const char *key, const void *value, size_t size);

int __wrap_rzi_storage_write(const char *ns, const char *key, const void *value, size_t size)
{
	last_write_key = key;
	applied_at_write = fake_otaa_calls;
	writes++;
	return fail_write ? -RZI_ERR_IO : __real_rzi_storage_write(ns, key, value, size);
}

extern unsigned int fake_csma_sets;
extern unsigned int fake_csma_fail_at;
static const struct rzi_lorawan_csma_params saved_csma = {3, false, 4};

static void verify_csma(void)
{
	struct rzi_lorawan_csma_params params;
	bool enabled;

	zassert_ok(rzi_lorawan_get_csma(&enabled));
	zassert_true(enabled);
	zassert_ok(rzi_lorawan_get_csma_params(&params));
	zassert_equal(params.max_channel_changes, 3);
	zassert_false(params.backoff_enabled);
	zassert_equal(params.max_backoffs, 4);
}

static void test_csma_commit(void)
{
	struct rzi_lorawan_csma_params other = {1, true, 6};

	zassert_ok(rzi_lorawan_set_csma_params(&saved_csma));
	zassert_ok(rzi_lorawan_set_csma(true));
	zassert_ok(rzi_lorawan_set_region(RZI_LORAWAN_REGION_AU_915));
	verify_csma();
	unsigned int saved = writes;
	unsigned int calls = fake_csma_sets;

	other.max_backoffs = 7;
	zassert_equal(rzi_lorawan_set_csma_params(&other), -RZI_ERR_INVALID);
	other.max_backoffs = 6;
	zassert_equal(fake_csma_sets, calls);
	fake_csma_fail_at = calls + 1;
	zassert_equal(rzi_lorawan_set_csma_params(&other), -RZI_ERR_IO);
	zassert_ok(rzi_lorawan_set_csma_params(&saved_csma));
	zassert_ok(rzi_lorawan_set_csma(true));
	zassert_equal(writes, saved);
	fail_write = true;
	zassert_equal(rzi_lorawan_set_csma(false), -RZI_ERR_IO);
	zassert_equal(rzi_lorawan_set_csma_params(&other), -RZI_ERR_IO);
	verify_csma();
	fake_csma_fail_at = fake_csma_sets + 2;
	zassert_equal(rzi_lorawan_set_csma_params(&other), -RZI_ERR_IO);
	fail_write = false;
	zassert_ok(rzi_lorawan_set_csma(true));
	zassert_equal(rzi_lorawan_join(), -RZI_ERR_NOT_READY);
	zassert_ok(rzi_lorawan_set_csma_params(&saved_csma));
	verify_csma();
}

static void verify_network_settings(void)
{
	bool enabled;
	int16_t threshold;
	uint32_t duration;

	zassert_ok(rzi_lorawan_get_public_network(&enabled));
	zassert_false(enabled);
	zassert_ok(rzi_lorawan_get_lbt(&enabled));
	zassert_true(enabled);
	zassert_ok(rzi_lorawan_get_lbt_rssi(&threshold));
	zassert_equal(threshold, -95);
	zassert_ok(rzi_lorawan_get_lbt_scan_time(&duration));
	zassert_equal(duration, 11);
}

static void provision_network(void)
{
	zassert_ok(rzi_lorawan_set_public_network(false));
	zassert_ok(rzi_lorawan_set_lbt_rssi(-95));
	zassert_ok(rzi_lorawan_set_lbt_scan_time(11));
	zassert_ok(rzi_lorawan_set_lbt(true));
}

static void test_network_commit(void)
{
	unsigned int saved;
	const uint8_t payload = 1;

	provision_network();
	zassert_ok(rzi_lorawan_set_lbt(false));
	zassert_ok(rzi_lorawan_set_lbt(true));
	verify_network_settings();
	saved = writes;
	provision_network();
	zassert_equal(writes, saved);

	fake_network_fail_at = fake_network_sets + 1;
	zassert_equal(rzi_lorawan_set_public_network(true), -RZI_ERR_IO);
	zassert_equal(writes, saved);
	verify_network_settings();

	fail_write = true;
	zassert_equal(rzi_lorawan_set_public_network(true), -RZI_ERR_IO);
	zassert_equal(rzi_lorawan_set_lbt(false), -RZI_ERR_IO);
	zassert_equal(rzi_lorawan_set_lbt_rssi(-75), -RZI_ERR_IO);
	zassert_equal(rzi_lorawan_set_lbt_scan_time(8), -RZI_ERR_IO);
	verify_network_settings();

	fake_network_fail_at = fake_network_sets + 2;
	zassert_equal(rzi_lorawan_set_public_network(true), -RZI_ERR_IO);
	fail_write = false;
	zassert_equal(rzi_lorawan_join(), -RZI_ERR_NOT_READY);
	zassert_ok(rzi_lorawan_set_lbt(true));
	zassert_equal(rzi_lorawan_join(), -RZI_ERR_NOT_READY);
	zassert_equal(rzi_lorawan_send(1, &payload, sizeof(payload), RZI_LORAWAN_MSG_UNCONFIRMED),
		      -RZI_ERR_NOT_READY);
	zassert_ok(rzi_lorawan_set_public_network(false));
	zassert_equal(rzi_lorawan_send(1, &payload, sizeof(payload), RZI_LORAWAN_MSG_UNCONFIRMED),
		      -RZI_ERR_NOT_JOINED);
	fake_network_fail_at = fake_network_sets + 1;
	zassert_equal(rzi_lorawan_set_region(RZI_LORAWAN_REGION_EU_868), -RZI_ERR_IO);
	zassert_equal(fake_region, RZI_LORAWAN_REGION_AU_915);
	verify_network_settings();
	zassert_ok(rzi_lorawan_set_region(RZI_LORAWAN_REGION_EU_868));
	verify_network_settings();
	zassert_ok(rzi_lorawan_set_region(RZI_LORAWAN_REGION_AU_915));
	fail_write = true;
	zassert_equal(rzi_lorawan_set_region(RZI_LORAWAN_REGION_EU_868), -RZI_ERR_IO);
	fail_write = false;
	verify_network_settings();
	zassert_equal(fake_region, RZI_LORAWAN_REGION_AU_915);
}

static void test_otaa_commit(void)
{
	const uint8_t key[16] = {0x12};
	const uint8_t other[16] = {0x34};
	struct rzi_lorawan_join_config config;
	unsigned int before = fake_otaa_calls;
	unsigned int saved;

	zassert_ok(rzi_lorawan_set_app_key(key, sizeof(key)));
	zassert_equal(strcmp(last_write_key, "appkey"), 0);
	zassert_equal(applied_at_write, before + 1);
	zassert_mem_equal(fake_otaa.network_key, key, sizeof(key));
	zassert_mem_equal(fake_otaa.application_key, key, sizeof(key));
	saved = writes;
	zassert_equal(rzi_lorawan_set_nwk_key(other, sizeof(other)), -RZI_ERR_NOT_SUPPORTED);
	zassert_equal(fake_otaa_calls, before + 1);
	zassert_ok(rzi_lorawan_set_app_key(key, sizeof(key)));
	zassert_equal(writes, saved);
	fake_otaa_fail_at = fake_otaa_calls + 1;
	zassert_equal(rzi_lorawan_set_app_key(other, sizeof(other)), -RZI_ERR_IO);
	zassert_equal(writes, saved);
	zassert_mem_equal(fake_otaa.network_key, key, sizeof(key));

	fail_write = true;
	fake_otaa_fail_at = fake_otaa_calls + 2;
	zassert_equal(rzi_lorawan_set_gen_app_key(other, sizeof(other)), -RZI_ERR_IO);
	fail_write = false;
	zassert_equal(rzi_lorawan_join(), -RZI_ERR_NOT_READY);
	zassert_ok(rzi_lorawan_set_app_eui(boot_join_eui, sizeof(boot_join_eui)));
	zassert_equal(strcmp(last_write_key, "joineui"), 0);
	zassert_equal(rzi_lorawan_join(), -RZI_ERR_NOT_READY);
	zassert_ok(rzi_lorawan_set_gen_app_key(other, sizeof(other)));
	zassert_equal(strcmp(last_write_key, "genappkey"), 0);
	zassert_mem_equal(fake_otaa.network_key, key, sizeof(key));
	zassert_mem_equal(fake_otaa.application_key, other, sizeof(other));
	zassert_ok(rzi_lorawan_credentials_build_config(RZI_LORAWAN_REGION_EU_868, &config));
	zassert_equal(config.activation, RZI_LORAWAN_ACTIVATION_OTAA);
}

static void test_credential_write_failure(void)
{
	uint8_t old_key[16];
	uint8_t new_key[16];
	uint8_t actual[16];
	uint8_t old_eui[8];
	uint8_t new_eui[8];
	enum rzi_lorawan_activation mode;
	uint32_t addr;

	memset(old_key, 0x11, sizeof(old_key));
	memset(new_key, 0x22, sizeof(new_key));
	memset(old_eui, 0x33, sizeof(old_eui));
	memset(new_eui, 0x44, sizeof(new_eui));
	unsigned int saved = writes;

	zassert_ok(rzi_lorawan_set_dev_eui(old_eui, sizeof(old_eui)));
	zassert_equal(writes, saved + 1);
	zassert_equal(strcmp(last_write_key, "deveui"), 0);
	zassert_ok(rzi_lorawan_set_app_eui(old_eui, sizeof(old_eui)));
	zassert_equal(writes, saved + 2);
	zassert_equal(strcmp(last_write_key, "joineui"), 0);
	zassert_ok(rzi_lorawan_set_app_key(old_key, sizeof(old_key)));
	zassert_equal(writes, saved + 3);
	zassert_equal(strcmp(last_write_key, "appkey"), 0);
	zassert_ok(rzi_lorawan_set_gen_app_key(old_key, sizeof(old_key)));
	zassert_equal(writes, saved + 4);
	zassert_equal(strcmp(last_write_key, "genappkey"), 0);
	zassert_ok(rzi_lorawan_set_nwk_skey(old_key, sizeof(old_key)));
	zassert_ok(rzi_lorawan_set_app_skey(old_key, sizeof(old_key)));
	zassert_ok(rzi_lorawan_set_dev_addr(0x01020304));
	zassert_ok(rzi_lorawan_set_activation(RZI_LORAWAN_ACTIVATION_ABP));
	fail_write = true;
	zassert_equal(rzi_lorawan_set_dev_eui(new_eui, sizeof(new_eui)), -RZI_ERR_IO);
	zassert_equal(rzi_lorawan_set_app_eui(new_eui, sizeof(new_eui)), -RZI_ERR_IO);
	zassert_equal(rzi_lorawan_set_app_key(new_key, sizeof(new_key)), -RZI_ERR_IO);
	zassert_equal(rzi_lorawan_set_gen_app_key(new_key, sizeof(new_key)), -RZI_ERR_IO);
	zassert_equal(rzi_lorawan_set_nwk_skey(new_key, sizeof(new_key)), -RZI_ERR_IO);
	zassert_equal(rzi_lorawan_set_app_skey(new_key, sizeof(new_key)), -RZI_ERR_IO);
	zassert_equal(rzi_lorawan_set_dev_addr(0x11223344), -RZI_ERR_IO);
	zassert_equal(rzi_lorawan_set_activation(RZI_LORAWAN_ACTIVATION_OTAA), -RZI_ERR_IO);
	fail_write = false;
	zassert_mem_equal(fake_otaa.dev_eui, old_eui, sizeof(old_eui));
	zassert_mem_equal(fake_otaa.join_eui, old_eui, sizeof(old_eui));
	zassert_mem_equal(fake_otaa.network_key, old_key, sizeof(old_key));
	zassert_mem_equal(fake_otaa.application_key, old_key, sizeof(old_key));
	zassert_ok(rzi_lorawan_get_dev_eui(actual, sizeof(old_eui)));
	zassert_mem_equal(actual, old_eui, sizeof(old_eui));
	zassert_ok(rzi_lorawan_get_app_eui(actual, sizeof(old_eui)));
	zassert_mem_equal(actual, old_eui, sizeof(old_eui));
	zassert_ok(rzi_lorawan_get_app_key(actual, sizeof(actual)));
	zassert_mem_equal(actual, old_key, sizeof(actual));
	zassert_ok(rzi_lorawan_get_gen_app_key(actual, sizeof(actual)));
	zassert_mem_equal(actual, old_key, sizeof(actual));
	zassert_ok(rzi_lorawan_get_nwk_skey(actual, sizeof(actual)));
	zassert_mem_equal(actual, old_key, sizeof(actual));
	zassert_ok(rzi_lorawan_get_app_skey(actual, sizeof(actual)));
	zassert_mem_equal(actual, old_key, sizeof(actual));
	zassert_ok(rzi_lorawan_get_dev_addr(&addr));
	zassert_equal(addr, 0x01020304);
	zassert_ok(rzi_lorawan_get_activation(&mode));
	zassert_equal(mode, RZI_LORAWAN_ACTIVATION_ABP);
}

/* Simulate a restart after DevEUI was deleted, before AppKey was deleted.
 * Run before the first LoRaWAN access on a fresh flash image.
 */
static void test_interrupted_clear(void)
{
	uint8_t marker = 1;
	uint8_t key[16];
	bool confirmed;

	zassert_ok(rzi_storage_write("lorawan", "appkey", boot_key, sizeof(boot_key)));
	zassert_ok(rzi_storage_write("lorawan", "clearing", &marker, sizeof(marker)));
	fail_marker_read = true;
	zassert_equal(rzi_lorawan_get_app_key(key, sizeof(key)), -RZI_ERR_IO);
	zassert_equal(deletes, 0);
	fail_marker_read = false;

	fail_delete_key = "appkey";
	zassert_equal(rzi_lorawan_set_confirmed(true), -RZI_ERR_IO);
	zassert_equal(rzi_lorawan_get_app_key(key, sizeof(key)), -RZI_ERR_IO);
	zassert_ok(rzi_storage_read("lorawan", "clearing", &marker, sizeof(marker)));
	zassert_ok(rzi_storage_read("lorawan", "appkey", key, sizeof(key)));
	zassert_equal(rzi_storage_read("lorawan", "cfm", &marker, 1), -RZI_ERR_NOT_FOUND);

	fail_delete_key = NULL;
	zassert_ok(rzi_lorawan_set_confirmed(true));
	zassert_ok(rzi_lorawan_get_confirmed(&confirmed));
	zassert_true(confirmed);
	zassert_equal(rzi_lorawan_get_app_key(key, sizeof(key)), -RZI_ERR_NO_DATA);
	zassert_equal(rzi_storage_read("lorawan", "appkey", key, sizeof(key)), -RZI_ERR_NOT_FOUND);
	zassert_equal(rzi_storage_read("lorawan", "clearing", &marker, 1), -RZI_ERR_NOT_FOUND);
}

static void test_channel_default_and_failed_clear(void)
{
	uint16_t mask[RZI_LORAWAN_CHANNEL_MASK_WORDS] = {1};
	uint16_t actual[RZI_LORAWAN_CHANNEL_MASK_WORDS];
	bool set;

	zassert_ok(rzi_lorawan_credentials_set_channel_mask(mask));
	fail_write = true;
	zassert_equal(rzi_lorawan_credentials_set_channel_mask(NULL), -RZI_ERR_IO);
	fail_write = false;
	zassert_ok(rzi_lorawan_credentials_get_channel_mask(actual, &set));
	zassert_true(set);
	zassert_equal(actual[0], 1);
	zassert_ok(rzi_lorawan_credentials_set_channel_mask(NULL));
	zassert_ok(rzi_storage_read("lorawan", "chmask", actual, sizeof(actual)));
	zassert_equal(actual[0], 0);
	unsigned int before = deletes;
	unsigned int calls = fake_otaa_calls;
	struct rzi_lorawan_join_otaa previous = fake_otaa;
	struct rzi_lorawan_credentials_ops saved = fake_credentials_ops;

	/* Reject a clear before it changes either store if rollback is unavailable. */
	fake_credentials_ops.set_otaa_credentials = NULL;
	int rc = rzi_lorawan_clear_settings();

	fake_credentials_ops = saved;
	zassert_equal(rc, -RZI_ERR_NOT_SUPPORTED);
	zassert_equal(fake_otaa_calls, calls);
	zassert_equal(deletes, before);

	fake_otaa_fail_at = fake_otaa_calls + 1;
	zassert_equal(rzi_lorawan_clear_settings(), -RZI_ERR_IO);
	zassert_equal(fake_otaa_calls, calls + 2);
	zassert_mem_equal(&fake_otaa, &previous, sizeof(previous));
	zassert_equal(deletes, before);
	uint8_t marker;
	uint8_t key[16];
	bool confirmed;

	/* A failed marker write must not start deleting the saved configuration. */
	zassert_ok(rzi_lorawan_set_confirmed(true));
	fail_write = true;
	zassert_equal(rzi_lorawan_clear_settings(), -RZI_ERR_IO);
	fail_write = false;
	zassert_equal(deletes, before);
	zassert_equal(rzi_storage_read("lorawan", "clearing", &marker, 1), -RZI_ERR_NOT_FOUND);
	zassert_ok(rzi_storage_read("lorawan", "appkey", key, sizeof(key)));
	zassert_equal(rzi_lorawan_join(), -RZI_ERR_NOT_READY);

	fail_delete_key = "appkey";
	zassert_equal(rzi_lorawan_clear_settings(), -RZI_ERR_IO);
	zassert_mem_equal(&fake_otaa, &empty_otaa, sizeof(fake_otaa));
	zassert_ok(rzi_storage_read("lorawan", "clearing", &marker, 1));
	zassert_equal(marker, 1);
	zassert_equal(rzi_storage_read("lorawan", "cfm", &marker, 1), -RZI_ERR_NOT_FOUND);
	zassert_equal(rzi_lorawan_set_confirmed(true), -RZI_ERR_NOT_READY);
	zassert_equal(rzi_lorawan_get_confirmed(&confirmed), -RZI_ERR_NOT_READY);
	zassert_equal(rzi_lorawan_get_app_key(key, sizeof(key)), -RZI_ERR_NOT_READY);
	zassert_equal(rzi_lorawan_join(), -RZI_ERR_NOT_READY);

	fail_delete_key = "clearing";
	zassert_equal(rzi_lorawan_clear_settings(), -RZI_ERR_IO);
	zassert_equal(rzi_storage_read("lorawan", "appkey", key, sizeof(key)), -RZI_ERR_NOT_FOUND);
	zassert_ok(rzi_storage_read("lorawan", "clearing", &marker, 1));
	fail_delete_key = NULL;
	zassert_ok(rzi_lorawan_clear_settings());
	zassert_equal(rzi_storage_read("lorawan", "clearing", &marker, 1), -RZI_ERR_NOT_FOUND);
	zassert_equal(rzi_lorawan_join(), -RZI_ERR_NOT_READY);
}

static void verify_persistent_values(void)
{
	enum rzi_lorawan_region region;
	bool confirmed;
	uint8_t retries;
	uint32_t net_id;

	zassert_ok(rzi_lorawan_get_region(&region));
	zassert_equal(region, RZI_LORAWAN_REGION_AU_915);
	zassert_ok(rzi_lorawan_get_confirmed(&confirmed));
	zassert_true(confirmed);
	zassert_ok(rzi_lorawan_get_retries(&retries));
	zassert_equal(retries, 5);
	zassert_ok(rzi_lorawan_get_net_id(&net_id));
	zassert_equal(net_id, 0x123456);
}

ZTEST(rzi_lorawan_settings, test_service_owned_settings)
{
	enum rzi_lorawan_region region;
	bool bypass = true;
	bool confirmed;
	uint8_t retries;
	uint32_t net_id;
	uint8_t stored;
	uint8_t marker;
	unsigned int write_count;

	/* A second process using the same flash file must restore without AT. */
	int rc = rzi_storage_read("test", "boot", &marker, sizeof(marker));

	if (rc == 0) {
		uint8_t eui[8];

		verify_persistent_values();
		if (marker == 2) {
			/* The previous test image provisioned only the root key. */
			zassert_equal(rzi_lorawan_get_dev_eui(eui, sizeof(eui)), -RZI_ERR_NO_DATA);
			zassert_equal(rzi_lorawan_get_app_eui(eui, sizeof(eui)), -RZI_ERR_NO_DATA);
		} else {
			zassert_true(marker == 3 || marker == 4);
			zassert_ok(rzi_lorawan_get_dev_eui(eui, sizeof(eui)));
			zassert_mem_equal(eui, boot_dev_eui, sizeof(eui));
			zassert_ok(rzi_lorawan_get_app_eui(eui, sizeof(eui)));
			zassert_mem_equal(eui, boot_join_eui, sizeof(eui));
		}
		write_count = writes;
		fake_network_fail_at = fake_network_sets + 1;
		zassert_equal(rzi_init(), -RZI_ERR_IO);
		zassert_equal(rzi_lorawan_set_lbt(false), -RZI_ERR_NOT_READY);
		zassert_ok(rzi_init());
		zassert_equal(writes, write_count);
		zassert_ok(rzi_lorawan_get_join_backoff_bypass(&bypass));
		zassert_false(bypass);
		zassert_mem_equal(fake_otaa.network_key, boot_key, sizeof(boot_key));
		zassert_mem_equal(fake_otaa.application_key, boot_key, sizeof(boot_key));
		verify_network_settings();
		if (marker == 4) {
			verify_csma();
		}
		TC_PRINT("Restored public API settings after process restart\n");
		/* Only a completed provisioning cycle should mark the next boot. */
		zassert_ok(rzi_storage_delete("test", "boot"));
	} else {
		zassert_equal(rc, -RZI_ERR_NOT_FOUND);
		test_interrupted_clear();
		zassert_equal(rzi_lorawan_set_app_key(boot_key, sizeof(boot_key)),
			      -RZI_ERR_NOT_READY);
	}
	zassert_ok(rzi_lorawan_clear_settings());
	/* Only the LoRaWAN namespace supplies values. First reads never write defaults. */
	stored = 1;
	zassert_ok(rzi_storage_write("rzi", "cfm", &stored, sizeof(stored)));
	write_count = writes;
	zassert_ok(rzi_lorawan_get_region(&region));
	/* Clearing storage does not change the live region restored on boot. */
	zassert_equal(region, rc == 0 ? RZI_LORAWAN_REGION_AU_915 : RZI_LORAWAN_REGION_EU_868);
	zassert_ok(rzi_lorawan_get_confirmed(&confirmed));
	zassert_false(confirmed);
	zassert_ok(rzi_lorawan_get_retries(&retries));
	zassert_equal(retries, 0);
	zassert_equal(rzi_lorawan_get_net_id(&net_id), -RZI_ERR_NO_DATA);
	zassert_equal(writes, write_count);

	zassert_ok(rzi_init());
	zassert_ok(rzi_lorawan_set_region(RZI_LORAWAN_REGION_AU_915));
	zassert_ok(rzi_lorawan_set_confirmed(false));
	zassert_ok(rzi_lorawan_set_retries(5));
	zassert_ok(rzi_lorawan_set_net_id(0x123456));
	zassert_ok(rzi_lorawan_get_confirmed(&confirmed));
	zassert_false(confirmed);

	fail_write = true;
	zassert_equal(rzi_lorawan_set_confirmed(true), -RZI_ERR_IO);
	zassert_equal(rzi_lorawan_set_retries(2), -RZI_ERR_IO);
	zassert_equal(rzi_lorawan_set_net_id(0x654321), -RZI_ERR_IO);
	zassert_equal(rzi_lorawan_set_region(RZI_LORAWAN_REGION_EU_868), -RZI_ERR_IO);
	zassert_equal(fake_region, RZI_LORAWAN_REGION_AU_915);
	fail_write = false;
	zassert_ok(rzi_lorawan_get_confirmed(&confirmed));
	zassert_false(confirmed);
	zassert_ok(rzi_lorawan_get_retries(&retries));
	zassert_equal(retries, 5);
	zassert_ok(rzi_lorawan_get_net_id(&net_id));
	zassert_equal(net_id, 0x123456);
	zassert_ok(rzi_lorawan_get_region(&region));
	zassert_equal(region, RZI_LORAWAN_REGION_AU_915);
	zassert_equal(rzi_lorawan_set_retries(8), -RZI_ERR_INVALID);
	zassert_equal(rzi_lorawan_set_net_id(0x1000000), -RZI_ERR_INVALID);
	zassert_equal(rzi_lorawan_get_confirmed(NULL), -RZI_ERR_INVALID);
	zassert_equal(rzi_lorawan_get_retries(NULL), -RZI_ERR_INVALID);
	zassert_equal(rzi_lorawan_get_net_id(NULL), -RZI_ERR_INVALID);

	{
		unsigned int read_count = reads;

		write_count = writes;
		zassert_ok(rzi_lorawan_get_region(&region));
		zassert_ok(rzi_lorawan_get_confirmed(&confirmed));
		zassert_ok(rzi_lorawan_get_retries(&retries));
		zassert_ok(rzi_lorawan_get_net_id(&net_id));
		zassert_equal(reads, read_count, "cached getters accessed storage");
		zassert_ok(rzi_lorawan_set_retries(retries));
		zassert_ok(rzi_lorawan_set_confirmed(confirmed));
		zassert_equal(writes, write_count, "unchanged setters wrote storage");
	}
	test_network_commit();
	test_csma_commit();
	test_otaa_commit();
	test_credential_write_failure();
	test_channel_default_and_failed_clear();
	{
		enum rzi_lorawan_activation mode;
		bool enabled = false;
		uint8_t invalid = 2;

		zassert_ok(rzi_lorawan_get_activation(&mode));
		zassert_equal(mode, RZI_LORAWAN_ACTIVATION_OTAA);
		zassert_ok(rzi_storage_write("lorawan", "cfm", &invalid, 1));
		zassert_equal(rzi_lorawan_get_confirmed(&enabled), -RZI_ERR_BAD_MESSAGE);
		zassert_ok(rzi_lorawan_clear_settings());
		zassert_ok(rzi_lorawan_get_confirmed(&enabled));
		zassert_false(enabled);
	}

	zassert_equal(rzi_storage_read("lorawan", "csma", &stored, 1), -RZI_ERR_NOT_FOUND);
	zassert_equal(rzi_storage_read("lorawan", "csmap", &net_id, 3), -RZI_ERR_NOT_FOUND);
	zassert_equal(rzi_storage_read("lorawan", "pnm", &stored, 1), -RZI_ERR_NOT_FOUND);
	zassert_equal(rzi_storage_read("lorawan", "lbt", &stored, 1), -RZI_ERR_NOT_FOUND);
	zassert_equal(rzi_storage_read("lorawan", "lbtrssi", &net_id, 2), -RZI_ERR_NOT_FOUND);
	zassert_equal(rzi_storage_read("lorawan", "lbtscan", &net_id, 4), -RZI_ERR_NOT_FOUND);
	zassert_ok(rzi_storage_read("rzi", "cfm", &stored, sizeof(stored)));
	zassert_equal(stored, 1);
	zassert_ok(rzi_storage_delete("rzi", "cfm"));
	zassert_equal(rzi_storage_read("lorawan", "cfm", &stored, sizeof(stored)),
		      -RZI_ERR_NOT_FOUND);

	zassert_ok(rzi_lorawan_set_region(RZI_LORAWAN_REGION_AU_915));
	zassert_ok(rzi_lorawan_set_confirmed(true));
	zassert_ok(rzi_lorawan_set_retries(5));
	zassert_ok(rzi_lorawan_set_net_id(0x123456));
	zassert_ok(rzi_lorawan_set_dev_eui(boot_dev_eui, sizeof(boot_dev_eui)));
	zassert_ok(rzi_lorawan_set_app_eui(boot_join_eui, sizeof(boot_join_eui)));
	zassert_ok(rzi_lorawan_set_app_key(boot_key, sizeof(boot_key)));
	const uint8_t rejected_key[16] = {0x91};

	write_count = writes;
	zassert_equal(rzi_lorawan_set_nwk_key(rejected_key, sizeof(rejected_key)),
		      -RZI_ERR_NOT_SUPPORTED);
	zassert_equal(writes, write_count);
	provision_network();
	zassert_ok(rzi_lorawan_set_csma_params(&saved_csma));
	zassert_ok(rzi_lorawan_set_csma(true));
	/* The next boot must restore network settings without the test bypass. */
	write_count = writes;
	zassert_ok(rzi_lorawan_set_join_backoff_bypass(true));
	zassert_ok(rzi_lorawan_get_join_backoff_bypass(&bypass));
	zassert_true(bypass);
	zassert_equal(writes, write_count);
	marker = 4;
	zassert_ok(rzi_storage_write("test", "boot", &marker, sizeof(marker)));
	verify_persistent_values();
}

ZTEST_SUITE(rzi_lorawan_settings, NULL, NULL, NULL, NULL, NULL);
