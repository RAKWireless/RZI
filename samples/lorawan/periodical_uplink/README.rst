.. zephyr:code-sample:: rzi_lorawan_periodical_uplink
   :name: RZI LoRaWAN periodical uplink
   :relevant-api: rzi_lorawan

   Join a LoRaWAN network and send periodic uplinks through the RZI C API.

Overview
********

This sample joins with OTAA and sends an unconfirmed counter on port 101.
It uses a single event callback, like the USP example.

1. Call ``rzi_init()`` from ``main()``. Supply the activation credentials and
   select the region. In the default build, the sample then enables ADR
   and selects Class A.
2. Call ``rzi_lorawan_join()`` once to start activation. If the request is
   rejected, log the error and return.
3. On ``JOINED``, send the first counter. After ``TXDONE`` reports the
   radio result, wait five seconds before sending the next counter.

The payload is a four-byte big-endian counter. It starts at 0 on every boot
and advances after each accepted request. Confirm reception on the network
server when testing these unconfirmed uplinks.

``LinkCheck request accepted`` means the request was queued. The later
``LINK_CHECK`` event reports the demodulation margin and gateway count, or
that no answer arrived. A rejected LinkCheck does not stop periodic uplinks.

It is the RZI counterpart of the usp_zephyr ``lbm/periodical_uplink`` sample,
without the user-button uplink on port 102.

``main()`` registers the callback, stores credentials, starts the LoRaWAN
service, and requests activation. Once the request is accepted, ``main()``
returns. The event callback and delayed work handle periodic uplinks.

LBM lifecycle
=============

The event sequence follows the LBM lifecycle:

.. list-table::
   :header-rows: 1

   * - Phase
     - Application action
   * - ``main()``
     - Store DevEUI, JoinEUI, keys, and OTAA activation; initialize the service.
   * - ``RESET``
     - Log the modem reset count.
   * - Before requesting activation
     - Set the session parameters and request activation.
   * - ``JOINED``
     - Start periodic uplinks.
   * - ``TXDONE``
     - Log ``SENT``, ``CONFIRMED``, or ``NOT_SENT`` and start the next interval.
   * - ``JOINFAIL``
     - Log this attempt and the current backoff while LBM continues joining.

``main()`` configures the session before requesting activation.
RZI applies supported settings before delivering ``JOINED``. A fixed
uplink data rate applies to the session and leaves the Join-Request rate
unchanged.

The reference sources in this workspace are
``modules/lib/usp/examples/main_examples/periodical_uplink_example/main_periodical_uplink.c``
and ``modules/lib/usp/protocols/lbm_lib/smtc_modem_core/smtc_modem.c``.
The LBM example uses its alarm API for periodic requests. This RZI sample
schedules Zephyr delayed work from ``TXDONE``. The backend
returns ``RZI_ERR_BUSY`` if an uplink is still pending.

After a failed join, the sample queries
``rzi_lorawan_get_join_backoff(&backoff_s)``. When a restriction remains, it
prints ``Join backoff remaining: N s``. This value is a snapshot of the
remaining join-backoff restriction, not the time until the next transmission.
It excludes LBM's random delay and other radio scheduling.
An unsupported query is skipped; other query failures are
logged. A zero value does not mean the next request transmits immediately.

A busy uplink submission is retried after 5 seconds. Rejected uplink requests
keep their counter. Periodic work stops if the device loses its session.
Restart the sample to join again after a runtime modem reset.

Callback events
===============

The ``on_event()`` switch in ``src/main.c`` shows the LoRaWAN events used by
this sample.

.. list-table::
   :header-rows: 1

   * - Purpose
     - Events
   * - Startup and lifecycle
     - ``RESET``
   * - Activation
     - ``JOINED``, ``JOINFAIL``
   * - Data
     - ``TXDONE``, ``DOWNDATA``
   * - Network and Class B diagnostics
     - ``LINK_CHECK``, ``LORAWAN_MAC_TIME``,
       ``CLASS_B_PING_SLOT_INFO``, ``CLASS_B_STATUS``
   * - Radio diagnostics
     - ``REGIONAL_DUTY_CYCLE``, ``NO_DOWNLINK_THRESHOLD``
   * - Errors
     - ``ERROR``

See the `LoRaWAN event mapping <../../../doc/api/lorawan.md#lbm-to-rzi-event-mapping>`_.

Requirements
************

* A supported board with its LoRa antenna connected:
  ``rak4631/nrf52840/rzi``, ``rak3172/stm32wle5xx/rzi``,
  ``rak3362/nrf54l15/cpuapp``, or ``rak3372_f/stm32wle5xx``
* A LoRaWAN gateway and network server in range
* An OTAA device registered on the network server

Configuration
*************

Credentials are in ``app.overlay``. The checked-in values are zeros;
replace them before a radio test:

.. list-table::
   :header-rows: 1

   * - Property
     - Meaning
   * - ``user-lorawan-device-eui``
     - DevEUI, 8 bytes, in the order the network server displays it
   * - ``user-lorawan-join-eui``
     - JoinEUI (AppEUI), 8 bytes
   * - ``user-lorawan-app-key``
     - AppKey, 16 bytes
   * - ``user-lorawan-gen_app-key``
     - GenAppKey, 16 bytes; only used by FUOTA, may stay zero here

