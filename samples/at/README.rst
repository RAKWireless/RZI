.. zephyr:code-sample:: rzi_at
   :name: RZI AT
   :relevant-api: rzi_at rzi_lorawan rzi_lora

   RAK RUI3-compatible AT command interface over USB CDC UART.

Overview
********

This sample starts the RZI AT command service on the USB CDC serial port.
The UART adapter feeds the I/O-independent AT framework. The command
packages follow the command behaviors, status strings and asynchronous
events of the RAK RUI3 AT Command Manual, so host software written for RUI3
modules can drive it directly.

The sample enables both command packages:

``CONFIG_RZI_AT_COMMAND_LORAWAN``
   LoRaWAN commands on the RZI LoRaWAN C API: keys, ``AT+BAND``,
   ``AT+JOIN``, ``AT+SEND``, ``AT+RECV``, ADR, data rate, channel masks,
   multicast and more.

``CONFIG_RZI_AT_COMMAND_LORA``
   P2P commands on the RZI raw LoRa API (``AT+P2P``, ``AT+PSEND``,
   ``AT+PRECV`` and the ``AT+P*`` parameters) and radio tests (``AT+TTX``,
   ``AT+TRX``, ``AT+TRSSI``, ``AT+CW`` and others).

Both services share the radio. The default NWM preference (1) permits ordinary
LoRa P2P alongside LoRaWAN. Select 0 for P2P LoRa or 2 for P2P FSK. A write
takes effect on the current connection and preserves the LoRaWAN session.
Hosts that previously waited for a boot event should wait for the command
response. The configured preference survives reboot when AT NVM is enabled.

Remove either package from ``prj.conf`` for a LoRaWAN-only or P2P-only
modem; ``main.c`` does not change.

LoRaWAN events: ``+EVT:JOINED``, ``+EVT:JOIN_FAILED_RX_TIMEOUT``,
``+EVT:TX_DONE``, ``+EVT:SEND_CONFIRMED_OK``, ``+EVT:SEND_CONFIRMED_FAILED``
and ``+EVT:RX_1:<rssi>:<snr>:UNICAST:<port>:<payload>``. P2P events:
``+EVT:TXP2P DONE`` and ``+EVT:RXP2P:<rssi>:<snr>:<hex>``.

Persistence
***********

With ``CONFIG_RZI_AT_NVM`` (enabled in this sample), AT-owned settings such as
network mode, alias and password survive reboots. This also enables
``CONFIG_RZI_STORAGE``: the public LoRaWAN API owns persistent credentials,
band, confirm mode, uplink retry settings, configured NetID, and channel mask.
AT and C API calls use the same values through Zephyr settings (NVS). ``ATR`` erases them and reboots, restoring the devicetree defaults.

RZI does not hardcode any flash address. The storage area is board-defined
through devicetree, following the standard Zephyr convention:

* a partition labeled ``storage_partition`` in the RZI product-board
  partition table (``rak4631/nrf52840/rzi`` places 24 KiB at ``0xf8000``), or
* a ``zephyr,settings-partition`` chosen node pointing at any partition,
  including one on external SPI flash.

Boards without either definition fail at build time instead of writing to a
wrong address at runtime. The sample calls ``rzi_init()`` before starting
the AT worker. In LoRaWAN mode it initializes the stored
region on the main thread before publishing the boot event. Wait for that
event before sending ``AT+JOIN``. An early join returns ``AT_ERROR``.
With both command packages enabled, set ``AT+BAND`` in P2P mode before
switching back to LoRaWAN. A running LoRaWAN service rejects band writes.

``AT+JOIN`` accepts the RUI3 format. Only ``start``
affects the operation. The backend controls retries. OTAA and ABP are supported;
select ABP with ``AT+NJM=0`` and provision DevAddr, NwkSKey and AppSKey.

See ``doc/compatibility/at-commands.md`` for the complete command reference and
the precise compatibility limits compared with RUI3.

Application command example
***************************

The sample passes the static ``user_commands`` array in ``src/main.c`` to
``rzi_at_uart_init()``. This adds ``AT+LED`` to the sample and to its ``AT?``
listing. Other applications keep their own command sets.

* ``AT+LED=1`` turns on the board's ``led0`` and returns ``OK``.
* ``AT+LED=0`` turns it off and returns ``OK``.
* ``AT+LED?`` shows the command help. The command has no read operation.
* ``AT+LED=2`` returns ``AT_PARAM_ERROR`` and leaves the LED unchanged.

