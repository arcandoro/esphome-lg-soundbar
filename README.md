# Barra de sonido LG por Bluetooth para ESPHome

Componente de ESPHome para controlar una barra de sonido LG desde Home Assistant con un ESP32, por Bluetooth clásico. Pensado para barras sin wifi.

*ESPHome component to control LG soundbars from Home Assistant over classic Bluetooth (SPP), using an original ESP32. Only tested with the LG S77TY.*

## Compatibilidad

- **Barra:** solo está probado con la **LG S77TY**. Otras barras LG que usen el mismo protocolo podrían funcionar, pero no está comprobado.
- **Placa:** hace falta un **ESP32 original**. Los S2, S3, C3 y C6 no tienen Bluetooth clásico.
- **Framework:** `esp-idf`. Probado con ESPHome 2026.12.2.
- No se puede usar a la vez que `esp32_ble` (proxy Bluetooth, rastreadores BLE) en la misma placa.

## Qué controla

- Volumen, silencio, entrada y modo de sonido
- Modo noche, envolvente, Neural:X, DRC y volumen automático
- Niveles de subwoofer, central, traseros y superiores
- Graves, medios y agudos
- Control de diálogo, sincronía de audio y encendido automático
- Apagado, estado de la conexión y formato de audio

No incluye ni la actualización de firmware ni el restablecimiento de la barra.

## Instalación

```yaml
external_components:
  - source: github://arcandoro/esphome-lg-soundbar@main
    components: [lg_soundbar_bt]

lg_soundbar_bt:
  mac_address: "AA:BB:CC:DD:EE:FF"
  connection:
    name: "Conexión"
  volume:
    name: "Volumen"
```

En [`ejemplo.yaml`](ejemplo.yaml) están todas las opciones. La MAC Bluetooth de la barra se puede ver, por ejemplo, con una app de escaneo Bluetooth en el móvil.

## A tener en cuenta

- La barra solo admite **una conexión de control a la vez**. Si el ESP32 está conectado, la app de LG no podrá conectarse, y al revés.
- En la S77TY, **conectar por Bluetooth enciende la barra**.
- Al conectar, la barra puede saltar a la entrada Bluetooth. El componente intenta devolverla a la que tenía.
- La conexión no es automática: se activa con el interruptor `connection`, a mano o con una automatización.

## Créditos

El protocolo está documentado por [jeverley/lg-soundbar-bluetooth](https://github.com/jeverley/lg-soundbar-bluetooth) (Apache 2.0). Sin ese trabajo este componente no existiría.

Proyecto no oficial, sin relación con LG.

## Licencia

[Apache 2.0](LICENSE)
