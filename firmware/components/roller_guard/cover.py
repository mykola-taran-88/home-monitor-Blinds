import esphome.codegen as cg
import esphome.config_validation as cv
import esphome.final_validate as fv
from esphome.components import cover, output, esp32
from esphome.components.gpio.output import GPIOBinaryOutput
from esphome.components.esp32.gpio import ESP32InternalGPIOPin

ns = cg.esphome_ns.namespace("roller_guard")
RollerGuard = ns.class_("RollerGuard", cg.Component, cover.Cover)
CONFIG_SCHEMA = cover.cover_schema(RollerGuard).extend({
    cv.Required("pwm_output"): cv.use_id(output.FloatOutput),
    cv.Required("ain1_output"): cv.use_id(output.BinaryOutput),
    cv.Required("ain2_output"): cv.use_id(output.BinaryOutput),
    cv.Required("standby_output"): cv.use_id(GPIOBinaryOutput),
    cv.Optional("motor_max_on_ms", default=45000): cv.int_range(min=1000, max=120000),
    cv.Required("taron_device_id"): cv.string_strict,
    cv.Required("mqtt_host"): cv.string_strict,
    cv.Required("mqtt_username"): cv.string_strict,
    cv.Required("mqtt_password"): cv.string_strict,
    cv.Required("cloud_url"): cv.string_strict,
    cv.Required("device_token"): cv.string_strict,
    cv.Optional("home_id", default="home-main"): cv.string_strict,
}).extend(cv.COMPONENT_SCHEMA)

def _validate_standby(config):
    outputs=fv.full_config.get().get("output",[])
    parent=next((item for item in outputs if str(item.get("id"))==str(config["standby_output"])),None)
    pin=parent.get("pin",{}) if parent else {}
    pin_id=pin.get("id")
    if (not parent or pin.get("number")!=10 or pin.get("inverted",False)
        or parent.get("inverted",False) or "power_supply" in parent
        or pin_id is None or not pin_id.type.inherits_from(ESP32InternalGPIOPin)):
        raise cv.Invalid("Output safety ISR requires non-inverted internal GPIO10 for standby_output, without power_supply; pin="+str(pin))

FINAL_VALIDATE_SCHEMA=_validate_standby

async def to_code(config):
    var = await cover.new_cover(config)
    await cg.register_component(var, config)
    for field in ("pwm_output", "ain1_output", "ain2_output", "standby_output"):
        cg.add(getattr(var, "set_" + field)(await cg.get_variable(config[field])))
    cg.add(var.set_motor_max_on_ms(config["motor_max_on_ms"]))
    cg.add(var.set_device_id(config["taron_device_id"]))
    cg.add(var.set_home_id(config["home_id"]))
    for field in ("mqtt_host", "mqtt_username", "mqtt_password"):
        cg.add(getattr(var, "set_" + field)(config[field]))
    cg.add(var.set_cloud_url(config["cloud_url"]))
    cg.add(var.set_device_token(config["device_token"]))
    esp32.add_idf_component(name="espressif/esp_websocket_client", ref="1.6.1")
    esp32.request_tls()
    esp32.add_idf_sdkconfig_option("CONFIG_MBEDTLS_CERTIFICATE_BUNDLE", True)
    esp32.add_idf_sdkconfig_option("CONFIG_MBEDTLS_CERTIFICATE_BUNDLE_DEFAULT_FULL", True)
