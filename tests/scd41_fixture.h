#pragma once
#include <cassert>
#include <cstdint>
#include <cmath>
#include <functional>
#include <string>
#include <utility>
#include <vector>

// Minimal clock, entity and checked-word interfaces. This deliberately does
// not emulate the I2C electrical layer, NVS, transport or Sensirion CRC.
namespace esphome {
inline uint32_t now;
inline uint32_t millis() { return now; }
inline void delay(uint32_t ms) { now += ms; }
namespace sensor {
struct Sensor {
  float state{NAN};
  unsigned publications{};
  std::function<void(float)> callback;
  void add_on_state_callback(std::function<void(float)> fn) { callback = std::move(fn); }
  void publish_state(float value) { ++publications; state = value; if (callback) callback(value); }
};
}
template<typename T> struct Setting {
  T state;
  std::function<void(T)> callback{};
  void add_on_state_callback(std::function<void(T)> fn) {callback=std::move(fn);}
  void publish_state(T v) {state=v;if(callback)callback(v);}
};
namespace number { using Number=Setting<float>; }
namespace switch_ { using Switch=Setting<bool>; }
namespace text_sensor {
struct TextSensor {
  std::string state;
  void publish_state(const std::string &msg) { state = msg; }
  bool has(const char *part) const { return state.find(part) != std::string::npos; }
};
}
struct PollingComponent {
  virtual void setup() = 0;
  virtual void update() = 0;
  std::function<void()> pending, watch;
  unsigned wait{}, period{30000};
  bool failed{}, warning{};
  uint32_t get_update_interval() const { return period; }
  void set_interval(unsigned ms, std::function<void()> fn) { assert(ms == 500 && !watch); watch = std::move(fn); }
  void set_timeout(unsigned ms, std::function<void()> fn) {
    assert(!pending);
    pending = std::move(fn);
    wait = ms;
  }
  void next(unsigned ms) {
    assert(pending && wait == ms);
    now += ms;
    auto fn = std::move(pending);
    pending = {};
    fn();
  }
  void mark_failed() { failed = true; }
  void status_set_warning() { warning = true; }
  void status_clear_warning() { warning = false; }
};
namespace sensirion_common {
struct SensirionI2CDevice {
  struct Command { uint16_t code, value; };
  std::vector<Command> writes;
  bool running{}, asc{}, ignore_target{}, silent{}, asc_mismatch{}, no_result{};
  uint16_t lost_ack{}, offset{};
  // Hardware produces a new frame every 30 s regardless of the polling phase.
  uint32_t first_frame{}, started{}, consumed{}, ready_queries{};
  unsigned frames() const {
    uint32_t elapsed=now-started;
    return elapsed<first_frame ? 0 : 1+(elapsed-first_frame)/30000;
  }
  bool setting{};
  uint32_t set_at{};
  void check_idle() {
    assert(!setting || now - set_at >= 1);
    setting = false;
  }
  uint16_t target{400}, reading{425}, ready{1}, correction{0x8000}, reject{}, fail_read{};
  unsigned target_reads{}, target_read_failure{}, reads{};
  unsigned sent(uint16_t code, int value = -1) const {
    unsigned n = 0;
    for (auto c : writes) if (c.code == code && (value < 0 || c.value == value)) ++n;
    return n;
  }
  bool write_command(uint16_t c, uint16_t value = 0) {
    check_idle();
    writes.push_back({c, value});
    if (c==0x241d || c==0x2427 || c==0x2416 || c==0x243a || c==0xe000) {
      setting=true;
      set_at=now;
    }
    if (reject == c) return false;
    if (c == 0x3f86) { running = false; return lost_ack != c; }
    if (c == 0x21ac) { assert(!running); running = true; started=now; consumed=0; return lost_ack != c; }
    if (c == 0xe000) return running && lost_ack!=c;
    assert(!running);
    if (c == 0x241d) offset=value;
    if (c == 0x2416) asc = value;
    if (c == 0x243a) { assert(asc); if (!ignore_target) target = value; }
    return lost_ack!=c;
  }
  bool get_register(uint16_t c, uint16_t &out, uint8_t ms) {
    assert(ms >= 1);
    check_idle();
    ++reads;
    if (fail_read == c) return false;
    if (c == 0xe4b8) {
      if (!running) return false;
      ++ready_queries;
      out = first_frame ? frames()>consumed : ready;
    } else if (c==0x2318) {
      assert(!running);out=offset;
    } else if (c == 0x2313) {
      assert(!running);
      out = asc_mismatch ? !asc : asc;
    } else {
      assert(c == 0x233f && !running && asc);
      if (++target_reads == target_read_failure || silent) return false;
      out = target;
    }
    return true;
  }
  bool get_register(uint16_t c, uint16_t *out, uint8_t n, uint8_t ms) {
    assert(n == 3 && ms >= 1);
    check_idle();
    ++reads;
    if (fail_read == c) return false;
    if (c == 0x3682) { assert(!running); return true; }
    assert(c == 0xec05 && running);
    if (first_frame) {assert(frames()>consumed);consumed=frames();}
    out[0] = reading;
    out[1] = 32768;
    out[2] = 32768;
    return true;
  }
  bool read_data(uint16_t &result) {
    assert(!running);
    result = correction;
    return !no_result;
  }
};
}
}  // namespace esphome
