.. zephyr:code-sample:: rzi_lorawan_fuota
   :name: RZI LoRaWAN FUOTA
   :relevant-api: rzi_lorawan rzi_fuota

   Join a LoRaWAN network and accept ChirpStack FUOTA deployments through RZI.

Overview
********

This sample starts the stack, waits until it is ready, joins, then sends an
uplink every 5 seconds. The application blocks on semaphores that the event
callback gives; callbacks only signal and print logs.
``rzi_lorawan_init()`` initializes FUOTA coordination when
``CONFIG_RZI_LORAWAN_FUOTA`` is enabled. The application registers FUOTA
callbacks to observe session state and completion, and skips its periodic
uplink while ``rzi_fuota_uplink_allowed()`` is false. RZI and the USP backend
handle clock sync and Class C multicast. Reconstructed bytes are written to
the MCUboot secondary slot. When the multicast window ends, RZI restores the
class that was active before the window. A descriptor 0 image reboots into
the test upgrade after StatusAns is sent, or after 30 seconds. A ``RAK0``
image stays in ``fuota_delta`` and the device keeps running.

Clock Synchronization (FPort 202), Remote Multicast Setup (FPort 200) and
Fragmentation (FPort 201) remain inside LoRa Basics Modem.

Provision AppKey through ``rzi_lorawan_set_app_key()`` and GenAppKey
through ``rzi_lorawan_set_gen_app_key()``. The latter must match the
ChirpStack device Gen App Key; applications do not construct private join
configuration structures.

Requirements
************

* An RZI RAK4631 (``rak4631/nrf52840/rzi``) or RAK3372-F (``rak3372_f``) with its LoRa antenna connected
* A LoRaWAN gateway and ChirpStack v4
* Device-profile application-layer packages enabled: Clock Sync v1,
  Remote Multicast Setup v1 and Fragmentation v1
* A short expected uplink interval in the device-profile, for example 5 s
* Valid OTAA identifiers, AppKey and GenAppKey

See ``doc/api/fuota.md`` for the ChirpStack deployment checklist and image-size
limits of the default LBM context partition.

Building
********

From the workspace root:

.. code-block:: console

   west build -p always -b rak4631/nrf52840/rzi --sysbuild rzi/samples/lorawan/fuota

For RAK3372-F use ``-b rak3372_f/stm32wle5xx``. The AT port is LPUART1.
Flash ``build/merged_rak3372_f_stm32wle5xx.hex``.

Credentials are in ``app.overlay``, with the same properties as
``samples/lorawan/periodical_uplink``; here GenAppKey is required.
Flash ``build/merged_rak4631_nrf52840_rzi.hex``. See ``doc/architecture/boot.md``.

FUOTA needs the secondary image slot. This sample builds for
``rak4631/nrf52840/rzi`` and ``rak3372_f`` (slot1 on the MX25L400).
``rak3172/stm32wle5xx/rzi`` is single-slot.

Expected output
***************

On RAK3172-F, the AT port runs at 115200 baud. Application diagnostics
start disabled on a device with no saved setting. Use these commands on
the unlocked AT port:

* ``AT+DEBUG`` displays the existing version, lock and echo information.
* ``AT+DEBUG=?`` reads the switch. ``AT+DEBUG?`` displays help.
* ``AT+DEBUG=1`` enables diagnostics and ``AT+DEBUG=0`` disables them.
  Both persist across reboot. A failed save returns an error and keeps
  the previous setting. Factory reset restores the default.

The deferred logger writes complete ``#LOG `` lines through the AT output
lock. Each line has a 160-byte content limit, with ``...`` marking
truncation. The next diagnostic record after a logger drop notification
includes the number of dropped messages. The selected sources are ``rzi_fuota_sample``, ``rzi_fuota``
and ``uplink_log_rzi``, up to INFO. AT responses, asynchronous events
and FPort 101 reports operate in both settings. MCUboot has its own
console. The following examples omit the diagnostic prefix and timestamp:

.. code-block:: console

   <inf> rzi_fuota_sample: RZI LoRaWAN FUOTA sample
   <inf> rzi_fuota_sample: Joining
   <inf> rzi_fuota_sample: Joined
   <inf> rzi_fuota_sample: Uplink sent

When ChirpStack starts a deployment, the multicast and fragmentation setup
arrives as downlinks, then:

.. code-block:: console

   <inf> rzi_fuota_sample: FUOTA transfer started
   <inf> rzi_fuota_sample: FUOTA transferring
   <inf> rzi_fuota_sample: FUOTA finished

The state line uses the ``enum rzi_fuota_state`` name: ``idle``, ``ready``,
``transferring``, ``complete``, ``failed`` or ``applying``.

Troubleshooting
***************

Joined, but no ``FUOTA transfer started``
   The device-profile does not enable all three application-layer packages,
   or the deployment has not reached the multicast session start time yet.

``FUOTA failed: RZI_ERR_*``
   The name comes from ``include/rzi/err.h``. Compare it with the deployment
   status in ChirpStack, and check the image-size limits in ``doc/api/fuota.md``.

Join problems
   See the troubleshooting section of ``samples/lorawan/periodical_uplink``.

Test payload
************

``test_payload/rzi-fuota-test.bin`` is a 4096-byte ChirpStack upload file.
It starts with the ASCII magic ``RZI1``. After a successful deployment the
``rzi_fuota`` log module prints ``FUOTA image head`` beginning ``52 5a 49 31``.

Regenerate it with:

.. code-block:: console

   python3 samples/lorawan/fuota/test_payload/gen_test_bin.py
