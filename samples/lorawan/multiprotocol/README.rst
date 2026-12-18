.. zephyr:code-sample:: rzi_lorawan_multiprotocol
   :name: RZI multiprotocol (LoRaWAN and P2P)
   :relevant-api: rzi_lorawan rzi_lora

   Report raw LoRa ping-pong results to a LoRaWAN network using one radio.

What runs on each board
***********************

* Board A runs this sample. It sends a P2P PING every 30 seconds, listens
  for a matching PONG and reports both counts on LoRaWAN FPort 101.
* Board B runs the existing ``samples/lora/ping_pong`` subordinate. It replies
  to PING without joining a network.

The boards share a P2P profile of 868.1 MHz, SF9, 125 kHz, coding rate 4/5,
a 12-symbol preamble and 14 dBm. Use suitable antennas and a test frequency,
power and combined airtime appropriate for the deployment. The LoRaWAN
region is EU868. Its duty-cycle accounting does not budget raw P2P frames.

Provision board A
*****************

The all-zero credentials in ``app.overlay`` let you try P2P without joining.
For both services, create a private overlay outside the repository, for
example ``/tmp/multiprotocol-otaa.overlay``. Copy the ``/ { zephyr,user { ... }; };``
block from ``app.overlay`` and replace the device EUI (8 bytes), JoinEUI
(8 bytes) and AppKey (16 bytes) with the OTAA values registered on the
server. Keep the overlay and provisioned images private.

The two interval properties are in milliseconds. The PING interval must
exceed the two-second reply window. If you change ``user-p2p-frequency-hz``,
also set ``CONFIG_APP_PING_PONG_FREQUENCY_HZ`` to the same value on board B.

Build and run
*************

From the west workspace root, build two images in separate directories.
This example uses RAK3172 for board A and RAK4631 for board B.

.. code-block:: console

   west build --sysbuild -b rak3172/stm32wle5xx/rzi -d build/multiprotocol rzi/samples/lorawan/multiprotocol -- -Dmultiprotocol_EXTRA_DTC_OVERLAY_FILE=/tmp/multiprotocol-otaa.overlay
   west build --sysbuild -b rak4631/nrf52840/rzi -d build/peer rzi/samples/lora/ping_pong

Omit the overlay argument for a P2P-only run. Flash each board's own
``merged_*.hex`` and start the subordinate first. The first PING is due five
seconds after board A schedules continuous receive.

Radio scheduling
****************

One ``rzi_init()`` prepares both services. LoRaWAN Class A stays joined
while P2P exchanges run. USP schedules one radio at a time. LoRaWAN takes
priority over raw transmit and continuous receive, so a PONG can be missed
during a join, uplink or receive window. P2P continues while the modem
handles join retries and after a rejected join request.

``main()`` schedules continuous receive and the first PING, then returns.
Both services deliver callbacks on the same radio dispatcher thread.
Zephyr runs the delayed work on the system workqueue.

* P2P starts a two-second reply window after a successful transmission.
  The TX callback schedules the next PING after 30 seconds, even if TX
  failed. A busy send request or a failed receive start retries after
  one second.
* LoRaWAN follows ``samples/lorawan/periodical_uplink``. JOINED schedules
  the first report immediately. Each TXDONE starts the 60-second delay
  before the next report. A busy request retries after five seconds.
  Downlinks are logged independently.

Verify the exchange
*******************

1. On board A, look for ``PING 0 sent`` followed by ``PONG 0 matched``.
   Frames contain ASCII ``PING`` or ``PONG``, a zero byte and an 8-bit
   sequence number. Only one matching PONG within two seconds counts.
2. Look for ``LoRaWAN joined`` and ``LoRaWAN report accepted``. Check the
   unconfirmed uplink at the server. Its eight bytes are two unsigned
   big-endian 32-bit counts since boot, successful local PING transmissions
   followed by matched PONG replies. For example, ``0000000300000002``
   means three transmissions and two replies. An early report can be zero.
3. Switch off board B. The PING count should still advance while the PONG
   count stays fixed. Turn it back on and check that replies resume without
   a new join. Queue a Class A downlink and check the log after an uplink.