The handler uses the GPIO polarity from devicetree and only configures the
pin on a valid write. On boards without a ``led0`` GPIO, including the
current RAK3362 target, LED writes return ``AT_ERROR``. Other commands remain
available.

Requirements
************

* An RZI RAK4631 (``rak4631/nrf52840/rzi``) with its LoRa antenna connected
* For LoRaWAN mode: a gateway, a network server and valid OTAA identifiers
  and keys
* For P2P mode: a second board running this AT sample in P2P mode

Set keys at runtime with ``AT+DEVEUI``, ``AT+APPEUI`` and ``AT+APPKEY``.
Hardware and the AT UART alias live on the product board.

AT UART selection
*****************

The sample selects its exclusive AT UART adapter with the ``rzi-at-uart``
devicetree alias. It does not reuse ``zephyr,console`` because console and AT
adapter ownership are separate concerns. ``rak4631/nrf52840/rzi`` points the alias to
USB CDC ACM. ``rak3362`` has no USB controller and points it to ``uart20``,
which the base board USB-C port reaches through a USB-UART converter.
``rak3172/stm32wle5xx/rzi`` points it to ``lpuart1`` (PA2/PA3), matching the RUI3 AT
port on RAK3172. Other samples use that same LPUART as ``zephyr,console``.
UART1 remains ``usart1`` (PB6/PB7):

.. code-block:: devicetree

   aliases {
       rzi-at-uart = &board_cdc_acm_uart;
   };

An application can point the same alias to a ready physical UART instead.
Logging and console output must remain disabled on a UART owned by the AT
service.

Building
********

From the workspace root:

.. code-block:: console

   west build -p always -b rak4631/nrf52840/rzi --sysbuild rzi/samples/at

Flash ``build/merged_rak4631_nrf52840_rzi.hex``. See ``doc/architecture/boot.md``.

For RAK3362, use ``-b rak3362/nrf54l15/cpuapp``.

MCUboot logging and the boot banner are off (``sysbuild/mcuboot.conf``), so
on RAK3362, where MCUboot shares uart20 with the AT port, a host sees no boot
log. Once the AT service is ready, the sample writes one line with the same
value as ``AT+VER``:

.. code-block:: text

   +EVT:BOOT:RZI_0.1.0_rak3362

For RAK3172 use ``-b rak3172/stm32wle5xx/rzi``. For RAK3372-F use
``-b rak3372_f/stm32wle5xx``. Both use LPUART1 (PA2/PA3) for AT.
MCUboot starts silently and the application leaves the console off.

RAK3372-F enables MCUboot serial DFU by default. To build without serial
recovery, append ``-- -DSB_CONFIG_RZI_MCUBOOT_SERIAL_DFU=n`` to the build
command.

MCUboot serial DFU
==================

Sysbuild enables serial recovery by default on RAK3372, RAK3372-F and RAK4631
when MCUboot is selected. Flash the matching merged HEX over SWD for the
first installation. The running application recognizes the request in AT and
non-AT builds. Hardware RESET follows the normal boot path.

On RAK3372-F, send ``AT+BOOT`` on the unlocked AT port at its current baud
rate with CR or LF. Wait for ``OK``, close the terminal and open an SMP
client at 115200 baud when LED2 stays on. Use ``AT+BOOT?`` for help and
``ATZ`` for a normal reboot. Install matching MCUboot and application images
together on first use. Older bootloaders may discard the request.

On RAK4631, change the native USB CDC port from another baud rate (for
example, 115200) to 1200. The host line-coding change triggers recovery
without sending any bytes. The blue LED stays on during recovery. Reopen
the MCUboot port after USB re-enumeration. With a bootable application,
recovery times out after 30 seconds without an SMP command, even if the
host never opens the port.

On this port, AT and MCUboot wait up to 250 ms for space in a full USB
transmit buffer. If the host stops reading for longer, the device drops
outgoing bytes until space becomes available. Resume reading and repeat
a query such as ``AT?`` if its reply was incomplete.

On RAK3372 and RAK3372-F, set the host port to 1200 baud, 8N1.
Leave it idle for at least 12 ms and
send the seven ASCII bytes ``RZI-DFU`` in one write, with line endings off.
The bytes in hex are ``52 5A 49 2D 44 46 55``.

Both boards use LPUART1 on PA2/PA3. On RAK3372-F, LED2 stays on in
recovery. Switch the bridge to 115200 baud for SMP.

