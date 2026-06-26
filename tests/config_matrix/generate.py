#!/usr/bin/env python3
"""Generate a curated matrix of ba8206 config YAMLs for off-device validation.

Each generated config exercises a different combination of the ba8206 component's
flags (independent_onoff, boot_off) and the poll interval, so `esphome config` can confirm
the schema and codegen (to_code: fan + timer text_sensor + settimer button wiring) work
across the board. Configs intentionally omit wifi/api/ota so no secrets are required and
no toolchain is needed.

Run:  python3 generate.py
Output: ./configs/matrix_<NN>_<slug>.yaml
"""
from __future__ import annotations
import os

HERE = os.path.dirname(os.path.abspath(__file__))

# (independent_onoff, boot_off, interval)
CASES = [
    # 0 - all defaults (interval default 1)
    (False, False, 1),
    # 1 - independent on/off (K chip variant)
    (True,  False, 1),
    # 2 - boot off
    (False, True,  1),
    # 3 - independent + boot off
    (True,  True,  1),
    # 4 - longer poll interval
    (False, False, 50),
    # 5 - independent + longer interval
    (True,  False, 100),
]

HEADER = """\
esphome:
  name: "ba8206-matrix-{idx:02d}"
  friendly_name: "BA8206 Matrix {idx:02d}"
  min_version: 2024.11.0
  name_add_mac_suffix: false

external_components:
  - source: ../../../esphome/components

esp8266:
  board: esp01_1m

logger:

i2c:
  sda: GPIO04
  scl: GPIO05
  scan: true
  id: bus_a
  frequency: 800kHz

fan:
  - platform: ba8206
    id: my_fan
    name: "Fan Controller {idx:02d}"
    address: 0x20
    i2c_id: bus_a
"""

def slug(c):
    indep, boot_off, interval = c
    parts = []
    parts.append("indep" if indep else "noindep")
    parts.append("bootoff" if boot_off else "nobootoff")
    parts.append(f"int{interval}")
    return "_".join(parts)

def flags_block(c):
    indep, boot_off, interval = c
    lines = []
    lines.append(f"    independent_onoff: {'true' if indep else 'false'}")
    lines.append(f"    boot_off: {'true' if boot_off else 'false'}")
    lines.append(f"    interval: {interval}")
    return "\n".join(lines)

def main():
    out_dir = os.path.join(HERE, "configs")
    os.makedirs(out_dir, exist_ok=True)
    manifest = []
    for i, c in enumerate(CASES):
        body = HEADER.format(idx=i) + flags_block(c) + "\n"
        fname = f"matrix_{i:02d}_{slug(c)}.yaml"
        with open(os.path.join(out_dir, fname), "w") as f:
            f.write(body)
        manifest.append((fname, c))
    with open(os.path.join(HERE, "configs", "MATRIX.txt"), "w") as f:
        for fname, c in manifest:
            f.write(f"{fname}\t{c}\n")
    print(f"Generated {len(manifest)} configs in {out_dir}")

if __name__ == "__main__":
    main()