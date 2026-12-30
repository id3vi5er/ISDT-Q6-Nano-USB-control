# Wi-Fi bridge

An ESP32-S3 takes the place of the PC on the charger's USB port. It brings the charger into Home Assistant over MQTT, and Q6 Control keeps working over Wi-Fi at the same time.

> [!WARNING]
> **Little tried on hardware.** On one ESP32-S3 with 16 MB flash and one Q6nano, the bridge reads the charger, all entities appear in Home Assistant 2026.12, and the check of Q6 Control works over Wi-Fi. The DC output was switched on and off over MQTT. Starting a battery program from Q6 Control through the bridge was not tried there yet. The logic passes its tests against the charger's real firmware in the emulator, and Q6 Control runs through it there.

## Hardware

An ESP32-S3 board with two USB-C ports, any flash size from 4 MB.

| Port | Goes to |
|---|---|
| UART or COM | Power supply. For flashing, the PC |
| USB | The charger |

The charger must run from its own power supply. On many boards the USB port gives out no 5 V, because it is made for connecting to a PC. The first board tried needed no change. If the settings page keeps saying that no charger is connected, look for a solder jumper marked `USB-OTG` or similar on the back of the board, which puts 5 V on that port. Check the board's schematic first.

The bridge sends with 11 dBm. At full power the first board restarted over and over, because its supply voltage dropped.

## Set up

1. Connect the UART port to the PC and find its COM port. Pass the right one: the upload overwrites whatever ESP32 is there.

   ```powershell
   pio run -d bridge -t upload --upload-port COM25
   ```
2. Join the Wi-Fi network `Q6-Bruecke`, password `q6-einrichten`, and open `http://192.168.4.1/`. Enter your Wi-Fi and the MQTT broker.
3. Close Q6 Control and plug the charger into the USB port. `http://q6-bridge.local/` shows whether it was found.

The LED on the board shows the state:

| LED | Meaning |
|---|---|
| Blue, blinking | Setup network is open |
| Yellow, blinking | No Wi-Fi |
| Red, blinking | No charger |
| Red | The charger reports an error |
| Violet, blinking | No connection to the MQTT broker |
| Green | Ready |
| Orange | Output on or a program running |
| Green, blinking | Program finished |

Hold BOOT for three seconds to get the setup network back, for ten minutes or until you save.

## Home Assistant

The device "Q6 Nano" appears by itself through MQTT discovery. Names are in German.

- **Readings**: output voltage, current, power, input voltage, temperature (Q6nano), cells and their spread, status, program, last message. Charge and energy since the last start are computed by the bridge.
- **DC output**: voltage, current limit and switch. New values reach a running output at once. The bridge does not switch on if it measures 1 V or more at the output, since that is probably a battery.
- **Stop**: turns the output off or stops any program.

Battery programs cannot be started from Home Assistant. That needs a look at the battery and answers to the charger's questions, so use Q6 Control or the keys.

Without the [modified firmware](../q6/extension/README.md) there are only readings.

The bridge reads the cells every 30 seconds while a battery program runs, once after the balance lead was plugged in, and with the button. The query for them (`E4`) also cuts off a tone of the charger, so it stays rare. A charger with stock firmware gives its current only this way, so there it runs every 30 seconds all the time.

If Wi-Fi, the broker or the bridge fails, **the output stays as it is**. Commands sent while the charger is not connected are dropped, and so are commands stored in the broker.

Sometimes the charger stops answering although it is plugged in, until its USB connection starts anew. The bridge then restarts its USB port, which has the same effect as unplugging the cable. A running program goes on meanwhile. The settings page counts these restarts, names the last reason and has a button to do it by hand.

## Q6 Control

Choose **Connection…** and enter `q6-bridge.local` or the IP address. For one run only: `Q6-Control --bridge q6-bridge.local`. Up to three programs can be connected. The bridge gives every command its own number, so a program notices if somebody else replaced its command.

Firmware updates do not go through the bridge. Use USB for `flash-firmware.py`.

**There is no login.** Anyone in your network can open port 3628 or the settings page, and so operate the charger. Do not make them reachable from outside. The bridge passes on only the messages Q6 Control uses, no factory tests, calibration or updates.

## Protocol

TCP port 3628. The bridge first sends a 64-byte notice: a zero byte, then `Q6BRIDGE1 ` and `OK`, `NOCHARGER`, `FULL`, `REFUSED` or `LOST`, filled with zeros. After `OK` the program sends 64-byte USB reports and gets 64-byte reports back, one at a time. All other notices end the connection.

MQTT topics start with `q6bridge/<id>/`: `state` (JSON), `bridge`, `charger` and `control` (online or offline), `set/dc`, `set/dc_v`, `set/dc_a`, `set/stop`, `set/read_cells`.

## Tests

`src/core.*` and `src/ha.*` do not depend on the ESP32. The tests build them as a library and connect them to the emulated charger. They need the firmware files, Arm GNU GCC and Unicorn, like the [patch's own tests](../q6/extension/README.md#tests).

```bash
python q6/extension/build.py && python q6/extension/build.py Q6nano
cmake -S bridge/test -B bridge/test/build && cmake --build bridge/test/build --config Release
python bridge/test/test_core.py
python bridge/test/fake_bridge.py        # then: Q6-Control --bridge 127.0.0.1
```
