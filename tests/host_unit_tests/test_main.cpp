// Host unit tests for the ba8206 fan component. Compiles the UNMODIFIED component
// (ba8206.cpp) against minimal ESPHome stubs and exercises:
//   - fanmode_id_from_str(): the new array+guard preset-name lookup (regression guard for
//     the std::map removal; a miss used to silently yield OFF and drive bogus press counts).
//   - STR_FANTIMER_STR[]: the 16-entry half-hour timer label table.
//   - update_state(): the PCF8575 LED-matrix -> fan-state decode (the core read path),
//     via a stubbed I2C that returns canned LED-scan bytes.
//   - control(): the HA-call -> button-queue builder, including the speed-wrap math and the
//     unknown-preset guard.
// No ESP device, no network, no PlatformIO.
#include "ba8206.h"
#include "test_framework.h"

#include <cstdint>
#include <string>
#include <vector>

using namespace esphome::ba8206;

namespace esphome {
uint32_t g_millis = 0;
}

// Test-only subclass re-exposing the protected methods.
struct TestFan : public FanBA8206 {
  using FanBA8206::update_state;
  using FanBA8206::control;
};

// Decode the button index from an I2C "on" write (data[0] = ~(1 << button)).
static uint8_t button_from_write(const std::vector<uint8_t> &w) {
  uint8_t bits = static_cast<uint8_t>((~w[0]) & 0xFF);  // the one cleared bit = the button
  for (uint8_t i = 0; i < 8; i++) {
    if (bits & (1 << i)) return i;
  }
  return 0xFF;
}

// Drive the command pump to completion by firing the button_on/button_off timeouts in order,
// collecting every "on" press. control()/process_command() leave the first on-write already
// performed and a "button_off" timeout pending.
static std::vector<uint8_t> drain_pump(TestFan &fan) {
  std::vector<uint8_t> presses;
  // If control() produced no commands, the pump never ran and last_write_ is empty.
  if (!fan.processing || fan.last_write_.empty()) {
    return presses;
  }
  presses.push_back(button_from_write(fan.last_write_));  // first on-write already done
  while (fan.processing) {
    fan.fire_timeout("button_off");  // writes 0, pops front; empty queue -> processing=false
    if (!fan.processing) break;
    fan.fire_timeout("button_on");  // next on-write
    presses.push_back(button_from_write(fan.last_write_));
  }
  return presses;
}

static void feed_frames(TestFan &fan, const std::vector<uint8_t> &frames) {
  // Queue one read per update_state() call, cycling through `frames`.
  for (size_t i = 0; i < 32; i++) {
    fan.set_next_read(frames[i % frames.size()], 0x00);
  }
  for (size_t i = 0; i < 32; i++) {
    esphome::g_millis += 10;
    fan.update_state();
  }
}

// ---------------------------------------------------------------------------
// TEST 1 — fanmode_id_from_str: name -> id, nullptr/unknown -> INVALID
// ---------------------------------------------------------------------------
static void test_fanmode_id_from_str() {
  g_current_case = "fanmode_id_from_str";
  CHECK_EQ(fanmode_id_from_str(STR_FANMODE_OFF), (int) FAN8206_MODE_OFF);
  CHECK_EQ(fanmode_id_from_str(STR_FANMODE_NORMAL), (int) FAN8206_MODE_NORMAL);
  CHECK_EQ(fanmode_id_from_str(STR_FANMODE_NATURE), (int) FAN8206_MODE_NATURE);
  CHECK_EQ(fanmode_id_from_str(STR_FANMODE_SLEEP), (int) FAN8206_MODE_SLEEP);
  CHECK_EQ(fanmode_id_from_str(nullptr), (int) FAN8206_MODE_INVALID);
  CHECK_EQ(fanmode_id_from_str("bogus"), (int) FAN8206_MODE_INVALID);
  // round-trip: FANMODE_STR[id] -> id
  for (uint8_t i = 0; i < FANMODE_COUNT; i++) {
    CHECK_EQ(fanmode_id_from_str(FANMODE_STR[i]), (int) i);
  }
}

