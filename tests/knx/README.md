# KNX tests and simulator

Run `python3 tests/knx/run_tests.py` with `g++` (Linux, or MinGW on Windows). Build products stay in `tests/knx/build/` (git-ignored).

The runner compiles, for this computer:

- the firmware's KNX module, `HeishaMon/HeishaKnx.cpp` and `HeishaMon/HeishaKnxNames.cpp`, unchanged, with the real `decode.h` and `commands.h` tables;
- the unmodified [thelsing/knx](https://github.com/thelsing/knx) stack, with the same compiler flags as the firmware. It is taken from `$KNX_LIB_DIR`, from the Arduino library folder, or cloned into `tests/knx/build/knx`;
- `sim/`: a platform for the stack with a virtual clock and a virtual KNXnet/IP multicast bus (`SimPlatform`), and the other bus devices (`KnxPeer.h`).

`KnxPeer.h` builds and takes apart KNXnet/IP routing telegrams by hand, from the KNX specification. It shares no code with the stack, so the tests compare what the stack puts on the wire with the specification rather than with the stack itself.

Everything is built twice, with the group address limits of the ESP32 and of the ESP8266 board.

## Tests

`test_knx.cpp`, one process per suite because the stack allows one KNX device per process:

| Suite | Checks |
| ---- | ---- |
| `text` | group addresses, individual addresses and datapoint types as text; every value and command name of the firmware resolves and has a usable default datapoint type; the configuration file format and its error messages |
| `device` | start, joining the multicast group, the exact bytes of telegrams for every supported datapoint type, send on change only, values that do not fit, read requests, commands from the bus (including negative and fractional values), telegrams that must be ignored (wrong size, value addresses, foreign addresses, garbage), network loss and recovery |
| `encode` | the bytes of every supported datapoint type at and beyond its limits, rounding, empty and non-numeric text |
| `decode` | the command text for the limits of every supported datapoint type, values that are refused |
| `limits` | the largest allowed configuration loads into the stack's table memory, a full update of all values stays below the KNX IP rate limit and loses nothing |
| `empty` | KNX enabled without any group address |

`scenarios/*.txt` are run through the simulator and must pass too.

The tests do not cover the ESP network code and the web page in `HeishaKnxBridge.cpp` and `htmlcode.h`; those need a device.

## Simulator

`tests/knx/build/esp32/knx_sim` is a simulated HeishaMon with KNX: the same code as on the device, fed by a small heat pump model instead of a Panasonic heat pump. The model reacts to commands (on/off, operation mode, one-time hot water charge, hot water temperature, quiet mode ...) and its values go back to KNX.

```bash
python3 tests/knx/run_tests.py --build

# run a scenario and watch the bus
tests/knx/build/esp32/knx_sim tests/knx/scenarios/03-hot-water-charge.txt

# try your own configuration: type scenario commands
tests/knx/build/esp32/knx_sim --config knx.txt

# be a KNX IP device in your real network for 10 minutes
tests/knx/build/esp32/knx_sim --config knx.txt --udp --live 600
```

`knx.txt` has the format of the device's `/knx.txt` (see [KNX.md](../../KNX.md)); download yours from `http://<heishamon>/knxconfig`.

With `--udp` the simulator joins the multicast group `224.0.23.12:3671` on this computer. The ETS group monitor (connected through a KNX IP router or in "KNXnet/IP routing" mode), Home Assistant or knxd then see its telegrams and can write to its group addresses. Do not run it with the individual address of a real device.

### Scenario commands

| Command | Meaning |
| ---- | ---- |
| `config <line>` | a line of the KNX configuration, as in `/knx.txt` |
| `start` | boot the device (implied by the first other command) |
| `set <value name> <value>` | the heat pump reports a value |
| `write <ga> <dpt> <value>` | another KNX device writes to a group address |
| `read <ga>` | another KNX device asks for a value |
| `wait <ms>` | let time pass |
| `heatpump <seconds>` | run the heat pump model |
| `show` | print the values of the heat pump model |
| `expect write <ga> <value>` | the device has sent this value to the group address |
| `expect response <ga> <value>` | the device has answered a read request |
| `expect command <name> <value>` | the device has executed this command |
| `expect nothing` | nothing else was sent or executed since the last `expect nothing` |

Lines starting with `#` are comments. A failed `expect` makes `knx_sim` return a non-zero exit code.
