"""Control de barras de sonido LG por Bluetooth clasico (SPP). Solo ESP32 original."""

import esphome.codegen as cg
from esphome.components import binary_sensor, button, number, select, switch, text_sensor
from esphome.components.esp32 import (
    add_idf_sdkconfig_option,
    only_on_variant,
    request_bluetooth,
    request_software_coexistence,
)
from esphome.components.esp32.const import VARIANT_ESP32
import esphome.config_validation as cv
from esphome.const import CONF_ID, CONF_MAC_ADDRESS, ENTITY_CATEGORY_DIAGNOSTIC

DEPENDENCIES = ["esp32", "wifi"]
AUTO_LOAD = ["binary_sensor", "button", "number", "select", "switch", "text_sensor"]
CONFLICTS_WITH = ["esp32_ble"]

ns = cg.esphome_ns.namespace("lg_soundbar_bt")
LGSoundbar = ns.class_("LGSoundbar", cg.Component)
SoundbarSwitch = ns.class_("SoundbarSwitch", switch.Switch)
SoundbarNumber = ns.class_("SoundbarNumber", number.Number)
SoundbarSelect = ns.class_("SoundbarSelect", select.Select)
SoundbarButton = ns.class_("SoundbarButton", button.Button)
Control = ns.enum("Control", is_class=True)

# Mismo orden que INPUTS y MODES en lg_soundbar_bt.cpp
INPUTS = ["TV (ARC/Óptica)", "HDMI", "Bluetooth", "USB"]
MODES = [
    "AI Sound Pro",
    "Standard",
    "Cinema",
    "Clear Voice Pro",
    "Sports",
    "Music",
    "Game",
    "Bass Blast",
]

SWITCHES = {
    "connection": (Control.CONNECTION, "mdi:bluetooth-connect"),
    "mute": (Control.MUTE, "mdi:volume-off"),
    "night_mode": (Control.NIGHT_MODE, "mdi:weather-night"),
    "drc": (Control.DRC, "mdi:waveform"),
    "auto_volume": (Control.AUTO_VOLUME, "mdi:volume-equal"),
    "auto_power": (Control.AUTO_POWER, "mdi:power-cycle"),
    "surround": (Control.SURROUND, "mdi:surround-sound"),
    "neural_x": (Control.NEURAL_X, "mdi:surround-sound-7-1"),
}
NUMBERS = {
    # clave: (control, icono, minimo, maximo, paso, unidad)
    "volume": (Control.VOLUME, "mdi:volume-high", 0, 100, 1, None),
    "woofer_level": (Control.WOOFER, "mdi:speaker", -15, 6, 1, "dB"),
    "center_level": (Control.CENTER, "mdi:account-voice", -6, 6, 1, "dB"),
    "rear_level": (Control.REAR, "mdi:speaker-multiple", -6, 6, 1, "dB"),
    "overhead_level": (Control.OVERHEAD, "mdi:arrow-up-bold", -6, 6, 1, "dB"),
    "bass": (Control.BASS, "mdi:music-clef-bass", -6, 6, 1, "dB"),
    "middle": (Control.MIDDLE, "mdi:music-note", -6, 6, 1, "dB"),
    "treble": (Control.TREBLE, "mdi:music-clef-treble", -6, 6, 1, "dB"),
    "dialog": (Control.DIALOG, "mdi:comment-text-outline", 0, 6, 1, None),
    "av_sync": (Control.AV_SYNC, "mdi:timer-sync-outline", 0, 300, 10, "ms"),
    "sleep_timer": (Control.SLEEP, "mdi:timer-outline", 0, 180, 10, "min"),
}
BINARIES = {"subwoofer": "mdi:speaker-wireless", "rear": "mdi:speaker-multiple"}
SELECTS = {
    "input": (Control.INPUT, "mdi:import", INPUTS),
    "sound_mode": (Control.SOUND_MODE, "mdi:equalizer", MODES),
}
TEXTS = {
    "status": "mdi:information-outline",
    "audio_format": "mdi:surround-sound",
    "supported": "mdi:format-list-bulleted",
}

