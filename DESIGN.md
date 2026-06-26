# Fan_BA8206_ESPHome — Design

This document describes how the `ba8206` ESPHome external component works: the hardware
model, the read path (LED-matrix scan → fan state), the write path (HA call → button-press
queue → PCF8575), and the configuration surface. It is the reference for anyone editing
`esphome/components/ba8206/`. Source-review findings and applied fixes live in `REVIEW.md`.

## What this is

A custom ESPHome `fan` platform (`ba8206`) for fans built on the BA8206 wall-fan controller
IC. The ESP does not talk to the BA8206 directly; it sits on the BA8206's own control/status
lines through a **PCF8575** 16-bit I2C GPIO expander:

- **Output (control):** driving a BA8206 button line low for ~50 ms simulates pressing that
  button. The ESP writes the active-low bit pattern to the PCF8575.
- **Input (feedback):** the BA8206 drives status LEDs in a multiplexed matrix; the ESP samples
  the matrix via the PCF8575 and decodes which LEDs are lit to recover speed / oscillation /
  mode / timer.

So the component is a **read-by-polling-LEDs, write-by-pulsing-buttons** bridge. There is no
IR, no serial protocol — only I2C GPIO toggling. (`remote_base` was previously auto-loaded
but is unused; removed in this branch.)

## Hardware / pin model

Only the PCF8575 **port 0** (P00–P07, the low byte) is used for both directions; port 1 is
unused. Default I2C address `0x20`. The pin assignment (from the README wiring table):

| PCF8575 pin | BA8206 line | Role |
|-------------|-------------|------|
| P07 | OFF / ON-OFF | button (output) + status matrix row 0 (input) |
| P06 | TIMER | button (output) + status matrix row 1 (input) |
| P05 | SPEED | button (output) + status matrix row 2 (input) |
| P04 | MODE | button (output) + status matrix row 3 (input) |
| P03 | COM1 | status matrix COM0 (input) |
| P02 | COM2 | status matrix COM1 (input) |
| P01 | COM3 | status matrix COM2 (input) |
| P00 | SWING | swing button (output) + swing input (read separately) |

Buttons (write path), from `ba8206.h`:

```
FAN8206_BUTTON_OFF / ONOFF = 7   (P07, the On/Off toggle)
FAN8206_BUTTON_TIMER       = 6   (P06)
FAN8206_BUTTON_SPEED /
FAN8206_BUTTON_ONSPEED     = 5   (P05; "on" on non-independent variants is a SPEED press)
FAN8206_BUTTON_MODE        = 4   (P04)
FAN8206_BUTTON_SWING       = 0   (P00)
```

`independent_onoff` selects the turn-on button: `true` → dedicated ONOFF (P07, the "K" chip
variant); `false` → ONSPEED (P05), because pressing SPEED on the base variant also turns the
fan on.

## Read path — LED-matrix decode (`update_state()`)

Polled every `interval` ms (default 1) while not processing a command. Each poll reads 2
bytes from the PCF8575 but uses only **`data[0]`** (port 0). Bit 0 (SWING input) is masked
off (`& 0xFE`). The remaining 7 bits are one snapshot of the matrix scan:

```
led_scan_row[r] = (led_status >> (7 - r)) & 1   // r = 0..3  -> bits 7,6,5,4
led_scan_com[c] = (led_status >> (3 - c)) & 1   // c = 0..2  -> bits 3,2,1
```

For each active row (`row[r] == 1`) and each active-low COM (`com[c] == 0`), the LED at
`(r, c)` is lit for this snapshot, so `led_on_counts[r][c]++`. After **32 samples** the
component thresholds each cell: `led_state[r][c] = (led_on_counts[r][c] > 2)` and resets the
counters. The `> 2` of 32 threshold rejects brief glitches.

The LED → state map (the heart of the decode):

| LED position (row, col) | Meaning |
|-------------------------|---------|
| (0, 1) | speed HIGH |
| (1, 1) | speed MEDIUM |
| (2, 1) | speed LOW |
| (0, 2) | oscillation ON |
| (3, 2) | mode NORMAL |
| (3, 1) | mode NATURE |
| (2, 2) | mode SLEEP |
| (3, 0) | timer 0.5h (bit 0x01) |
| (2, 0) | timer 1h   (bit 0x02) |
| (1, 0) | timer 2h   (bit 0x04) |
| (0, 0) | timer 4h   (bit 0x08) |

