# KNX hot water one-shot

A HeishaMon ruleset (`rules.txt`) that turns a KNX push button into a one-time hot water (DHW) charge. `SetForceDHW` alone only works while the heat pump is on and in an operating mode that includes hot water. This ruleset first brings the pump into such a mode, starts the charge and puts everything back when the charge has finished.

It needs a firmware built with KNX support (see [KNX.md](../../../KNX.md)). The same rules are built into that firmware: the KNX page of the web interface adds them to the rules of the device with the button *Add the hot water one-shot rules*. You only need this directory to read, change or test them.

Regression scenarios live in `tests/` and run off-device through the host-side rules harness (`../run_tests.sh KNX-DHW-One-Shot`).

## Use

1. On the KNX page, add the command **DHWOneShot** (under *Start a rule*) with datapoint type 1.001 and a group address.
2. Add the rules with the button on the KNX page, or paste `rules.txt` into the Rules page.
3. A `1` on the group address starts the one-shot, a `0` stops it.

To see what happens on KNX, send `Force_DHW_State`, `Operating_Mode_State` and `Heatpump_State` to group addresses of their own.

## What the rules do

A telegram on the group address starts the block `on knx#DHWOneShot`; the received value is `knx#DHWOneShot`. Everything else is a small state machine in `knxdhw_step()`, driven by `timer=40` and by changes of `@Force_DHW_State`. `#knxDhw` is the state.

| `#knxDhw` | Phase | What happens |
| ---- | ---- | ---- |
| 0 | idle | A `1` starts phase 1. A `0` does nothing. |
| 1 | prepare | On the first pass the current operating mode and on/off state are remembered. Then, one command per pass and 30 seconds apart, until the read-back topics confirm: set the operating mode, switch the heat pump on, and finally send `SetForceDHW 1`. |
| 2 | wait for the start | `Force_DHW_State` becomes 1: phase 3. Otherwise the request is repeated every 30 seconds, four times, and then given up. |
| 3 | charging | Waits until `Force_DHW_State` is 0 again (checked on every change and once a minute). After four hours the charge is stopped with `SetForceDHW 0`. |
| 4 | restore | One command per pass, 30 seconds apart, until the read-back topics confirm: switch the heat pump off again if it was off, then set the remembered operating mode. Then back to idle. |

Which mode is used for the charge:

| Before | During the charge | Afterwards |
| ---- | ---- | ---- |
| on, mode with hot water (3, 4, 5, 6) | unchanged | unchanged |
| on, heat (0), cool (1) or auto (2) | 4, 5 or 6: the same mode with hot water | back to 0, 1 or 2 |
| off | hot water only (3) and on, so the house is not heated or cooled | off, and the mode it had |

`Operating_Mode_State` reports auto mode as 7 (auto, cooling) and 8 (the same with hot water); `knxdhw_mode()` translates these to the command values 2 and 6.

A `0` on the group address stops a running one-shot: `SetForceDHW 0` if the charge was already requested, then the restore phase. More `1` telegrams while a one-shot runs are ignored.

## Design notes

- **Commands can get lost** (README → "Communication reliability"), so no step relies on a command having arrived. Every pass compares the read-back topic with what is wanted and sends at most one command; passes are at least 30 seconds apart. That keeps the ruleset inside the budget of two commands per 30 seconds even with another ruleset running.
- **Every retry loop ends.** Preparing and restoring give up after six passes, the start request after four repeats, the charge itself after four hours. A pump that refuses the charge (for example with a hot tank) therefore gets its previous mode back a few minutes later.
- **No `System#Boot` block.** A ruleset can have only one, and these rules are meant to be added to existing rules. `#knxDhw` is seeded on the first telegram instead; the `@Force_DHW_State` block checks `isset(#knxDhw)` first because a comparison with `NULL` inside a condition chain is not reliable.
- **Helper blocks first.** `knxdhw_mode` and `knxdhw_step` are defined before the blocks that call them, which avoids "rule block not found" messages while the ruleset is parsed.
- **Names.** Globals start with `#knxDhw`, the blocks with `knxdhw_`, the timer is `40`. None of them is used by the other examples, so the rulesets can be combined.
- **A reboot during a one-shot forgets it.** Globals do not survive a reboot, so the mode is not restored in that case.
- **Changes made by someone else during the charge are overwritten** by the restore phase: it restores what it remembered at the start.

## Not verified on a heat pump

The scenarios in `tests/` check the command sequence against a simulated pump. Two things about the real pump are assumptions taken from the topic documentation, not from a test on hardware:

- `Force_DHW_State` (TOP2) becomes 1 when the pump accepts the request and returns to 0 when the charge has finished.
- The operating mode can be changed and is reported back while the heat pump is switched off.

If the first does not hold on your pump, the one-shot ends through one of its time limits instead of at the end of the charge. If the second does not hold, a one-shot started while the pump is off gives up after six attempts and leaves the pump off.
