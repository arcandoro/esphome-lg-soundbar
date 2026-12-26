[Español](README.es.md)

# LG soundbar over Bluetooth for ESPHome

ESPHome component to control an LG soundbar from Home Assistant with an ESP32, over classic Bluetooth (SPP). Made for soundbars without Wi-Fi.

## Compatibility

- **Soundbar:** only tested with the **LG S77TY**. Other LG soundbars using the same protocol might work, but this has not been verified.
- **Board:** an **original ESP32** is required. The S2, S3, C3 and C6 do not have classic Bluetooth.
- **Framework:** `esp-idf`. Tested with ESPHome 2026.12.2.
- It cannot be used together with `esp32_ble` (Bluetooth proxy, BLE trackers) on the same board.

## What it controls

- Volume, mute, input and sound mode
- Night mode, surround, Neural:X, DRC and auto volume
- Subwoofer, center, rear and overhead levels
- Bass, middle and treble
- Dialog control, AV sync and auto power
- Power off, connection status and audio format

Firmware updates and factory reset are intentionally not included.

## Installation

```yaml
external_components:
  - source: github://arcandoro/esphome-lg-soundbar@main
    components: [lg_soundbar_bt]

lg_soundbar_bt:
  mac_address: "AA:BB:CC:DD:EE:FF"
  connection:
    name: "Connection"
  volume:
    name: "Volume"
```

See [`example.yaml`](example.yaml) for all the options. You can find the soundbar's Bluetooth MAC address with, for example, a Bluetooth scanner app on your phone.

## Good to know

- The soundbar accepts only **one control connection at a time**. While the ESP32 is connected, the LG app cannot connect, and vice versa.
- On the S77TY, **connecting over Bluetooth turns the soundbar on**.
- When connecting, the soundbar may jump to the Bluetooth input. The component tries to switch it back to the previous one.
- The connection is not automatic: turn on the `connection` switch, by hand or from an automation.
- Status texts, log messages and one input name (`TV (ARC/Óptica)`) are in Spanish.

## Credits

The protocol was documented by [jeverley/lg-soundbar-bluetooth](https://github.com/jeverley/lg-soundbar-bluetooth) (Apache 2.0). This component would not exist without that work.

Unofficial project, not affiliated with LG.

## License

[Apache 2.0](LICENSE)