Speed / oscillation / mode use last-wins `if` ladders (only one LED of each group is lit at
a time on real hardware). The **timer** LEDs are binary-weighted and can combine: the four
timer bits OR into a 4-bit mask `0..15`, which indexes `STR_FANTIMER_STR[]` — a 16-entry
table mapping the mask to a half-hour label (`0 → "---"`, `1 → "0.5h"`, `3 → "1.5h"`,
`15 → "7.5h"`).

Decoded changes are written to the public `Fan` fields (`state`, `speed`, `oscillating`),
the preset mode (`set_preset_mode_`), and the timer text sensor (`fan_timer_->set_fan_timer`),
then `publish_state()` fires if anything changed.

## Write path — command queue (`control()` + `process_command()`)

`FanBA8206::control(call)` translates a Home Assistant `FanCall` into a sequence of button
presses queued in `button_queue` (a `std::deque<uint8_t>` of button ids):

1. **State:** `off` while on → one OFF press (7). `on` while off → one ONOFF (7, independent)
   or ONSPEED (5) press. (The on-press is skipped if already on.)
2. **Speed** (nested in the on-branch, so the call must carry `state: true`): the BA8206
   cycles LOW → MEDIUM → HIGH → LOW. To go from `currspeed` to `newspeed` by only pressing
   SPEED forward, the count is `newspeed - currspeed`, wrapping with `+3` when
   `newspeed < currspeed` (so HIGH(3) → LOW(1) is one press: `1+3-3 = 1`).
3. **Oscillation:** if it differs, one SWING press (0).
4. **Preset mode** (only while on, and not `---`): the MODE button cycles
   NORMAL → NATURE → SLEEP → NORMAL, same wrap math as speed, using `fanmode_id_from_str()`
   to turn preset names into ids. **Unknown names are rejected** (logged + skipped) rather
   than driving a bogus press count — see REVIEW.md.

If the queue is non-empty, `processing` is set and `process_command()` pumps it: write
`1 << button` to the PCF8575 (active-low), 50 ms later write `0`, pop, 50 ms later the next
press. `loop()` skips polling while `processing` is true. `FanBA8206SetTimer::press_action`
(the "Set Timer" button entity) enqueues a TIMER press and only kicks the pump if it isn't
already running, so it can't corrupt an in-flight press sequence.

### `write_gpio()` byte order

The PCF8575 write is two bytes: `data[0] = ~(value)` (port 0, active-low) and
`data[1] = ~(value >> 8)` (port 1). The previous `~value >> 8` form relied on integer
promotion to a 32-bit signed int plus an implementation-defined arithmetic right shift
before truncation; it happened to produce the right bits but was obscure and non-portable.
This branch writes `~(value >> 8)` explicitly. (Only port 0 is used today, so `data[1]` is
`0xFF`, but the form is correct for any future port-1 use.)

## Configuration surface (`fan.py`)

`CONFIG_SCHEMA = fan.fan_schema(FanBA8206).extend(...)` plus `i2c_device_schema(0x20)`:

| Key | Default | Effect |
|-----|---------|--------|
| `address` | `0x20` | PCF8575 I2C address |
| `interval` | `1` | LED-poll period in ms |
| `independent_onoff` | `false` | turn-on uses dedicated ONOFF (P07) instead of SPEED (P05) |
| `boot_off` | `false` | on boot, pulse OFF once to guarantee a known off state |

`to_code` creates the `FanBA8206` plus two companion entities declared via auto-generated
IDs (so the user does not configure them): a `FanBA8206Timer` text_sensor ("Timer") that
publishes the decoded timer label, and a `FanBA8206SetTimer` button ("Set Timer") that
pulses the TIMER line.

`DEPENDENCIES = ["i2c"]`; `AUTO_LOAD = ["fan", "i2c", "text_sensor", "button"]` (no
`remote_base` — see REVIEW.md).

## Known limitations

- **Commands during processing are dropped.** `control()` returns early if `processing` is
  true, so a rapid second HA change while a press sequence is mid-flight is ignored. The LED
  poll re-syncs the true state once the sequence finishes. Not refactored on this branch
  (documented only); see REVIEW.md for the rationale.
- **Initial `fan_state_` is indeterminate until `setup()` runs** (it sets every field to
  `*_INVALID`); the host unit tests call `setup()` to mirror a real boot.
- The decode constants (32-sample window, `> 2` threshold, the LED↔state map) are tuned to
  the author's hardware and are not independently characterized here.