.. zephyr:code-sample:: rzi_lorawan_fuota
   :name: RZI LoRaWAN FUOTA
   :relevant-api: rzi_lorawan rzi_fuota

   Join a LoRaWAN network and accept ChirpStack FUOTA deployments through RZI.

Overview
********

After joining, the sample attempts an unconfirmed FPort 1 uplink every
15 seconds while FUOTA permits business traffic. Each successful join starts
a 60-second timer for FPort 101. When it expires, the queued boot report has
priority over business traffic, followed by pending FUOTA results according
to the log acknowledgment and retry policy. After the boot report is acknowledged
or exhausts its retries, the first FUOTA result (FPort 101, type 0x03) becomes
eligible for transmission five seconds later. Image confirmation still occurs
as soon as the sample joins.
``rzi_init()`` initializes FUOTA coordination when
``CONFIG_RZI_LORAWAN_FUOTA`` is enabled. The application registers FUOTA
callbacks to observe session state and completion, and skips its periodic
uplink while ``rzi_fuota_uplink_allowed()`` is false. RZI and the USP backend
handle clock sync and Class C multicast. At the natural multicast timeout,
an original Class A device polls for fragment status for up to 35 seconds.
An original Class C device restores unicast RXC and listens for up to 35
seconds for a reconstructed package. A locally transmitted FragStatusAns can
end either wait early. A valid full image requests a test upgrade. A valid
``RAK0`` package first restores the image into the secondary slot. A rejected
header triggers a plain reboot after the sample saves the failure. Incomplete
reception follows the status exchange, then the device saves the failure,
reboots without swapping images and reports it after rejoining.

Clock Synchronization (FPort 202), Remote Multicast Setup (FPort 200) and
Fragmentation (FPort 201) remain inside LoRa Basics Modem.

Use the AT port to set ``AT+DEVEUI``, ``AT+APPEUI`` and ``AT+APPKEY``.
If the ChirpStack Gen App Key differs from AppKey, provision it with
``AT+GENAPPKEY`` before joining. The sample stores credentials in NVS.
See the AT sample for the command format.

Requirements
************

* An RZI RAK4631 (``rak4631/nrf52840/rzi``) or RAK3372-F (``rak3372_f``) with its LoRa antenna connected
* A LoRaWAN gateway and ChirpStack v4
* Device-profile application-layer packages enabled: Clock Sync v1,
  Remote Multicast Setup v1 and Fragmentation v1
* An expected uplink interval of 15 seconds in the device profile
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

The sample reads the stored credentials and region through RZI.
RAK3372-F uses scratch swap. This sample sets
``CONFIG_RZI_MCUBOOT_DEFER_CONFIRM=y`` so that a trial image is confirmed
only after the journal is available and the device joins LoRaWAN.
Resetting before confirmation allows rollback. Install matching MCUboot
and application images together when migrating from overwrite-only mode.

RAK4631 uses overwrite-only upgrades. Flash
``build/merged_rak4631_nrf52840_rzi.hex``. See ``doc/architecture/boot.md``.

FUOTA needs the secondary image slot. This sample builds for
``rak4631/nrf52840/rzi`` and ``rak3372_f`` (slot1 on the MX25L400).
``rak3172/stm32wle5xx/rzi`` is single-slot.

MCUboot SMP serial recovery on RAK3372-F
****************************************

RAK3372-F enables MCUboot serial recovery by default across all samples.
Set ``SB_CONFIG_RZI_MCUBOOT_SERIAL_DFU=n`` to omit serial SMP, double-reset
entry and the LED2 indicator. MCUboot still records trial results in retained
SRAM, and LoRaWAN FUOTA remains available in this sample.

With serial recovery enabled, send ``AT+BOOT`` on the unlocked AT port at
the current baud rate. Wait for ``OK``, close the terminal and connect an
SMP client at 115200 baud when LED2 stays on. This requires a matching
MCUboot build that accepts application requests.

The legacy ``SB_CONFIG_RZI_FUOTA_SERIAL_DFU=n`` option still works in this
sample. An explicit ``SB_CONFIG_RZI_MCUBOOT_SERIAL_DFU`` value takes precedence.

.. code-block:: console

   west build -p always -b rak3372_f/stm32wle5xx --sysbuild rzi/samples/lorawan/fuota -- -DSB_CONFIG_RZI_MCUBOOT_SERIAL_DFU=n