// ---------------------------------------------------------------------------
// TEST 2 — STR_FANTIMER_STR: 16 half-hour entries, correct labels at boundaries
// ---------------------------------------------------------------------------
static void test_timer_string_table() {
  g_current_case = "timer_string_table";
  constexpr size_t N = sizeof(STR_FANTIMER_STR) / sizeof(STR_FANTIMER_STR[0]);
  CHECK_EQ(N, (size_t) 16);
  CHECK_EQ(std::string(STR_FANTIMER_STR[0]), std::string("---"));
  CHECK_EQ(std::string(STR_FANTIMER_STR[1]), std::string("0.5h"));
  CHECK_EQ(std::string(STR_FANTIMER_STR[3]), std::string("1.5h"));
  CHECK_EQ(std::string(STR_FANTIMER_STR[15]), std::string("7.5h"));
}

// ---------------------------------------------------------------------------
// TEST 3 — update_state LED decode: single HIGH-speed LED -> HIGH, on, no osc/mode/timer
// ---------------------------------------------------------------------------
static void test_decode_high_only() {
  g_current_case = "decode_high_only";
  TestFan fan;
  FanBA8206Timer timer;
  fan.set_fan_timer(&timer);
  fan.set_interval_ms(1);
  esphome::g_millis = 0;
  fan.setup();  // initializes fan_state_ to *_INVALID (skipped by default), as on a real boot
  // row0 active (bit7), com1=0 (bit2 -> HIGH), com0/com2 off (bit3,bit1=1). bit0 masked.
  // data[0] = 1<<7 | 1<<3 | 1<<1 = 0x8A
  feed_frames(fan, {0x8A});
  CHECK_TRUE(fan.state);
  CHECK_EQ(fan.speed, 3);  // HIGH
  CHECK_FALSE(fan.oscillating);
  CHECK_EQ(std::string(fan.get_preset_mode().c_str()), std::string(STR_FANMODE_OFF));  // "---"
  CHECK_EQ(timer.state(), std::string("---"));
}

// ---------------------------------------------------------------------------
// TEST 4 — update_state LED decode: MEDIUM + OSC + NORMAL + timer 1.5h (multi-row scan)
// ---------------------------------------------------------------------------
static void test_decode_combined() {
  g_current_case = "decode_combined";
  TestFan fan;
  FanBA8206Timer timer;
  fan.set_fan_timer(&timer);
  fan.set_interval_ms(1);
  esphome::g_millis = 0;
  fan.setup();  // initializes fan_state_ to *_INVALID, as on a real boot
  // Cycle four row snapshots (see DESIGN.md for the LED matrix map):
  //   A: row0 (bit7) com2=0 -> OSC ; com0/com1 off        => 0x8C (1<<7|1<<3|1<<2)
  //   B: row1 (bit6) com1=0 -> MEDIUM ; com0/com2 off     => 0x4A (1<<6|1<<3|1<<1)
  //   C: row2 (bit5) com0=0 -> timer 1h ; com1/com2 off   => 0x26 (1<<5|1<<2|1<<1)
  //   D: row3 (bit4) com0=0 & com2=0 -> 0.5h + NORMAL     => 0x14 (1<<4|1<<2)
  feed_frames(fan, {0x8C, 0x4A, 0x26, 0x14});
  CHECK_TRUE(fan.state);
  CHECK_EQ(fan.speed, 2);  // MEDIUM
  CHECK_TRUE(fan.oscillating);
  CHECK_EQ(std::string(fan.get_preset_mode().c_str()), std::string(STR_FANMODE_NORMAL));
  CHECK_EQ(timer.state(), std::string("1.5h"));  // 0.5h | 1h = 0x03 -> index 3
}

