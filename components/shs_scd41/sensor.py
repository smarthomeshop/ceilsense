"""One I2C owner for the SCD41, including stop, configuration and FRC."""
import esphome.codegen as cg
import esphome.config_validation as cv
from esphome.components import i2c, sensirion_common, sensor, switch, number, text_sensor
from esphome.const import (
    CONF_CO2, CONF_HUMIDITY, CONF_ID, CONF_MEASUREMENT_MODE, CONF_TEMPERATURE,
    CONF_AMBIENT_PRESSURE_COMPENSATION_SOURCE, CONF_TEMPERATURE_OFFSET,
    CONF_UPDATE_INTERVAL, ICON_MOLECULE_CO2, ICON_THERMOMETER,
)

DEPENDENCIES = ["i2c", "number", "switch", "text_sensor"]
AUTO_LOAD = ["sensirion_common"]

# The offset is a 16-bit word in units of 175 / 65536 degrees.
OFFSET_SCHEMA = cv.All(cv.temperature_delta, cv.float_range(min=0, max=175 * 65535 / 65536))

SCD41 = cg.esphome_ns.namespace("shs_scd41").class_(
    "SCD41", cg.PollingComponent, sensirion_common.SensirionI2CDevice
)


def check_timing(config):
    if config[CONF_UPDATE_INTERVAL].total_milliseconds not in (30000, 60000):
        raise cv.Invalid("Use a 30s or 60s CeilSense SCD41 interval")
    return config


CONFIG_SCHEMA = cv.All(
    cv.Schema({
        cv.GenerateID(): cv.declare_id(SCD41),
        cv.Required(CONF_CO2): sensor.sensor_schema(kind=sensor.CARBON_DIOXIDE, icon=ICON_MOLECULE_CO2),
        cv.Required(CONF_TEMPERATURE): sensor.sensor_schema(
            kind=sensor.TEMPERATURE, icon=ICON_THERMOMETER, accuracy_decimals=2
        ),
        cv.Required(CONF_HUMIDITY): sensor.sensor_schema(kind=sensor.HUMIDITY, accuracy_decimals=2),
        cv.Required(CONF_TEMPERATURE_OFFSET): OFFSET_SCHEMA,
        cv.Optional(CONF_AMBIENT_PRESSURE_COMPENSATION_SOURCE): cv.use_id(sensor.Sensor),
        cv.Required(CONF_MEASUREMENT_MODE): cv.one_of("low_power_periodic", lower=True),
        cv.Required("asc_switch"): cv.use_id(switch.Switch),
        cv.Required("asc_target"): cv.use_id(number.Number),
        cv.Required("reference"): cv.use_id(number.Number),
        cv.Required("asc_status"): cv.use_id(text_sensor.TextSensor),
        cv.Required("frc_status"): cv.use_id(text_sensor.TextSensor),
    }).extend(cv.polling_component_schema("30s")).extend(i2c.i2c_device_schema(0x62)),
    check_timing,
)


async def to_code(config):
    var = await i2c.new_i2c_component(config)
    cg.add(var.set_offset(config[CONF_TEMPERATURE_OFFSET]))
    for key in (CONF_CO2, CONF_TEMPERATURE, CONF_HUMIDITY):
        cg.add(getattr(var, "set_" + key)(await sensor.new_sensor(config[key])))
    if CONF_AMBIENT_PRESSURE_COMPENSATION_SOURCE in config:
        cg.add(var.set_pressure(await cg.get_variable(config[CONF_AMBIENT_PRESSURE_COMPENSATION_SOURCE])))
    for key in ("asc_switch", "asc_target", "reference", "asc_status", "frc_status"):
        cg.add(getattr(var, "set_" + key)(await cg.get_variable(config[key])))