With recovery enabled, LPUART1 is exposed by the board's USB-to-UART bridge at
115200 baud. Press and release the physical RESET button twice within 500 ms
to enter recovery, then open the port with an
SMP client. LED2 (PA1) lights during the double-reset window. After a single
RESET press, it turns off and MCUboot starts the FUOTA application when the
window expires. LED2 stays on in recovery. Close the AT terminal before
opening the SMP connection. After 30 idle seconds in recovery, MCUboot resets.
With no bootable image it stays in recovery.

Upload and verify on Windows
============================

With Go installed, use this command to install ``mcumgr``.

.. code-block:: powershell

   go install github.com/apache/mynewt-mcumgr-cli/mcumgr@latest

Use the application binary ``fuota/zephyr/zephyr.signed.bin`` from the sysbuild
output directory. It must be signed with a key accepted by the installed
MCUboot. The merged HEX file contains both images and is for a debugger such as
J-Link.

Set the port and image path before entering recovery. The example uses
``COM17`` and the default ``build`` directory. Close the AT terminal, double-tap
RESET and wait for LED2 to stay on. Run the first ``image list`` to check the
current slot contents before uploading.

.. code-block:: powershell

   $serial = 'dev=COM17,baud=115200,mtu=512'
   $image = 'build\fuota\zephyr\zephyr.signed.bin'
   mcumgr --conntype serial --connstring $serial image list
   mcumgr --conntype serial --connstring $serial image upload -n 2 $image
   mcumgr --conntype serial --connstring $serial image list

Use ``-n 2`` to write slot1 and preserve the running application in slot0. The
default upload target is slot0. An upload to slot1 replaces its existing data,
so finish any pending LoRaWAN FUOTA update before using the shared slot. Check
that the upload reaches 100% and that the final ``image list`` shows the expected
version and hash for ``slot=1``. If LED2 goes out between commands, double-tap
RESET again to re-enter recovery.

Trial boot a new image
======================

For a trial boot, use a new image whose hash differs from slot0. Copy the hash
shown for slot1 in the final image list and use it in ``image test``.

.. code-block:: powershell

   $slot1Hash = 'replace-with-slot1-hash'
   mcumgr --conntype serial --connstring $serial image test $slot1Hash
   mcumgr --conntype serial --connstring $serial reset

MCUboot swaps in the staged image for a trial boot. The FUOTA application
confirms it after successfully joining LoRaWAN. If it resets before
confirmation, MCUboot reverts to the previous image on the next boot. To
finish an upload-only check and boot the current application, run ``reset``
without ``image test``.

Expected output
***************

On RAK3372-F, the AT port runs at 115200 baud. Application diagnostics
start disabled on a device with no saved setting. Use these commands on
the unlocked AT port:

* ``AT+DEBUG`` displays the existing version, lock and echo information.
* ``AT+DEBUG=?`` reads the switch. ``AT+DEBUG?`` displays help.
* ``AT+DEBUG=1`` enables diagnostics and ``AT+DEBUG=0`` disables them.
  Both persist across reboot. A failed save returns an error and keeps
  the previous setting. Factory reset restores the default.

The deferred logger writes lines prefixed with ``#LOG`` and a space through the AT output
lock. Each line has a 160-byte content limit, with ``...`` marking
truncation. The next diagnostic record after a logger drop notification
includes the number of dropped messages. The selected sources are ``rzi_fuota_sample``, ``rzi_fuota``
and ``uplink_log_rzi``, up to INFO. AT responses, asynchronous events
and FPort 101 reports operate in both settings. The following examples omit
the diagnostic prefix and timestamp:

.. code-block:: console

   <inf> rzi_fuota_sample: RZI LoRaWAN FUOTA sample
   <inf> rzi_fuota_sample: Joining
   <inf> rzi_fuota_sample: Joined
   <inf> rzi_fuota_sample: TXDONE_SENT

When ChirpStack starts a deployment, the multicast and fragmentation setup
arrives as downlinks, then:

.. code-block:: console

   <inf> rzi_fuota_sample: FUOTA transfer started
   <inf> rzi_fuota_sample: FUOTA receiving
   <inf> rzi_fuota_sample: FUOTA finished

Typical states include ``preconfig``, ``receiving``, ``verifying`` and
``installing``. A transfer completion precedes MCUboot validation.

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
It starts with the ASCII magic ``RZI1``. It exercises transport only. Image verification
rejects it because it lacks MCUboot framing. Use a signed image to test installation.

Regenerate it with:

.. code-block:: console

   python3 samples/lorawan/fuota/test_payload/gen_test_bin.py