SCHEMA = {
    cv.GenerateID(): cv.declare_id(LGSoundbar),
    cv.Required(CONF_MAC_ADDRESS): cv.mac_address,
    cv.Optional("power_off"): button.button_schema(SoundbarButton, icon="mdi:power"),
}
for _k, (_c, _icon) in SWITCHES.items():
    SCHEMA[cv.Optional(_k)] = switch.switch_schema(
        SoundbarSwitch, icon=_icon, default_restore_mode="DISABLED"
    )
for _k, (_c, _icon, _lo, _hi, _step, _unit) in NUMBERS.items():
    SCHEMA[cv.Optional(_k)] = number.number_schema(
        SoundbarNumber, icon=_icon, unit_of_measurement=_unit or cv.UNDEFINED
    )
for _k, _icon in BINARIES.items():
    SCHEMA[cv.Optional(_k)] = binary_sensor.binary_sensor_schema(
        icon=_icon,
        device_class="connectivity",
        entity_category=ENTITY_CATEGORY_DIAGNOSTIC,
    )
for _k, (_c, _icon, _opts) in SELECTS.items():
    SCHEMA[cv.Optional(_k)] = select.select_schema(SoundbarSelect, icon=_icon)
for _k, _icon in TEXTS.items():
    SCHEMA[cv.Optional(_k)] = text_sensor.text_sensor_schema(
        icon=_icon,
        entity_category=(
            cv.UNDEFINED if _k == "audio_format" else ENTITY_CATEGORY_DIAGNOSTIC
        ),
    )

CONFIG_SCHEMA = cv.All(
    cv.Schema(SCHEMA).extend(cv.COMPONENT_SCHEMA),
    only_on_variant(supported=[VARIANT_ESP32]),
)


async def to_code(config):
    var = cg.new_Pvariable(config[CONF_ID])
    await cg.register_component(var, config)
    cg.add(var.set_address(*config[CONF_MAC_ADDRESS].parts))

    for key, (control, _) in SWITCHES.items():
        if key in config:
            ent = await switch.new_switch(config[key], var, control)
            cg.add(getattr(var, f"set_{key}_switch")(ent))
    for key in BINARIES:
        if key in config:
            ent = await binary_sensor.new_binary_sensor(config[key])
            cg.add(getattr(var, f"set_{key}_binary_sensor")(ent))
    for key, (control, _, low, high, step, _) in NUMBERS.items():
        if key in config:
            ent = await number.new_number(
                config[key], var, control, min_value=low, max_value=high, step=step
            )
            cg.add(getattr(var, f"set_{key}_number")(ent))
    for key, (control, _, options) in SELECTS.items():
        if key in config:
            ent = await select.new_select(config[key], var, control, options=options)
            cg.add(getattr(var, f"set_{key}_select")(ent))
    for key in TEXTS:
        if key in config:
            ent = await text_sensor.new_text_sensor(config[key])
            cg.add(getattr(var, f"set_{key}_text")(ent))
    if "power_off" in config:
        await button.new_button(config["power_off"], var)

    request_bluetooth()
    request_software_coexistence()
    for name, value in {
        "CONFIG_BT_BLUEDROID_ENABLED": True,
        "CONFIG_BT_CLASSIC_ENABLED": True,
        "CONFIG_BT_SPP_ENABLED": True,
        "CONFIG_BT_BLE_ENABLED": False,
        "CONFIG_BTDM_CTRL_MODE_BLE_ONLY": False,
        "CONFIG_BTDM_CTRL_MODE_BTDM": False,
        "CONFIG_BTDM_CTRL_MODE_BR_EDR_ONLY": True,
        "CONFIG_BTDM_CTRL_BR_EDR_MAX_ACL_CONN": 2,
    }.items():
        add_idf_sdkconfig_option(name, value)