The region is ``LORAWAN_REGION`` in ``src/main.c``. The checked-in value is
``RZI_LORAWAN_REGION_EU_868``. The device class is ``LORAWAN_CLASS`` in the
same file. Set it to ``RZI_LORAWAN_CLASS_A``, ``RZI_LORAWAN_CLASS_B``, or
``RZI_LORAWAN_CLASS_C``. The checked-in value is ``RZI_LORAWAN_CLASS_A``.
The uplink interval, port and retry delay are ``UPLINK_INTERVAL_MS``,
``UPLINK_PORT`` and ``RETRY_DELAY_MS`` in the same file.

The default ``prj.conf`` disables the LBM random transmit delay. The modem
still controls radio scheduling.
Use ``TXDONE`` timestamps to measure the actual transmit interval.

On each ``REGIONAL_DUTY_CYCLE`` transition, the sample queries the current
duty-cycle budget. It logs the remaining wait in milliseconds for
``limited`` or the available transmit airtime in milliseconds for ``clear``.
If the query fails, returns zero or no longer matches the event, the log
shows only the reported state.

These times are diagnostic. If the backend rejects a request as busy,
the sample retries after ``RETRY_DELAY_MS`` without waiting for a completion.

To validate the first business frame, set ``user-lorawan-data-rate`` and
``user-lorawan-join-dr`` in the local zephyr,user overlay. Select two legal
rates for the region. Use gateway metadata to compare the Join-Request and
first uplink rates with the two configured values.
To test ``user-lorawan-nb-trans`` with USP, select a fixed uplink rate so
the device controls the transmission count. Count transmissions with the
same frame counter after the LinkCheck exchange.
For Class B enable modem Class B, select class 1 in ``user-lorawan-class``
and optionally set ``user-lorawan-ping-slot``. Wait for ``CLASS_B: READY``
before scheduling the downlink. Class C uses class 2.

RF bench configuration
======================

The USP build enables ``CONFIG_SAMPLE_LORAWAN_RF_TEST`` by default. For
shielded or conducted tests in EU868 or RU864, this disables the regional
duty-cycle limit before joining. ``prj_rf_test.conf`` sets the same option
explicitly. To use the regional limit, set
``CONFIG_SAMPLE_LORAWAN_RF_TEST=n`` in an extra configuration fragment.
The RF test option is independent of the choice of ADR or fixed uplink rate.

Optional ABP bench configuration
================================

OTAA is the default. Create a private ``prejoin-abp.overlay`` using the
following template. Replace the address and both 16-byte placeholder keys
with the registered ABP session values.

.. code-block:: dts

   / {
       zephyr,user {
           user-lorawan-dev-addr = <0>;
           user-lorawan-nwk-skey = [00 00 00 00 00 00 00 00 00 00 00 00 00 00 00 00];
           user-lorawan-app-skey = [00 00 00 00 00 00 00 00 00 00 00 00 00 00 00 00];
           user-lorawan-data-rate = <5>;
       };
   };

.. code-block:: console

   west build --sysbuild -b rak4631/nrf52840/rzi -d build/prejoin-rak4631-abp rzi/samples/lorawan/periodical_uplink -- -Dperiodical_uplink_CONFIG_SAMPLE_LORAWAN_ABP=y "-Dperiodical_uplink_EXTRA_DTC_OVERLAY_FILE=$PWD/prejoin-abp.overlay"

Check the device's JOINED event, the first uplink rate at the gateway and
the matching counter on the network server.

Building
********

From the workspace root:

.. code-block:: console

   west build -p always -b rak4631/nrf52840/rzi --sysbuild rzi/samples/lorawan/periodical_uplink

For RAK3172, build and flash with J-Link:

.. code-block:: console

   west build --sysbuild -b rak3172/stm32wle5xx/rzi \
      -d build/uplink-rak3172-rzi rzi/samples/lorawan/periodical_uplink
   west flash -d build/uplink-rak3172-rzi -r jlink

RAK3172 uses LPUART1 on PA2/PA3 at 115200 baud for its console.

For RAK3172-F on the RAK3372-F carrier, use
``-b rak3372_f/stm32wle5xx``. For RAK3362, use
``-b rak3362/nrf54l15/cpuapp``. Use a separate build directory for each board.

Flash ``build/merged_<board>.hex``, for example
``build/merged_rak4631_nrf52840_rzi.hex``. It contains MCUboot and the signed
application. ``zephyr.hex`` alone has no bootloader. See ``doc/architecture/boot.md``.

Low-power variant
=================

The board configurations for RAK3172, RAK3172-F and RAK3362 also apply to
the normal build, so progress logs and periodic reporting remain available:

* RAK3172 and RAK3172-F enable system PM by default for applications and
  provide a 512-byte idle stack. Zephyr's native policy selects the STOP substate.
  They use SysTick while running and an LSE-clocked RTC
  counter as the low-power companion in STOP2. RTC subseconds provide a
  16384 Hz tick. Both boards supply this timer configuration and disable LPTIM1.
  Device PM suspends and resumes peripherals around system sleep.
