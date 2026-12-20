# Bench test with a real ESP8266 board

Tests the firmware on a bare ESP8266 board (ESP-12F, NodeMCU, D1 mini) on USB, without a heat pump and
without touching a real KNX installation.

1. Build with two extra defines and flash the board:
   - `-DHEISHAMON_HEATPUMP_ON_USB` keeps the heat pump serial on the USB port (GPIO1/GPIO3) instead of
     swapping it to GPIO13/GPIO15, and keeps the extra GPIO feature off these two pins.
   - `-DHEISHA_KNX_TEST_MULTICAST=0xEF170C01` makes KNX use the private multicast group 239.23.12.1
     instead of 224.0.23.12. A KNX IP router or knxd with routing forwards everything on 224.0.23.12 to
     the twisted pair bus; with the private group the test stays on the IP network.
2. `python3 tests/bench/heatpump_mock.py COM8` is the heat pump: it answers the queries with a data
   block and applies the commands it gets. A text file given with `--control` changes bytes of the block.
3. `python3 tests/bench/knx_bus.py --group 239.23.12.1 monitor|write|read ...` is the other KNX device.

The log of the firmware is on the web page (console) because Serial1 (GPIO2) is not on USB.
Both scripts need Python 3, the mock also pyserial.
