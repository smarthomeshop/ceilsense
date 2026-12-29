# CeilSense V1 Complete CO₂ controls

Use the full profile for your radar, network and cloud preference. The standard profiles include the local SCD41 component and its settings. Keep the directory structure intact if you copy files. Basic profiles do not use this component.

## Migrating custom ESPHome configurations

- Keep the existing sensor ID `scd41_sensor` and the existing CO₂, humidity and temperature entities. Remove overrides that select `platform: scd4x`. Only one driver may use address 0x62.
- Keep low-power periodic mode. The normal interval is 30 seconds. This component also accepts 60 seconds. Keep the BMP pressure interval at 60 seconds. Manual calibration requires recent pressure data.
- The `scd4x_asc` substitution sets the first-boot default. For direct overrides of `automatic_self_calibration` or the calibration target, note your settings, remove the old keys and set **CO2 Automatic Self-Calibration** and **CO2 ASC Target** in Home Assistant. Check **CO2 ASC Status** for confirmation. Older sensors may not report the target.
- Replace any custom `scd4x.perform_forced_calibration` action with a deliberate press of the existing manual calibration button. Check **CO2 Calibration Reference** against a known reference concentration. Wait until readings are stable and check **CO2 Manual Calibration Status** afterwards. Never trigger calibration automatically on boot or after an uncertain result.
