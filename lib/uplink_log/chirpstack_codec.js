/* SPDX-FileCopyrightText: Copyright (c) 2026 RAKwireless */
/* SPDX-License-Identifier: Apache-2.0 */
/*
 * ChirpStack Device Profile codec for the 11-byte uplink log (FPort 101).
 *
 * Paste this whole file into:
 *   Device profiles → <profile> → Codec → Custom JavaScript functions
 *
 * Codec test input (boot report, fw 2.3.1.205, watchdog, RAK3172-F):
 *   { "fPort": 101, "bytes": [64, 3, 1, 2, 3, 1, 205, 47, 0, 0, 7] }
 *
 * The decoded object is a short summary, a header, and one payload group
 * (boot, periodic, event, config, custom, or unknown).
 * header.uplink_log_version is the log protocol version, not the firmware.
 *
 * Layout authority: uplink log structure definition v1.0.0 (version byte 0x40).
 * QuickJS ES2020. This file has no runtime dependencies.
 */

var UPLINK_LOG_FPORT = 101;
var UPLINK_LOG_SIZE = 11;

var DEVICE_CODE = {
	0x00: "unknown",
	0x01: "RAK4630",
	0x02: "RAK3172",
	0x03: "RAK3172-F",
	0x04: "RAK9105U",
	0x05: "RAK2461"
};

var LOG_TYPE = {
	0x01: "boot",
	0x02: "periodic",
	0x03: "event",
	0x04: "config",
	0xff: "custom"
};

var RESET_REASON = {
	0x0: "unknown",
	0x1: "power_on",
	0x2: "watchdog",
	0x3: "fuota"
};

var POWER_SOURCE = {
	0x0: "unknown",
	0x1: "battery",
	0x2: "external",
	0x3: "solar"
};

var CHARGING_STATUS = {
	0x0: "unknown",
	0x1: "not_charging",
	0x2: "charging",
	0x3: "full",
	0x4: "fault"
};

var EVENT_DOMAIN = {
	0x1: "power",
	0x2: "sensor",
	0x3: "communication",
	0x4: "system",
	0x5: "fuota"
};

var EVENT_CODE = {
	0x1: {
		0x01: "low_voltage",
		0x02: "temp_high_shutdown"
	},
	0x2: {
		0x01: "not_detected",
		0x02: "value_out_of_range",
		0x03: "init_failed",
		0x04: "crc_error",
		0x05: "disconnected"
	},
	0x3: {
		0x01: "downlink_decode_fail"
	},
	0x4: {
		0x01: "nvm_write_fail",
		0x02: "nvm_corrupt",
		0x03: "time_sync_fail",
		0x04: "time_sync_success"
	},
	0x5: {
		0x01: "started",
		0x02: "success",
		0x03: "fail",
		0x04: "rollback",
		0x05: "delta_apply_fail",
		0x06: "sign_fail",
		0x07: "flash_fail",
		0x08: "frag_incomplete",
		0x11: "hdr_invalid",
		0x12: "hdr_device",
		0x13: "hdr_version",
		0x14: "hdr_base",
		0x15: "hdr_length",
		0x16: "hdr_crc"
	}
};

/* Result codes from the structure definition, section 6.6.
 * 0x07 can be raised in TRANSFER or INSTALL; the frame does not say which.
 */
var FUOTA_RESULT = {
	0x03: { server_error: "E_FUOTA_OTHER", fail_step: "INSTALL" },
	0x04: { server_error: "E_BOOT_ROLLBACK", fail_step: "INSTALL" },
	0x05: { server_error: "E_PATCH", fail_step: "INSTALL" },
	0x06: { server_error: "E_SIGN", fail_step: "INSTALL" },
	0x07: { server_error: "E_FLASH", fail_step: "TRANSFER_OR_INSTALL" },
	0x08: { server_error: "E_FRAG_INCOMPLETE", fail_step: "TRANSFER" }
};

var CONFIG_STATUS = {
	0x0: "success",
	0x1: "fail"
};

var CONFIG_TYPE = {
	0x00: "undefined",
	0x01: "uplink_interval",
	0x02: "sample_strategy",
	0x20: "lora_adr",
	0x21: "lora_dr",
	0x40: "sensor_enable",
	0x41: "sensor_baudrate",
	0x42: "sensor_read_interval",
	0x60: "app_threshold_biz",
	0xff: "reserved"
};

function named(table, value, label, warnings) {
	if (Object.prototype.hasOwnProperty.call(table, value)) {
		return table[value];
	}
	warnings.push("unknown " + label + " 0x" + hexByte(value));
	return "unknown";
}

