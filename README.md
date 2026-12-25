<div align="center">

# BootJammer

### A pocket 2.4 GHz brute-force jammer on an ESP32-C3 SuperMini

![Platform](https://img.shields.io/badge/platform-ESP32--C3-informational?style=flat-square&color=1f6feb)
![Radio](https://img.shields.io/badge/radio-nRF24L01%2B%20PA%2BLNA-important?style=flat-square&color=8957e5)
![Band](https://img.shields.io/badge/band-2.400--2.525%20GHz-critical?style=flat-square)
![UI](https://img.shields.io/badge/UI-SSD1306%20128x64-success?style=flat-square)
![License](https://img.shields.io/badge/license-MIT-lightgrey?style=flat-square)

Weighted hop tables, constant-carrier and packet-flood engines, and a 100% duty cycle.
Built to be small, loud, and unpleasant to anything on 2.4 GHz.

</div>

---

## Overview

BootJammer is a firmware for the ESP32-C3 SuperMini that drives a single nRF24L01+PA+LNA module as a 2.4 GHz denial-of-service tool against BLE, WiFi and drone links. It runs entirely standalone — no phone, no laptop, no companion app — and is operated with four tactile buttons and a 128x64 OLED.

Rather than sweeping the whole band blindly, it uses **weighted channel tables**: roughly 70-75% of every dwell is concentrated on the channels that actually carry traffic (BLE advertising channels 37/38/39, WiFi channels 1/6/11), with the remainder spent across the surrounding band. Two engines are available — a raw constant carrier for maximum duty on a narrow slice, and a 32-byte packet flood that spreads modulated energy across a whole channel.

---

## Modes

| Mode | Engine | Channel strategy | Dwell |
|---|---|---|---|
| **BT Brute** | Constant carrier | BLE advertising trio only (2402 / 2426 / 2442 MHz) | 180 µs |
| **Wifi Brute** | Packet flood | 75% weighted on WiFi 1 / 6 / 11 centers | 3 packets + 20-60 µs |
| **Drone Brute** | Constant carrier | Full band, uniform random | 100 µs |
| **Splatter** | Constant carrier | Full band, deliberately below PLL settle | 32 µs |

**BT Brute** parks the entire hop table on the three advertising channels. With only three channels the duty per channel is a flat 33%, so burst length is the only remaining variable — 180 µs is longer than a BLE access address at 1 Mbps, which means any advertising packet starting inside a burst is destroyed.

**Splatter** hops faster than the synthesiser can settle. The carrier never fully stabilises, so it smears across a wider slice of spectrum at the cost of peak power density. Use it when you don't know what's out there.

---
a
## Hardware

| Part | Notes |
|---|---|
| ESP32-C3 SuperMini | Any variant with the pins below broken out |
| nRF24L01+ **PA+LNA** module | Non-PA modules work but are dramatically weaker |
| SSD1306 0.96" I2C OLED | 128x64, address `0x3C` |
| 4x tactile buttons | Momentary, to GND |
| 100 µF electrolytic + 100 nF ceramic | Across the radio's VCC/GND, **leads under 10 mm** |
| 2.4 GHz antenna | 5-9 dBi beats the stock 2 dBi whip |

## Wiring

| nRF24L01+ | ESP32-C3 |
|---|---|
| SCK | GPIO 4 |
| MISO | GPIO 5 |
| MOSI | GPIO 6 |
| CE | GPIO 20 |
| CSN | GPIO 21 |
| VCC | 3V3 |
| GND | GND |

| SSD1306 | ESP32-C3 |
|---|---|
| SDA | GPIO 0 |
| SCL | GPIO 1 |
| VCC | 3V3 |
| GND | GND |

| Button | ESP32-C3 |
|---|---|
| UP | GPIO 2 |
| DOWN | GPIO 3 |
| SELECT | GPIO 7 |
| BACK | GPIO 10 |
