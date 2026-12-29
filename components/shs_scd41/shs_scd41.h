#pragma once

#include <cmath>
#include <cstdint>
#include "esphome/core/component.h"
#include "esphome/components/sensirion_common/i2c_sensirion.h"
#include "esphome/components/number/number.h"
#include "esphome/components/switch/switch.h"
#include "esphome/components/sensor/sensor.h"
#include "esphome/components/text_sensor/text_sensor.h"

namespace esphome::shs_scd41 {

class SCD41 final : public PollingComponent, public sensirion_common::SensirionI2CDevice {
 public:
  void set_offset(float value) {
    // Reject invalid direct callers as well as invalid YAML, before conversion.
    if (value >= 0.0f && value <= 175.0f * 65535.0f / 65536.0f)
      offset_ = static_cast<uint16_t>(value * 65536.0f / 175.0f);
  }
  void set_co2(sensor::Sensor *v) { co2_ = v; }
  void set_temperature(sensor::Sensor *v) { temp_ = v; }
  void set_humidity(sensor::Sensor *v) { rh_ = v; }
  void set_pressure(sensor::Sensor *v) { pressure_ = v; }
  void set_asc_switch(switch_::Switch *v) { enabled_ = v; }
  void set_asc_target(number::Number *v) { target_ = v; }
  void set_reference(number::Number *v) { ref_ = v; }
  void set_asc_status(text_sensor::TextSensor *v) { asc_ = v; }
  void set_frc_status(text_sensor::TextSensor *v) { frc_ = v; }

  void setup() override;
  void update() override;
  void calibrate();
  bool measurement_started() const { return phase_ == Phase::RUN; }

 protected:
  // Exactly one owner of SCD41 traffic. No calls from a second polling driver.
  enum class Phase : uint8_t { SYNC, RUN, CONFIG, MANUAL };
  static constexpr uint32_t QUIET_MS = 5000;
  static constexpr uint16_t INVALID = 0xffff;
  static uint16_t ppm_(float v, unsigned high) {
    return std::isfinite(v) && v >= 400 && v <= high && v == std::floor(v)
               ? static_cast<uint16_t>(v) : INVALID;
  }
  // 0 means off, so editing an inactive target is never a hardware change.
  uint16_t request_() const { return enabled_->state ? ppm_(target_->state, 600) : 0; }
  uint16_t read_reference_() const { return ppm_(ref_->state, 2000); }
  void watch_();
  void observe_settings_();
  void configure_idle_(bool retry = false);
  void apply_(uint16_t request);
  void sync_stop_(uint8_t attempts);
  void recover_();
  void miss_();
  void poll_(bool second);
  void poll_clock_();
  void frc_state_(const char *state);
  bool set_(uint16_t command, uint16_t value);
  bool pressure_valid_() const;
  bool pressure_matches_() const;
  void start_();
  bool restore_compensation_();
  void abort_idle_();
  void manual_idle_();
  void sample_(uint16_t value);
  bool ready_() const;
  bool pressure_update_();
  void clear_samples_() {
    count_ = 0;
    if (ready_shown_ && phase_ == Phase::RUN) frc_state_("Waiting for stable CO2");
    ready_shown_ = false;
  }

  Phase phase_{Phase::SYNC};
  sensor::Sensor *co2_{}, *temp_{}, *rh_{}, *pressure_{};
  number::Number *target_{}, *ref_{};
  switch_::Switch *enabled_{};
  text_sensor::TextSensor *asc_{}, *frc_{};
  uint16_t offset_{}, pressure_sent_{}, attempted_{INVALID}, desired_{INVALID}, reference_{INVALID};
  uint16_t min_{}, max_{}, count_{};
  bool ready_shown_{}, outside_range_{}, initialized_{}, settling_{};
  uint8_t retries_{}, misses_{};
  uint32_t started_{}, backoff_{3000}, pressure_at_{};
  bool pressure_seen_{}, mode_confirmed_{}, asc_retried_{};
  bool first_probe_{}, repoll_{}, extra_read_{}, extra_sample_{};
  uint32_t poll_at_{}, asc_attempt_at_{};
  const char *last_result_{};
  uint32_t changed_{}, first_{}, last_{};
  const char *report_{"Unconfirmed"};
};

}  // namespace esphome::shs_scd41
