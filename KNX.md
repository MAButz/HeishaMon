# KNX support

*Deutsche Fassung: [KNX_DE.md](KNX_DE.md)*

HeishaMon can be a KNX device on your IP network: heat pump values are sent to KNX group addresses and the heat pump is controlled from KNX group addresses. It works on the small (ESP8266) and the large (ESP32-S3) board.

It is built on the [thelsing/knx](https://github.com/thelsing/knx) stack and is set up the way Tasmota does KNX: **everything is configured on the HeishaMon web page, nothing is programmed with ETS.** There is no ETS product database entry for HeishaMon.

KNX is an opt-in build. The firmware binaries in `binaries/` and the normal build scripts do not contain it; see [Building](#building).

## What you need

- A firmware built with KNX support.
- HeishaMon speaks **KNXnet/IP routing** (multicast `224.0.23.12`, port `3671`). To reach devices on the twisted pair bus you need a KNX IP **router**. A plain KNX IP interface (tunnelling only) is not enough. Software such as Home Assistant, openHAB, ioBroker or knxd can listen to routing directly.
- Multicast must work between HeishaMon and the router. Some WiFi access points and switches filter it (look for "IGMP snooping" or "multicast enhancement" when no telegrams arrive).

KNX runs next to MQTT; both can be used at the same time.

## Configuration

KNX is switched on in the **Settings** of the HeishaMon web interface, like the other functions: *Enable KNX (KNXnet/IP routing)*. The switch works when the settings are saved, without a restart. KNX uses no memory until it is switched on for the first time after a boot.

The addresses are set on the **KNX** page of the menu. The menu entry is only there while KNX is switched on. Switching KNX off keeps the saved addresses.

While KNX is switched on, the start page shows a **KNX** chip in the status bar (telegrams sent and received, or the state if KNX is not running) and a **KNX** tab with the linked group addresses and the current values.

| Setting | Meaning |
| ---- | ---- |
| Individual address | The KNX address of HeishaMon itself (`area.line.device`, default `1.1.250`). It must be unique and should fit the line of your KNX IP router. |
| Values sent to KNX | One row per value: the value (every topic that is published to MQTT can be chosen from a list, by its MQTT name), the datapoint type and the group address. |
| Commands received from KNX | One row per command: the command (every `Set...` command of [MQTT-Topics.md](MQTT-Topics.md), including the optional PCB commands, or a [rule](#rules-started-from-knx)), the datapoint type and the group address. |

Values, commands and datapoint types are chosen from lists. Choosing a value or command selects a fitting datapoint type, which you can change.

**Save and restart** checks the configuration, stores it and restarts HeishaMon. If something is wrong (unknown name, invalid group address, a group address used twice, unsupported datapoint type) nothing is saved and the page says which line is wrong.

Limits: 32 values and 16 commands on the small board, 64 values and 32 commands on the large board. A group address can be used for one row only.

### Values

- A value is sent when it changes (compared after conversion to the datapoint type, so a temperature that only changes in the third decimal is not repeated).
- A read request (`GroupValueRead`) on the group address is answered with the current value as soon as the heat pump has reported it once.
- Telegrams are spread out (about 30 per second at most), also when all values change at once after boot.
- A value that does not fit its datapoint type (for example `-1` in an unsigned type) is not sent; the KNX page counts these.
- After the network connection was lost, all known values are sent once more.
- The topic groups of the MQTT settings do not matter: a value is sent to KNX also when its group is not published to MQTT.

If the device crashes within the first minute after KNX has started, KNX stays off after the following restart (the KNX page says so), so that the web interface stays reachable. The next restart starts it again.

### Commands

A telegram written to the group address runs the command with the received value, exactly like publishing to the MQTT topic `commands/<name>`. Examples:

| Command | Datapoint type | Value |
| ---- | ---- | ---- |
| `SetHeatpump` | 1.001 | 1 = on, 0 = off |
| `SetForceDHW` | 1.001 | 1 = start a one-time hot water charge |
| `SetOperationMode` | 5.010 | 0 heat, 1 cool, 2 auto, 3 hot water only, 4 heat + hot water, 5 cool + hot water, 6 auto + hot water |
| `SetDHWTemp` | 9.001 | hot water target temperature, 40 to 75 |
| `SetZ1HeatRequestTemperature` | 9.001 or 6.010 | curve shift -5 to 5, or a direct temperature |
| `SetQuietMode` | 5.010 | 0 off, 1 to 3 = level |
| `SetPowerfulMode` | 5.010 | 0 off, 1 = 30 min, 2 = 60 min, 3 = 90 min |
| `SetHolidayMode` | 1.001 | 1 = on |

Whole numbers are passed on as whole numbers (`48`), other values with one decimal (`48.5`). Only the 4 byte float types (14.x) are passed on with all their digits (`21.25`). `SetCurves` is not available because it needs a JSON document. Commands are ignored in *listen only* mode, like commands from MQTT. Optional PCB commands need the optional PCB emulation to be enabled.

Do not link a command and the matching status value to the same group address; use one group address for the command and another one for the status, as usual in KNX.

### Rules started from KNX

A group address can also start one of the [rules](README.md#rules-functionality) on the device instead of sending a command to the heat pump. Two separate things work together:

1. **The trigger, on the KNX page.** The command list contains the names `DHWOneShot` and `Rule1` to `Rule8` under *Start a rule*. Giving such a name a group address means only this: a telegram on that group address starts the rule block with that name. The firmware does nothing else. If the rules contain no block with that name, nothing happens.
2. **The rule, on the Rules page.** The block is ordinary rule text, written in the same language as all other HeishaMon rules. You can read, change and delete it there.

Only the names are fixed. What happens is always written in your rules.

Example: link `Rule1` to a group address with datapoint type 1.001, and put this on the Rules page. A KNX push button then switches quiet mode:

```
on knx#Rule1 then
   if knx#Rule1 == 1 then
      @SetQuietMode = 3;
   else
      @SetQuietMode = 0;
   end
end
```

`knx#Rule1` is the value of the last telegram (`NULL` before the first one). Every telegram starts the block, also with an unchanged value. Only the names of the list are accepted; a ruleset with another `knx#` name is refused. A ruleset that uses `knx#` only loads on a firmware with KNX support.

#### The hot water one-shot (DHWOneShot)

`SetForceDHW` alone only works while the heat pump is on and in an operating mode with hot water. `DHWOneShot` is a ready-made rule that takes care of the rest: a `1` prepares the heat pump, starts one hot water charge and puts the heat pump back into the state it was in before. A `0` stops a running one-shot.

| State before | During the charge | Afterwards |
| ---- | ---- | ---- |
| on, in a mode with hot water | unchanged | unchanged |
| on, heat / cool / auto without hot water | the same mode with hot water | the mode from before |
| **off** (for example in summer) | switched on, in hot water only mode, so the house is neither heated nor cooled | **off again**, with the mode from before |

The rule is not hidden in the firmware. The firmware carries its text as a template, and the button *Add the hot water one-shot rules* on the KNX page appends that template to the rules of the device. After that it stands on the Rules page like a rule you wrote yourself. Without pressing the button (or pasting the text yourself) the rule is not there and a telegram does nothing. Your existing rules stay; if the device refuses the combined ruleset, the old rules are kept.

To set it up:

1. KNX page: add the command `DHWOneShot` with datapoint type 1.001 and a group address, then *Save and restart*.
2. KNX page: press *Add the hot water one-shot rules* once. Check on the Rules page that the block `on knx#DHWOneShot then` is there.
3. A `1` on the group address starts the one-shot.

To follow it on KNX, send `Force_DHW_State`, `Operating_Mode_State` and `Heatpump_State` to group addresses of their own.

Good to know:

- Every step is checked against what the heat pump reports and repeated if a command got lost, at most one command every 30 seconds. Switching on a pump that was off therefore takes about a minute before the charge starts.
- All waiting is limited. If the heat pump does not start the charge, the rule gives up after a few minutes and restores the previous state. A charge that is never reported as finished is stopped after four hours.
- The rule restores what it remembered at the start. Changes someone makes to the mode or the on/off state during the charge are overwritten at the end.
- A restart of HeishaMon during a one-shot forgets it; the state is then not restored.

The rule relies on two things the heat pump is documented to do, which have been tested against a simulated heat pump only, not on a real one: `Force_DHW_State` becomes 1 when the charge starts and 0 when it has finished, and the operating mode can be changed while the heat pump is off. The rule text, its states and its tests are in [Examples/Rules/KNX-DHW-One-Shot](Examples/Rules/KNX-DHW-One-Shot/README.md).

### Datapoint types

The page proposes a datapoint type for every value and command. You can use any type of these groups; the same type has to be set for the group address in ETS or your visualisation.

| Type | Use |
| ---- | ---- |
| 1.xxx | on/off states (`1.001` switch) |
| 5.001 | percent 0 to 100 |
| 5.010, 20.xxx | whole numbers 0 to 255, modes |
| 17.001 / 18.001 | scene number 0 to 63 / scene control, only the "learn" bit (0 or 1) |
| 6.010 | whole numbers -128 to 127 |
| 7.001 / 8.001 | whole numbers 0 to 65535 / -32768 to 32767 |
| 9.xxx | 2 byte float: `9.001` temperature, `9.002` temperature difference, `9.024` power in kW |
| 12.001 / 13.001 | 4 byte counters, unsigned / signed |
| 14.xxx | 4 byte float: `14.056` power in W, `14.033` frequency, `14.019` current |
| 16.000 | text, 14 characters (error code, heat pump model) |

### Configuration file

The page stores the configuration in `/knx.txt` on the device. You can download it from `http://<heishamon>/knxconfig`. The format is one setting per line:

```
pa=1.1.250
tx=Main_Outlet_Temp,9.001,1/2/3
tx=Heatpump_State,1.001,1/2/4
rx=SetDHWTemp,9.001,1/3/1
rx=SetForceDHW,1.001,1/3/2
```

`pa` is the individual address, `tx` is a value sent to KNX, `rx` a command received from KNX, each as `name,datapoint type,group address`. (A line `enabled=...` is accepted and ignored: the switch is in the settings.) Values can also be given as `TOP6`, `XTOP0` or `OPT1`. Group addresses are written in three levels (`1/2/3`) or two levels (`1/515`).

## How it works

The thelsing stack is a complete KNX device stack (KNX IP, system B, mask `57B0`). Such a device normally gets three tables from ETS: the group addresses, the group objects, and which address belongs to which object. HeishaMon builds these tables from `/knx.txt` at boot and loads them into the stack through the same load procedure ETS uses, so the stack runs unmodified. The tables live in RAM only; nothing is written to flash at runtime.

Source files, all in `HeishaMon/` and all inside `#ifdef USE_KNX`:

| File | Content |
| ---- | ---- |
| `HeishaKnx.h/.cpp` | the KNX device: configuration format, table loading, value conversion, send pacing. Runs on the device and in the simulation. |
| `HeishaKnxNames.cpp` | names and default datapoint types, from the tables in `decode.h` and `commands.h` |
| `HeishaKnxTables.h`, `HeishaKnxTopicAccess.h`, `HeishaKnxCommandAccess.h` | access to those tables, compiled into `decode.cpp` and `commands.cpp` so that the tables are not linked twice |
| `HeishaKnxBridge.cpp` | ESP only: WiFi/Ethernet multicast, `/knx.txt`, commands to the heat pump, rule triggers, web endpoints |
| `HeishaKnxRules.h` | the hot water one-shot ruleset, a copy of `Examples/Rules/KNX-DHW-One-Shot/rules.txt` |
| `rules.cpp` | `knx#<name>` as rule event and variable |
| `htmlcode.h`, `webfunctions.cpp` | the KNX page, and the KNX chip and tab of the start page |

Not implemented: KNX Data Secure, KNXnet/IP tunnelling, programming by ETS, 1-wire/S0/OpenTherm values on KNX, sending values from a rule to KNX.

## Building

Install the library once. It is not in the Arduino library registry, so it is installed from git (this is version 1.5.0):

```bash
ARDUINO_LIBRARY_ENABLE_UNSAFE_INSTALL=true arduino-cli lib install --git-url https://github.com/thelsing/knx.git#980c047ad7fc5e27bf2fae95e48acde5d5e0b4fd
```

Then build with the KNX scripts instead of the normal ones:

```bash
bash scripts/build_esp8266_knx.sh   # small board
bash scripts/build_esp32s3_knx.sh   # large board
```

They add these compiler flags: `-DUSE_KNX -DMASK_VERSION=0x57B0 -DKNX_NO_AUTOMATIC_GLOBAL_INSTANCE -DKNX_NO_PRINT -DSMALL_GROUPOBJECT`. With PlatformIO use the environment `esp32-knx`.

KNX adds about 100 kB of flash on the ESP8266. The stack has been tested with version 1.5.0 of the library.

**License:** thelsing/knx is licensed under the GPL-3.0. A firmware binary that contains it is a combined work that may only be distributed under the terms of the GPL-3.0 (which the MPL-2.0 of HeishaMon allows). See [THIRD_PARTY_NOTICES.md](THIRD_PARTY_NOTICES.md).

## Simulation and tests

To test on a bare ESP8266 board on USB, without a heat pump and without sending anything to a real KNX installation, see [tests/bench](tests/bench/README.md).

`tests/knx/` runs the KNX code of the firmware together with the real stack on your computer, on a simulated bus. No device and no Arduino toolchain are needed, only `g++` and `python3`:

```bash
python3 tests/knx/run_tests.py
```

It also builds `knx_sim`, a simulated HeishaMon with a small heat pump model that can check a `knx.txt` before it goes on a device, run scripted scenarios, or join the KNX multicast group of your network so that ETS or a visualisation can talk to it. See [tests/knx/README.md](tests/knx/README.md).