On both boards the AT sample starts in STOP1 mode. Use ``AT+LPMLVL=2``
to select STOP2. With the default board configuration the detector allows
sleep between requests in either mode. A partial request holds the power
lock for up to 100 ms. The AT adapter keeps HSI16 available in STOP for
the first byte at 115200 baud. Allow for the additional clock current
when comparing against samples without the AT adapter.

On the single-slot RAK3372, upload the signed binary to the primary slot
with ``mcumgr ... image upload <signed.bin>`` and then reset. This replaces
the running image directly. The staging and trial example below is for
RAK3372-F. RAK4631 uses overwrite-only upgrades.

SMP upload
~~~~~~~~~~

Prepare the signed image and an SMP client before entering recovery. With Go
installed, you can install the ``mcumgr`` CLI with:

.. code-block:: console

   go install github.com/apache/mynewt-mcumgr-cli/mcumgr@latest

Enter recovery with ``AT+BOOT`` or the 1200-baud request described above.
Close the AT terminal to free the USB-to-UART port (LPUART1, PA2/PA3).
LED2 stays on during recovery. After
30 seconds of inactivity, MCUboot resets if a bootable application is
available. To re-enter recovery, send the request again.

In PowerShell, replace ``COM17`` with the board's port:

.. code-block:: powershell

   $serial = 'dev=COM17,baud=115200,mtu=512'
   $image = 'build/at/zephyr/zephyr.signed.bin'
   mcumgr --conntype serial --connstring $serial image list
   mcumgr --conntype serial --connstring $serial image upload -n 2 $image
   mcumgr --conntype serial --connstring $serial image list

Check the first list for an existing update before writing. The ``-n 2``
upload replaces any image in slot1 and preserves the application in slot0.
Verify that the upload reaches 100% and that the final list shows the
expected version and hash for ``slot=1``.

Trial boot and verify
---------------------

Use a signed update with a different hash from slot0. Copy its slot1 hash
from the final image list:

.. code-block:: powershell

   $slot1Hash = 'replace-with-slot1-hash'
   mcumgr --conntype serial --connstring $serial image test $slot1Hash
   mcumgr --conntype serial --connstring $serial reset

After MCUboot swaps the images, reopen the AT terminal and check that
``AT`` returns ``OK`` and ``AT+VER=?`` reports the expected firmware.
On RAK3372-F, the AT sample confirms a trial image when ``rzi_init()``
succeeds. Resetting before confirmation reverts the trial. To verify only
the upload, run ``reset`` without marking the image for test.

Example session
***************

Open the USB CDC port (RAK4631), the base board serial port (RAK3362), or
LPUART1 (PA2/PA3) on RAK3372 at 115200 baud. On RAK4631 the sample waits up to 10 s for the host to open the
port, so the boot line is only seen if the port opens within that time. Then
type:

.. code-block:: text

   AT
   OK
   AT+VER=?
   AT+VER=RZI_0.1.0_rak4631
   OK
   AT+DEVEUI=0011223344556677
   OK
   AT+APPEUI=0102030405060708
   OK
   AT+APPKEY=01020AFBA1CD4D20010230405A6B7F88
   OK
   AT+BAND=?
   AT+BAND=4
   OK
   AT+JOIN
   OK
   +EVT:JOINED
   AT+SEND=2:112233
   OK
   +EVT:TX_DONE

On the same connection, send an ordinary LoRa P2P packet with the default
preference. Check its payload at the peer, then continue on the joined session:

.. code-block:: text

   AT+PSEND=112233
   OK
   +EVT:TXP2P DONE
   AT+NJS=?
   AT+NJS=1
   OK
   AT+SEND=2:44
   OK

Troubleshooting
***************

No USB serial port appears
   The board was flashed with ``zephyr.hex`` instead of the merged image, or
   the USB cable is power-only.

No response to ``AT``
   Check that the terminal sends a line ending (CR, LF or CR LF). Logging and the
   console are disabled in this sample, so the port carries AT traffic only.

``+EVT:JOIN_FAILED_RX_TIMEOUT``
   A join attempt failed, or backend startup or join submission failed.
   For failed attempts on USP, LBM schedules retries.
   Check the keys, ``AT+BAND`` and gateway coverage. See the troubleshooting
   section in ``samples/lorawan/periodical_uplink``.

``+EVT:CLASS_SET_FAILED``
   The device joined, but could not apply the class selected before joining.
   Use ``AT+CLASS=?`` to read the current class. No new join is needed to
   retry the class change.
