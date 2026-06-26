# CLAUDE.md

This file provides guidance to Claude Code (claude.ai/code) when working with code in this
repository.

## What this is

`Fan_BA8206_ESPHome` is an **ESPHome external custom component** (`fan` platform, name
`ba8206`) for fans built on the BA8206 wall-fan controller IC. It is not part of the ESPHome
firmware toolchain — it is a drop-in component users load via `external_components` into their
own configs. The ESPHome platform source it targets lives in the sibling `../esphome/`
directory; follow `../esphome/CLAUDE.md` for the platform's coding conventions (C++ style,
codegen patterns, embedded heap-allocation rules). This file only documents what is specific
to this component.

The ESP does not talk to the BA8206 directly; it bridges the BA8206's button/status lines
through a **PCF8575** 16-bit I2C GPIO expander. Control = pulsing a button line low for
~50 ms; feedback = polling the BA8206's multiplexed status-LED matrix and decoding which
LEDs are lit. **There is no IR / `remote_base` involvement.**

## Repository layout

```
esphome/
├── test-fan.yaml                 # Example config (ESP8266 + PCF8575)
└── components/ba8206/
    ├── __init__.py                # empty (required so ESPHome loads the component)
    ├── fan.py                     # CONFIG_SCHEMA + to_code (codegen) — the platform entrypoint
    ├── ba8206.h                    # enums, LED/timer tables, FanBA8206 + timer/settimer classes
    └── ba8206.cpp                  # setup / update_state (LED decode) / control / process_command
tests/                             # Off-device test suite (added on feature/review-tests-docs)
├── config_matrix/                #   A1 — `esphome config` across flag combos
├── host_unit_tests/               #   A2 — component compiled against stubs; decode + control logic
├── run_all.sh / TEST_ENVIRONMENT.md
DESIGN.md                          # hardware model, LED-matrix map, command-queue state machine
REVIEW.md                          # source-review findings + fixes applied on this branch
```

## Key concepts when editing

- **Read path — `update_state()`** (see DESIGN.md for the LED↔state map): polls `data[0]`
  from the PCF8575 every `interval` ms, accumulates `led_on_counts[4][3]` over 32 samples,
  thresholds `> 2`, and maps the lit LEDs to speed / oscillation / mode / timer. The four
  timer LEDs are binary-weighted and OR into a 4-bit mask indexing the 16-entry
  `STR_FANTIMER_STR[]` half-hour table.
- **Write path — `control()` + `process_command()`**: a `FanCall` is translated to a
  `std::deque<uint8_t>` of button ids (OFF/ONOFF/ONSPEED/SPEED/MODE/SWING/TIMER); the pump
  writes `1<<button` (active-low) for 50 ms, then 0, then the next. `loop()` skips polling
  while `processing` is true.
- **Preset modes** are NORMAL/NATURE/SLEEP (plus OFF/"---"); `fanmode_id_from_str()` maps a
  name to a `FanMode` id with an explicit `INVALID` sentinel — do **not** reintroduce a
  `std::map` whose `operator[]` silently returns 0 on a miss (it caused bogus press counts;
  see REVIEW.md finding 1).
- **`independent_onoff`** selects the turn-on button (ONOFF P07 vs ONSPEED P05); **`boot_off`**
  pulses OFF once at startup for a known state.
- `to_code` auto-creates a `FanBA8206Timer` text_sensor ("Timer") and a `FanBA8206SetTimer`
  button ("Set Timer") from generated IDs; the user does not configure them.

## Common tasks

- **Validate the example config** (from the workspace root, venv active):
  `esphome config Fan_BA8206_ESPHome/esphome/test-fan.yaml` (needs a `secrets.yaml` next to it
  for the `!secret` refs).
- **Compile:** `esphome compile Fan_BA8206_ESPHome/esphome/test-fan.yaml`.
- **Run the off-device tests:** `bash Fan_BA8206_ESPHome/tests/run_all.sh`
  (A1 config matrix + A2 host unit tests). See `tests/TEST_ENVIRONMENT.md`.

## License

Apache 2.0 (headers in each source file). Maintenance is voluntary; the README links to a
"Buy Me A Coffee" page.