// ---------------------------------------------------------------------------
// TEST 5 — control(): turn on to HIGH from off -> 4 presses of button 5 (ONSPEED + 3 SPEED)
// ---------------------------------------------------------------------------
static void test_control_on_to_high() {
  g_current_case = "control_on_to_high";
  TestFan fan;
  fan.set_independent_onoff(false);
  fan.state = false;
  fan.speed = 0;
  auto call = fan.make_call();
  call.set_state(true).set_speed(3);
  fan.control(call);
  auto presses = drain_pump(fan);
  // ONSPEED(5) + (3-0) SPEED presses, all map to button 5
  CHECK_EQ(presses.size(), (size_t) 4);
  for (auto b : presses) CHECK_EQ(b, (int) FAN8206_BUTTON_SPEED);
}

// ---------------------------------------------------------------------------
// TEST 6 — control(): speed wrap 3->1 is one press (HIGH -> LOW cycles 3->1)
// ---------------------------------------------------------------------------
static void test_control_speed_wrap() {
  g_current_case = "control_speed_wrap";
  TestFan fan;
  fan.set_independent_onoff(false);
  fan.state = true;   // already on -> no on-press
  fan.speed = 3;      // HIGH
  auto call = fan.make_call();
  // The speed-change path lives inside control()'s state=on branch, so the call must carry
  // state=true; fan.state is already true so no on-press is added, only the wrap press(es).
  call.set_state(true).set_speed(1);  // want LOW
  fan.control(call);
  auto presses = drain_pump(fan);
  CHECK_EQ(presses.size(), (size_t) 1);  // 1<3 -> 1+3=4, 4-3=1 press
  CHECK_EQ(presses[0], (int) FAN8206_BUTTON_SPEED);
}

// ---------------------------------------------------------------------------
// TEST 7 — control(): turn off from on -> one OFF (button 7) press
// ---------------------------------------------------------------------------
static void test_control_off() {
  g_current_case = "control_off";
  TestFan fan;
  fan.state = true;
  fan.speed = 2;
  auto call = fan.make_call();
  call.set_state(false);
  fan.control(call);
  auto presses = drain_pump(fan);
  CHECK_EQ(presses.size(), (size_t) 1);
  CHECK_EQ(presses[0], (int) FAN8206_BUTTON_OFF);
}

// ---------------------------------------------------------------------------
// TEST 8 — control(): preset NORMAL -> NATURE while on -> one MODE (button 4) press
// ---------------------------------------------------------------------------
static void test_control_preset_normal_to_nature() {
  g_current_case = "control_preset_normal_to_nature";
  TestFan fan;
  fan.state = true;
  fan.speed = 1;
  fan.set_preset_mode_(STR_FANMODE_NORMAL);
  auto call = fan.make_call();
  call.set_preset_mode(STR_FANMODE_NATURE);
  fan.control(call);
  auto presses = drain_pump(fan);
  CHECK_EQ(presses.size(), (size_t) 1);  // NATURE(2) - NORMAL(1) = 1
  CHECK_EQ(presses[0], (int) FAN8206_BUTTON_MODE);
}

// ---------------------------------------------------------------------------
// TEST 9 — control(): unknown preset name -> no press, no pump (the new guard)
//   Previously the std::map returned 0 (OFF) on a miss and could enqueue a large/huge
//   number of MODE presses. Now fanmode_id_from_str returns INVALID and the block is skipped.
// ---------------------------------------------------------------------------
static void test_control_unknown_preset() {
  g_current_case = "control_unknown_preset";
  TestFan fan;
  fan.state = true;
  fan.speed = 1;
  fan.set_preset_mode_(STR_FANMODE_NORMAL);
  auto call = fan.make_call();
  call.set_preset_mode("bogus");
  fan.control(call);
  CHECK_FALSE(fan.processing);
  CHECK_TRUE(fan.button_queue.empty());
}

// ---------------------------------------------------------------------------
// runner
// ---------------------------------------------------------------------------
int main() {
  test_fanmode_id_from_str();
  test_timer_string_table();
  test_decode_high_only();
  test_decode_combined();
  test_control_on_to_high();
  test_control_speed_wrap();
  test_control_off();
  test_control_preset_normal_to_nature();
  test_control_unknown_preset();
  return report_results();
}