function hexByte(value) {
	var hex = (value & 0xff).toString(16);
	return hex.length < 2 ? "0" + hex : hex;
}

function hexSlice(bytes, start, length) {
	var out = "";
	var i;
	for (i = 0; i < length; i++) {
		out += hexByte(bytes[start + i]);
	}
	return out;
}

function u16le(lo, hi) {
	return (lo & 0xff) | ((hi & 0xff) << 8);
}

function i8(value) {
	value &= 0xff;
	return value > 127 ? value - 256 : value;
}

function joinNames(parts) {
	var out = "";
	var i;
	for (i = 0; i < parts.length; i++) {
		if (!parts[i]) {
			continue;
		}
		if (out.length) {
			out += ", ";
		}
		out += parts[i];
	}
	return out.length ? out : "none";
}

function copyFields(target, extra) {
	var key;
	if (!extra) {
		return;
	}
	for (key in extra) {
		if (Object.prototype.hasOwnProperty.call(extra, key)) {
			target[key] = extra[key];
		}
	}
}

function readHeader(bytes, warnings) {
	var version = bytes[0] & 0xff;
	var major = version >> 6;
	var minor = (version >> 3) & 0x07;
	var patch = version & 0x07;
	var deviceCode = bytes[1] & 0xff;
	var type = bytes[2] & 0xff;
	var typeName;

	if (major !== 1) {
		warnings.push("protocol major " + major + " decoded with layout 1.x");
	}
	typeName = named(LOG_TYPE, type, "type", warnings);
	return {
		version: major + "." + minor + "." + patch,
		deviceName: named(DEVICE_CODE, deviceCode, "device_code", warnings),
		typeName: typeName
	};
}

function readBoot(bytes, warnings) {
	var reason = (bytes[7] >> 4) & 0x0f;
	var caps = {
		fuota: ((bytes[7] >> 3) & 0x01) === 1,
		delta: ((bytes[7] >> 2) & 0x01) === 1,
		full: ((bytes[7] >> 1) & 0x01) === 1,
		rollback: (bytes[7] & 0x01) === 1,
		host_mcu: (bytes[8] & 0x01) === 1
	};
	var view = {
		fw_version: (bytes[3] & 0xff) + "." + (bytes[4] & 0xff) + "." +
			(bytes[5] & 0xff) + "." + (bytes[6] & 0xff),
		reset_reason: named(RESET_REASON, reason, "reset_reason", warnings),
		capabilities: joinNames([
			caps.fuota ? "fuota" : "",
			caps.delta ? "delta" : "",
			caps.full ? "full" : "",
			caps.rollback ? "rollback" : "",
			caps.host_mcu ? "host_mcu" : ""
		]),
		join_fail_count: bytes[10] & 0xff
	};
	return { view: view };
}

function readPeriodic(bytes, warnings) {
	var health = bytes[10] & 0xff;
	var source = (bytes[4] >> 6) & 0x03;
	var charging = (bytes[4] >> 3) & 0x07;
	var sensor = (health & 0x01) === 1;
	var power = (health & 0x02) === 2;
	var system = (health & 0x04) === 4;
	return {
		view: {
			count: bytes[3] & 0xff,
			power_source: named(POWER_SOURCE, source, "power_source", warnings),
			charging_status: named(CHARGING_STATUS, charging, "charging_status", warnings),
			voltage_mv: u16le(bytes[5], bytes[6]),
			rssi_dbm: (bytes[7] & 0xff) - 180,
			snr_db: i8(bytes[8]),
			tx_fail_count: bytes[9] & 0xff,
			health: joinNames([
				sensor ? "sensor" : "",
				power ? "power" : "",
				system ? "system" : ""
			])
		}
	};
}

function fuotaServer(code) {
	var result;
	if (code === 0x01) {
		return { server_status: "STARTED" };
	}
	if (code === 0x02) {
		return { server_status: "SUCCESS" };
	}
	if (code >= 0x11 && code <= 0x16) {
		return {
			server_status: "FAILED",
			server_error: "E_HEADER",
			server_error_subcode: code,
			fail_step: "INSTALL"
		};
	}
	if (Object.prototype.hasOwnProperty.call(FUOTA_RESULT, code)) {
		result = FUOTA_RESULT[code];
		return {
			server_status: "FAILED",
			server_error: result.server_error,
			fail_step: result.fail_step
		};
	}
	return {};
}

