#include "shs_scd41.h"
#include "esphome/core/hal.h"
#include <string>

namespace esphome::shs_scd41 {

// Sensirion SCD4x I2C driver. Commands that require idle run only after STOP + 510 ms.
static constexpr uint16_t STOP = 0x3f86, LOW_POWER = 0x21ac, SERIAL = 0x3682;
static constexpr uint16_t OFFSET = 0x241d, OFFSET_GET = 0x2318, ALTITUDE = 0x2427, PRESSURE = 0xe000;
static constexpr uint16_t ASC_SET = 0x2416, ASC_GET = 0x2313, TARGET_SET = 0x243a, TARGET_GET = 0x233f;
static constexpr uint16_t READY = 0xe4b8, READ = 0xec05, FRC = 0x362f;

void SCD41::setup() {
  // Observe even a change and reversal between ticks or while STOP settles.
  // Callbacks only invalidate the window. All bus work stays in the scheduler.
  ref_->add_on_state_callback([this](float) { observe_settings_(); });
  target_->add_on_state_callback([this](float) { observe_settings_(); });
  enabled_->add_on_state_callback([this](bool) { observe_settings_(); });
  // A 60 s BMP may retain a finite value when the bus goes silent.
  if (pressure_) {
    pressure_->add_on_state_callback([this](float hpa) {
      if (!pressure_valid_() || !std::isfinite(hpa) || hpa < 700 || hpa > 1200 ||
          std::fabs(hpa - pressure_sent_) >= 1.0f) {
        pressure_sent_ = 0;
        clear_samples_();
      }
      pressure_at_ = millis();
      pressure_seen_ = true;
    });
  }
  set_interval(500, [this]() { watch_(); poll_clock_(); });  // Installed once, never on a retry.
  set_timeout(1000, [this]() { sync_stop_(3); });
}

void SCD41::frc_state_(const char *state) {
  if (last_result_) frc_->publish_state(std::string(state) + " | Last: " + last_result_);
  else frc_->publish_state(state);
}

bool SCD41::set_(uint16_t command, uint16_t value) {
  const bool ack = write_command(command, value);
  delay(1);  // The write may have arrived even if its ACK was lost.
  return ack;
}

// One timeout chain. After an uncertain STOP/START always regain idle first.
// Only restored preferences are re-applied, never a calibration command.
void SCD41::sync_stop_(uint8_t attempts) {
  phase_ = Phase::SYNC;
  clear_samples_();
  pressure_sent_ = 0;
  const bool stopped = write_command(STOP);
  set_timeout(510, [this, attempts, stopped]() {
    if (!stopped) {
      if (attempts <= 1) return recover_();
      return sync_stop_(attempts - 1);
    }
    uint16_t serial[3];
    if (!get_register(SERIAL, serial, 3, 1) || !set_(OFFSET, offset_) || !set_(ALTITUDE, 0))
      return recover_();
    reference_ = read_reference_();
    desired_ = request_();
    initialized_ = true;
    frc_state_("Waiting for stable CO2");
    configure_idle_();
    start_();
  });
}

void SCD41::recover_() {
  phase_ = Phase::SYNC;
  clear_samples_();
  status_set_warning();
  retries_ = 0;
  mode_confirmed_ = false;
  attempted_ = INVALID;
  report_ = "Sensor recovery - ASC unconfirmed";
  asc_->publish_state(report_);
  frc_state_("Blocked - sensor recovery");
  set_timeout(backoff_, [this]() { sync_stop_(3); });
  backoff_ = backoff_ < 30000 ? 2 * backoff_ : 60000;
}

void SCD41::miss_() {
  clear_samples_();
  if (millis() - started_ < 30000) return;  // A first low-power conversion may still be busy.
  status_set_warning();
  if (++misses_ >= 3) recover_();
}

void SCD41::start_() {
  outside_range_ = false;
  phase_ = Phase::SYNC;
  clear_samples_();
  if (write_command(LOW_POWER)) {
    retries_ = misses_ = 0;
    started_ = millis();
    first_probe_ = get_update_interval() == 30000;
    extra_sample_ = extra_read_ = repoll_ = false;
    phase_ = Phase::RUN;
    if (pressure_) {
      delay(1);
      pressure_update_();
    }
    return;
  }
  status_set_warning();
  asc_->publish_state("Start failed - ASC unconfirmed");
  if (++retries_ > 2) return recover_();
  set_timeout(1000, [this]() { sync_stop_(2); });
}

void SCD41::configure_idle_(bool retry) {
  // STOP can succeed after a sensor-only reset. Restore a confirmed identical
  // request now, but never let cancellation bypass the debounce for a new one.
  const bool same = mode_confirmed_ && desired_ == attempted_;
  if (desired_ == INVALID || (!same && settling_ && millis() - changed_ < QUIET_MS)) {
    attempted_ = INVALID;
    mode_confirmed_ = asc_retried_ = false;
    report_ = desired_ == INVALID ? "Invalid ASC target - not applied" : "Change pending - ASC unconfirmed";
    asc_->publish_state(report_);
    return;
  }
  if (retry && desired_ == attempted_) asc_retried_ = true;
  settling_ = false;
  apply_(desired_);
}

void SCD41::apply_(uint16_t request) {
  // The request and the verified on/off mode must never be conflated.
  if (attempted_ != request) asc_retried_ = false;
  mode_confirmed_ = false;
  asc_attempt_at_ = millis();
  attempted_ = request;
  auto finish = [this](const char *message) {
    report_ = message;
    asc_->publish_state(message);
  };
  if (request == INVALID) return finish("Invalid ASC target - not applied");
  const uint16_t enable = request != 0;
  uint16_t actual;
  if (!set_(ASC_SET, enable) || !get_register(ASC_GET, actual, 1) || actual != enable) {
    return finish(asc_retried_ ? "ASC mode unconfirmed after retry - FRC blocked" :
                                "ASC mode unconfirmed - retry pending, FRC blocked");
  }
  mode_confirmed_ = true;
  if (!enable) return finish("Off - confirmed");
  // Older SCD41 firmware may lack the target command. Do not write blindly.
  if (!get_register(TARGET_GET, actual, 1)) return finish("On - target unsupported or unreadable");
  if (actual != request) {
    // After a lost ACK the chip may still have stored the new target.
    // Wait the full write time and use GET_TARGET as the only confirmation.
    set_(TARGET_SET, request);
    if (!get_register(TARGET_GET, actual, 1)) return finish("On - target unconfirmed");
    if (actual != request) return finish("On - target readback mismatch");
  }
  finish("On - target confirmed");
}

void SCD41::observe_settings_() {
  if (!initialized_) return;  // Ignore preference restoration, not edits during recovery.
  const uint32_t now = millis();
  const auto current = request_();
  const auto ref = read_reference_();
  if (current != desired_ || ref != reference_) {
    clear_samples_();
    reference_ = ref;
    if (phase_ == Phase::RUN && reference_ == INVALID) frc_state_("Invalid calibration reference");
    if (current != desired_) {
      desired_ = current;
      changed_ = now;
      settling_ = true;
      asc_->publish_state(current == INVALID ? "Invalid ASC target" :
                          current == attempted_ ? report_ :
                          mode_confirmed_ ? "Change pending" : "Change pending - ASC unconfirmed");
    }
  }
}

void SCD41::watch_() {
  if (pressure_seen_ && millis() - pressure_at_ > 75000) pressure_seen_ = false;
  if (phase_ == Phase::SYNC) return;
  if (!pressure_matches_()) {
    pressure_sent_ = 0;
    clear_samples_();
  }
  observe_settings_();
  const uint32_t now = millis();
  const auto current = desired_;
  if (count_ && now - last_ > get_update_interval() + 5000) clear_samples_();
  const bool retry = current == attempted_ && !mode_confirmed_ && !asc_retried_ && now - asc_attempt_at_ >= 15000;
  if (phase_ != Phase::RUN || current == INVALID || (current == attempted_ && !retry) ||
      now - changed_ < QUIET_MS) return;
  phase_ = Phase::CONFIG;
  clear_samples_();
  const bool stopped = write_command(STOP);
  set_timeout(510, [this, stopped, retry]() {
    watch_();  // A queued UI change can arrive while STOP settles.
    if (!stopped) {
      if (retry) asc_retried_ = true;
      asc_->publish_state("Stop failed - ASC unconfirmed");
      return sync_stop_(2);
    }
    // A standalone reset can ACK STOP before the missed-poll threshold.
    // Restore volatile compensation even when this queued edit was cancelled.
    if (!restore_compensation_()) return recover_();
    configure_idle_(retry);
    start_();
  });
}

bool SCD41::restore_compensation_() {
  pressure_sent_ = 0;  // Re-send fresh BMP data after START, even if unchanged.
  uint16_t actual;
  return set_(OFFSET, offset_) && get_register(OFFSET_GET, actual, 1) &&
         actual == offset_ && set_(ALTITUDE, 0);
}

bool SCD41::pressure_valid_() const {
  return !pressure_ || (pressure_seen_ && millis() - pressure_at_ <= 75000 &&
                        std::isfinite(pressure_->state) && pressure_->state >= 700 && pressure_->state <= 1200);
}

bool SCD41::pressure_matches_() const {
  // A whole hPa of hysteresis avoids resets around integer/rounding boundaries.
  return !pressure_ || (pressure_valid_() && std::fabs(pressure_->state - pressure_sent_) < 1.0f);
}

bool SCD41::pressure_update_() {
  if (pressure_matches_()) return true;
  pressure_sent_ = 0;
  clear_samples_();
  if (pressure_valid_()) {
    const auto value = static_cast<uint16_t>(std::lround(pressure_->state));
    if (set_(PRESSURE, value)) pressure_sent_ = value;
  }
  // An already available sample predates this command. Count only later samples.
  return false;
}

// Use the existing watchdog tick, not additional timers. At startup the
// ESPHome poll can fall just before the first low-power frame.
void SCD41::poll_clock_() {
  if (phase_ != Phase::RUN) return;
  const uint32_t now = millis();
  if (repoll_) {
    if (now - poll_at_ < 2000) return;
  } else if (!first_probe_ || now - started_ < 32000) {
    return;
  }
  const bool second = repoll_;
  extra_read_ = true;
  poll_(second);
}

void SCD41::update() {
  // A read just supplied by the guard must not cause another early sample.
  const uint32_t quiet = extra_sample_ ? get_update_interval() - 5000 : 2500;
  if (phase_ != Phase::RUN || repoll_ || (extra_read_ && millis() - poll_at_ < quiet)) return;
  extra_read_ = false;
  poll_(false);
}

void SCD41::poll_(bool second) {
  poll_at_ = millis();
  extra_sample_ = false;
  repoll_ = false;
  if (poll_at_ - started_ >= 32000) first_probe_ = false;
  uint16_t flags, raw[3];
  const bool compensated = pressure_update_();
  if (!get_register(READY, flags, 1) || flags == INVALID) return miss_();
  if (!(flags & 0x07ff)) {
    if (second) return miss_();
    repoll_ = true;
    if (ready_shown_) frc_state_("Waiting for fresh CO2");
    ready_shown_ = false;
    return;
  }
  if (!get_register(READ, raw, 3, 1) || raw[0] == 0 || raw[0] == INVALID) return miss_();
  first_probe_ = false;
  extra_sample_ = extra_read_;
  misses_ = 0;
  backoff_ = 3000;
  if (pressure_matches_()) status_clear_warning();
  else status_set_warning();
  if (compensated) sample_(raw[0]);
  co2_->publish_state(raw[0]);
  temp_->publish_state(-45.0f + 175.0f * raw[1] / 65536.0f);
  rh_->publish_state(100.0f * raw[2] / 65536.0f);
}

void SCD41::sample_(uint16_t value) {
  const uint32_t now = millis();
  const uint32_t interval = get_update_interval();
  if (value < 400 || value > 5000) {
    clear_samples_();
    if (!outside_range_) frc_state_("Blocked - CO2 outside 400-5000 ppm");
    outside_range_ = true;
    return;
  }
  if (outside_range_) {
    outside_range_ = false;
    frc_state_("Waiting for stable CO2");
  }
  if (count_ && (now - last_ > interval + 5000 || now - last_ < interval - 5000 ||
                 value + 30 < max_ || value > min_ + 30)) clear_samples_();
  if (!count_) {
    first_ = now;
    min_ = max_ = value;
  }
  if (value < min_) min_ = value;
  if (value > max_) max_ = value;
  last_ = now;
  if (count_ < 255) ++count_;
  if (!ready_shown_ && ready_()) {
    ready_shown_ = true;
    frc_state_("Stable - verify known reference before pressing");
  }
}

bool SCD41::ready_() const {
  return mode_confirmed_ && !repoll_ && pressure_matches_() && reference_ != INVALID && desired_ != INVALID && desired_ == attempted_ &&
         count_ >= (get_update_interval() == 30000 ? 8 : 5) &&
         last_ - first_ > 180000 && millis() - last_ <= get_update_interval() + 5000;
}

void SCD41::calibrate() {
  if (phase_ != Phase::RUN) {
    if (phase_ != Phase::MANUAL) frc_state_("Blocked - sensor not ready");
    return;
  }
  watch_();
  if (phase_ == Phase::RUN && !mode_confirmed_) {
    frc_state_("Blocked - ASC mode unconfirmed");
    return;
  }
  if (phase_ != Phase::RUN || !ready_()) {
    frc_state_(outside_range_ ? "Blocked - CO2 outside 400-5000 ppm" :
                                "Blocked - check reference and stable CO2 >3 min");
    return;
  }
  // A low-power sensor need not have another frame yet. Probe it now and
  // reject an outlier if a newer frame is already waiting.
  uint16_t flags, raw[3];
  if (!get_register(READY, flags, 1) || flags == INVALID || ((flags & 0x07ff) && !get_register(READ, raw, 3, 1))) {
    last_result_ = "FRC aborted - sensor communication";
    return recover_();
  }
  if ((flags & 0x07ff) && (raw[0] < 400 || raw[0] > 5000 ||
                          raw[0] + 30 < max_ || raw[0] > min_ + 30)) {
    last_result_ = "FRC aborted - unstable CO2";
    clear_samples_();
    return;
  }
  last_result_ = nullptr;
  ready_shown_ = false;
  phase_ = Phase::MANUAL;
  frc_state_("Calibration requested");
  const bool stopped = write_command(STOP);
  set_timeout(510, [this, stopped]() {
    watch_();
    if (!stopped || !ready_()) {
      last_result_ = "FRC aborted - stop, settings or data changed";
      frc_state_("Aborted");
      if (!stopped) return sync_stop_(2);
      return abort_idle_();
    }
    // A reset may still ACK STOP. Verify both volatile settings while idle.
    uint16_t mode, offset;
    if (!get_register(ASC_GET, mode, 1) || mode != (desired_ != 0) ||
        !get_register(OFFSET_GET, offset, 1) || offset != offset_) {
      last_result_ = "FRC aborted - sensor configuration changed or unreadable";
      return recover_();
    }
    watch_();
    if (!ready_()) {
      last_result_ = "FRC aborted - stale settings or data";
      frc_state_("Aborted");
      return abort_idle_();
    }
    manual_idle_();
  });
}

void SCD41::abort_idle_() {
  // STOP was acknowledged and has settled. A simultaneous sensor reset
  // can invalidate even a previously confirmed, unchanged configuration.
  clear_samples_();
  if (!restore_compensation_()) return recover_();
  configure_idle_();
  start_();
}

void SCD41::manual_idle_() {
  const bool sent = write_command(FRC, reference_);
  clear_samples_();
  // Even an ambiguous bus failure can mean the command reached the sensor.
  set_timeout(410, [this, sent]() {
    uint16_t correction;
    if (!sent || !read_data(correction)) {
      last_result_ = "FRC unconfirmed - communication error";
      return recover_();  // A reset may have erased all settings. Never repeat FRC.
    }
    if (correction == 0xffff) last_result_ = "FRC rejected by sensor";
    else last_result_ = "FRC confirmed by sensor";
    frc_state_("Waiting for stable CO2");
    start_();
  });
}

}  // namespace esphome::shs_scd41