* RAK3362 routes radio DIO1 (P0.01) through GPIO PORT sense. Runtime device
  PM suspends SPI22 between transfers. Radio interrupts are handled by the
  system workqueue so they can wait for the SPI bus to resume. UART20 is
  output-only and uses runtime PM to release it after logging; console input
  is unavailable in this sample.

The main thread returns after submitting the join request. Uplinks use delayed work and
the modem's own radio schedule. The interval starts when ``TXDONE`` arrives. The sample
never masks interrupts or enters a permanent measurement loop. These settings use
RAM-retaining sleep, not System OFF or STANDBY.

``prj_lowpower.conf`` removes logging, ``printk`` and the UART driver. The
silent variant retains the same join and uplink behavior and can be used to
measure current consumption without application log activity:

.. code-block:: console

   west build -p always -b rak4631/nrf52840/rzi --sysbuild rzi/samples/lorawan/periodical_uplink \
      -- -DEXTRA_CONF_FILE=prj_lowpower.conf

The firmware behaves the same but prints nothing. Check joins and uplinks on
the network server instead.

For example, build the silent RAK3172-F image with:

.. code-block:: console

   west build --sysbuild -b rak3372_f/stm32wle5xx \
      -d build/uplink-lowpower-rak3172-f rzi/samples/lorawan/periodical_uplink \
      -- -DEXTRA_CONF_FILE=prj_lowpower.conf

Compare the normal and silent builds on hardware with the debugger
disconnected. Verify repeated uplinks, RX1/RX2 downlinks and elapsed time
across STOP2. RTC subseconds add power consumption.

Expected output
***************

Open the console UART (``zephyr,console`` in the board devicetree) at 115200
baud. A default build in EU868 prints the following after reset. The
example omits timestamps.

.. code-block:: console

   *** Booting Zephyr OS build ... ***
   <inf> rzi_periodical_uplink: RZI LoRaWAN periodical uplink (5000 ms) sample
   <wrn> rzi_periodical_uplink: RF test: regional duty-cycle limiting disabled
   <inf> rzi_periodical_uplink: Join request accepted
   <inf> rzi_periodical_uplink: Joined
   <inf> rzi_periodical_uplink: Uplink 0 accepted on port 101
   <inf> rzi_periodical_uplink: TXDONE: SENT
   <inf> rzi_periodical_uplink: Uplink 1 accepted on port 101
   <inf> rzi_periodical_uplink: TXDONE: SENT

For this unconfirmed uplink, ``SENT`` means the transmission completed
without a network ACK. It does not confirm delivery.
The next request is scheduled five seconds after ``TXDONE``. The server shows
payloads such as ``00000000`` and ``00000001``. When the network server queues
a downlink, the next uplink is followed by a line such as:

.. code-block:: console

   <inf> rzi_periodical_uplink: DOWNDATA: port 2, 3 bytes, RSSI -45 dBm, SNR 9 dB

MCUboot prints its own lines before the Zephyr banner. LoRa Basics Modem
traces stay off unless ``CONFIG_USP_LOG_LEVEL_INF=y`` is set.

Class B on hardware
*******************

With the USP backend, enable ``CONFIG_LORA_BASICS_MODEM_CLASS_B=y`` in the
build configuration and set ``LORAWAN_CLASS`` to ``RZI_LORAWAN_CLASS_B``.
LoRa Basics Modem handles the PingSlotInfo exchange internally when needed.

* ``CLASS_B: READY``: The modem reports that Class B is ready.
* ``CLASS_B: NOT_READY``: Class B is no longer ready or has been deselected.

The sample does not log intermediate states. Periodic uplinks do not wait
for Class B to become ready.

Troubleshooting
***************

Failed calls print an ``RZI_ERR_*`` name from ``include/rzi/err.h``.

``JOINFAIL`` repeats
   LBM continues to schedule attempts. Check that DevEUI, JoinEUI and AppKey
   match the server byte for byte, that the region matches the gateway, and
   that the gateway is online. Replace the placeholder zero keys before testing.

Configuration or initialization fails right after boot
   The log identifies the failed API call and its RZI error. For
   ``rzi_lorawan_set_dev_eui`` or ``rzi_lorawan_set_app_key``, check the
   property lengths in ``app.overlay``. For ``rzi_lorawan_set_region``, check
   ``LORAWAN_REGION`` in ``src/main.c``.

``CLASS_B: READY`` is missing after joining
   Check that the gateway transmits beacons and that the device can receive them.

``Uplink request busy; retry scheduled``
   The stack is still busy. The same counter is retried after 5 seconds.
   Other request errors are logged and stop the periodic work until a
   new session is ready.

No ``TXDONE`` for an accepted request
   The sample waits for the result before scheduling another uplink.
   Check the modem and callback logs for errors and the server logs for
   receipt. The outcome remains unknown until you can verify it.

No output at all
   The board was flashed with ``zephyr.hex`` instead of the merged image, the
   terminal is on the wrong port or baud rate, or the low-power variant is
   installed.
