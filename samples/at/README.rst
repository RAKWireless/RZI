.. zephyr:code-sample:: rzi_at
   :name: RZI AT
   :relevant-api: rzi_at rzi_lorawan rzi_lora

   RAK RUI3-compatible AT commands over the board's selected UART.

Overview
********

This sample starts the RZI AT command service on a hardware UART or USB
CDC serial port. It implements a subset of the RAK RUI3 command set.
Check the command reference in ``doc/compatibility/at-commands.md``
when migrating a host script.

The sample enables both command packages:

``CONFIG_RZI_AT_COMMAND_LORAWAN``
   LoRaWAN commands on the RZI LoRaWAN C API: keys, ``AT+BAND``,
   ``AT+JOIN``, ``AT+SEND``, ``AT+RECV``, ADR, data rate, channel masks,
   multicast and more.

``CONFIG_RZI_AT_COMMAND_LORA``
   P2P commands on the RZI raw LoRa API (``AT+P2P``, ``AT+PSEND``,
   ``AT+PRECV`` and the ``AT+P*`` parameters) and radio tests (``AT+TTX``,
   ``AT+TRX``, ``AT+TRSSI``, ``AT+CW`` and others).

Both services share the radio. The default ``AT+NWM=1`` permits ordinary
LoRa P2P alongside LoRaWAN. Select ``AT+NWM=0`` for P2P LoRa or
``AT+NWM=2`` for P2P FSK. A write
takes effect on the current connection and preserves the LoRaWAN session.
Hosts that previously waited for a boot event should wait for the command
response. The configured preference survives reboot when AT NVM is enabled.
Use ``AT+PNM`` separately for the LoRaWAN public/private sync word.

Remove either package from ``prj.conf`` for a LoRaWAN-only or P2P-only
modem; ``main.c`` does not change.

LoRaWAN events: ``+EVT:JOINED``, ``+EVT:JOIN_FAILED_RX_TIMEOUT``,
``+EVT:TX_DONE``, ``+EVT:SEND_CONFIRMED_OK``, ``+EVT:SEND_CONFIRMED_FAILED``
and ``+EVT:RX_1:<rssi>:<snr>:UNICAST:<port>:<payload>``. P2P events:
``+EVT:TXP2P DONE`` and ``+EVT:RXP2P:<rssi>:<snr>:<hex>``.

Persistence
***********

With ``CONFIG_RZI_AT_NVM`` (enabled in this sample), AT-owned settings such as
the NWM preference, alias and password survive reboots. This also enables
``CONFIG_RZI_STORAGE``. AT and C share LoRaWAN credentials, activation,
band, public/private sync word, LBT settings, confirmation default, retry
setting, NetID fallback and saved channel mask through Zephyr settings (NVS).
``AT+RETY`` saves a value from 0 to 7 without changing LBM retransmissions.
For a factory reset, leave the network first, then issue ``ATR``. A successful
reset reloads the configured defaults on reboot and preserves DevNonce.

RZI does not hardcode any flash address. The storage area is board-defined
through devicetree, following the standard Zephyr convention:

* a partition labeled ``storage_partition`` in the RZI product-board
  partition table (``rak4631/nrf52840/rzi`` places 24 KiB at ``0xf8000``), or
* a ``zephyr,settings-partition`` chosen node pointing at any partition,
  including one on external SPI flash.

Boards without either definition fail at build time instead of writing to a
wrong address at runtime. With ``CONFIG_RZI_AT_ADAPTER_UART=y``,
``rzi_init()`` starts the AT worker after radio setup. The sample then
publishes the boot event. If you missed the boot line,
send ``AT`` and wait for ``OK``.

Write ``AT+BAND`` while the service is idle. There is no need to change
``AT+NWM``. To cancel join retries or leave an active session, issue
``AT+JOIN=0``. If it returns ``AT_BUSY_ERROR``, retry after the radio
operation. Wait for ``OK`` before changing the band or OTAA credentials.
Use ``AT+TOFF`` first if an exclusive radio test is running.

Only the start flag of ``AT+JOIN=<start>:<auto_join>:<interval>:<attempts>``
affects activation. LBM controls retries. For LoRaWAN 1.0.4 OTAA use
``AT+APPKEY``. The former alias ``AT+NWKKEY`` returns ``AT_ERROR``.
For ABP select ``AT+NJM=0`` and provision DevAddr, NwkSKey and AppSKey.

Application command example
***************************

The sample registers the static ``user_commands`` array in ``src/main.c`` with
``rzi_at_register_commands()`` before calling ``rzi_init()``. This makes
``AT+LED`` available from the first request and adds it to ``AT?``.

Modules can register additional arrays independently. To remove the LED
command, call ``rzi_at_unregister_commands(user_commands)``. Keep the array
and its handler context valid until removal succeeds.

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

Close the AT terminal and press RESET twice within 500 ms. When LED2 stays
on, connect an SMP client to the board's USB-to-UART port at 115200 baud.
The AT application starts after MCUboot leaves recovery.

Example session
***************

Open the USB CDC port (RAK4631), the base board serial port (RAK3362), or
LPUART1 (PA2/PA3) on RAK3172 or RAK3372-F at 115200 baud. On RAK4631
the sample waits up to 10 s for the host to open the port. The following
OTAA exchange assumes an idle device on EU868. Replace band 4 and the
example credentials with your network's values. Wait for each response.

.. code-block:: text

   AT
   OK
   AT+VER=?
   AT+VER=RZI_0.1.0_rak4631
   OK
   AT+BAND=4
   OK
   AT+NJM=1
   OK
   AT+CFM=0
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
   AT+NJS=?
   AT+NJS=1
   OK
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
   One join attempt failed. LBM schedules retries. A rejected join request
   returns an immediate command error. ``AT+NJS=?`` reports 0 while waiting
   for a retry and while idle.
   Check the keys, ``AT+BAND`` and gateway coverage. See the troubleshooting
   section in ``samples/lorawan/periodical_uplink``.

``+EVT:CLASS_SET_FAILED``
   The device joined, but could not apply the class selected before joining.
   Use ``AT+CLASS=?`` to read the current class. No new join is needed to
   retry the class change.
