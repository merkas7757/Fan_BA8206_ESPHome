# Fan_BA8206_ESPHome — Testing

This branch (`feature/review-tests-docs`) adds an off-device test suite under `tests/` plus
this overview. The component source lives in `esphome/components/ba8206/`; the test configs
pull it in via `external_components: source: ../../../esphome/components`.

Both scenarios here are **off-device** (no ESP, no BA8206 hardware, no PCF8575). They run on
this machine in seconds.

## One-time environment setup

The off-device tests use the ESPHome toolchain (the `esphome` CLI) and a C++ compiler. Set up
the workspace dev venv once — full details are in the workspace `DEV_ENVIRONMENT.md`:

```bash
# Python 3.11+ venv at the workspace root (NOT this repo) with esphome installed editable
# from the sibling esphome/ platform source.
python3.11 -m venv /home/hoangminh/AgentsWork/Claude/HA/esphome/.venv
source /home/hoangminh/AgentsWork/Claude/HA/esphome/.venv/bin/activate
pip install --upgrade pip setuptools wheel
pip install -e /home/hoangminh/AgentsWork/Claude/HA/esphome/esphome
```

The run scripts default to that venv; override with `BA8206_VENV=/path/to/venv` if yours
lives elsewhere. Additional per-scenario needs:

- **A2 (host unit tests)**: a host `g++` (standard on this machine). No venv needed for A2
  itself, but having it doesn't hurt.

## Scenario index

| # | Scenario | Dir | What it tests | Run |
|---|----------|-----|---------------|-----|
| A1 | config validation matrix | `tests/config_matrix/` | `CONFIG_SCHEMA` + `to_code` (fan + timer text_sensor + settimer button wiring) across all `independent_onoff`/`boot_off`/`interval` combos | `bash tests/config_matrix/run.sh` |
| A2 | host unit tests | `tests/host_unit_tests/` | `fanmode_id_from_str()` lookup + guard, the timer string table, the PCF8575 LED-matrix → state decode (`update_state`), and the `control()` → button-queue builder incl. speed-wrap + unknown-preset guard | `bash tests/host_unit_tests/build.sh` |

Run both at once:

```bash
bash tests/run_all.sh
```

## Recommended order

1. `bash tests/run_all.sh` — off-device baseline (A1 + A2). Everything should pass.
2. If editing the component, re-run `run_all.sh`; A2's decode/control tests guard the core
   logic against regressions, and A1 catches schema/codegen breaks.

## Notes

- The host unit tests compile the **reviewed** component (`ba8206.cpp`) unmodified against
  minimal ESPHome stubs in `tests/host_unit_tests/stubs/` (the stubs shadow the real headers on
  the include path). `update_state()` was moved from `private` to `protected` solely so a
  test subclass can re-expose it; it is not part of the public API and runtime callers are
  unchanged.
- `secrets.yaml` (Wi-Fi creds) is gitignored; the matrix configs omit wifi/api/ota entirely
  so no secrets are needed for A1. The example `esphome/test-fan.yaml` does use `!secret`;
  supply a `secrets.yaml` next to it (or substitute values) before compiling that config.
- See `DESIGN.md` for the LED-matrix map and the command-queue state machine, and
  `REVIEW.md` for the source-review findings and the fixes applied on this branch.