function readEvent(bytes, warnings) {
	var domain = bytes[5] & 0x0f;
	var code = bytes[6] & 0xff;
	var domainName = named(EVENT_DOMAIN, domain, "event domain", warnings);
	var codeName = "unknown";
	var codes;
	var view;
	var server = {};
	if (Object.prototype.hasOwnProperty.call(EVENT_CODE, domain)) {
		codes = EVENT_CODE[domain];
		if (Object.prototype.hasOwnProperty.call(codes, code)) {
			codeName = codes[code];
		} else {
			warnings.push("unknown event code 0x" + hexByte(code) + " for domain " + domainName);
		}
	}
	view = {
		elapsed_sec: u16le(bytes[3], bytes[4]),
		retry_count: (bytes[5] >> 4) & 0x0f,
		domain: domainName,
		code: codeName,
		event_data_hex: hexSlice(bytes, 7, 4)
	};
	if (domain === 0x05) {
		server = fuotaServer(code);
		copyFields(view, server);
		if (view.event_data_hex !== "00000000") {
			warnings.push("fuota event data is not zero");
		}
	}
	return {
		view: view,
		server: server
	};
}

function readConfig(bytes, warnings) {
	var status = bytes[5] & 0x0f;
	var configType = bytes[6] & 0xff;
	return {
		view: {
			elapsed_sec: u16le(bytes[3], bytes[4]),
			retry_count: (bytes[5] >> 4) & 0x0f,
			config_status: named(CONFIG_STATUS, status, "config_status", warnings),
			config_type: named(CONFIG_TYPE, configType, "config_type", warnings),
			object_id: bytes[7] & 0xff,
			value: u16le(bytes[9], bytes[10])
		}
	};
}

function summaryFor(info, body) {
	var view = body.view;
	var server;
	if (info.typeName === "boot") {
		return "boot | " + info.deviceName + " | fw " + view.fw_version +
			" | reset " + view.reset_reason + " | caps " + view.capabilities +
			" | join_fail " + view.join_fail_count;
	}
	if (info.typeName === "periodic") {
		return "periodic #" + view.count + " | " + info.deviceName + " | " + view.voltage_mv +
			" mV | RSSI " + view.rssi_dbm + " dBm | SNR " + view.snr_db +
			" dB | tx_fail " + view.tx_fail_count + " | health " + view.health;
	}
	if (info.typeName === "event") {
		server = body.server || {};
		return "event | " + view.domain + " / " + view.code + " | elapsed " + view.elapsed_sec +
			" s | retry " + view.retry_count +
			(server.server_status ? " | " + server.server_status +
				(server.server_error ? " " + server.server_error : "") : "");
	}
	if (info.typeName === "config") {
		return "config | " + view.config_type + " = " + view.value + " | object " +
			view.object_id + " | " + view.config_status;
	}
	return info.typeName + " | " + info.deviceName + " | " + view.payload_hex;
}

function decodeFrame(bytes, warnings) {
	var info = readHeader(bytes, warnings);
	var body;
	var data;
	if (info.typeName === "boot") {
		body = readBoot(bytes, warnings);
	} else if (info.typeName === "periodic") {
		body = readPeriodic(bytes, warnings);
	} else if (info.typeName === "event") {
		body = readEvent(bytes, warnings);
	} else if (info.typeName === "config") {
		body = readConfig(bytes, warnings);
	} else {
		body = { view: { payload_hex: hexSlice(bytes, 3, 8) } };
	}
	data = {
		summary: summaryFor(info, body),
		header: {
			uplink_log_version: info.version,
			device: info.deviceName,
			type: info.typeName
		}
	};
	data[info.typeName] = body.view;
	return data;
}

function withMessages(data, warnings, errors) {
	var out = { data: data };
	if (warnings && warnings.length) {
		out.warnings = warnings;
	}
	if (errors && errors.length) {
		out.errors = errors;
	}
	return out;
}

function decodeUplink(input) {
	var length;
	var warnings;
	if (!input || input.fPort === undefined || input.fPort === null) {
		return { data: {}, errors: ["fPort is required"] };
	}
	if (input.fPort !== UPLINK_LOG_FPORT) {
		return { data: {} };
	}
	length = input.bytes ? input.bytes.length : 0;
	if (!input.bytes || length !== UPLINK_LOG_SIZE) {
		return {
			data: {},
			errors: ["fPort 101 payload length " + length + ", expected 11"]
		};
	}
	warnings = [];
	return withMessages(decodeFrame(input.bytes, warnings), warnings, null);
}

function encodeDownlink(input) {
	return {
		bytes: [],
		errors: ["uplink log codec does not encode downlinks"]
	};
}

function decodeDownlink(input) {
	return { data: {} };
}
