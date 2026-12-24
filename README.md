# Laser Goal Counter

Table football scoreboard that counts a goal whenever the ball breaks a laser beam.

**Board:** ESP32 Dev Module

## Photos

![Laser Goal Counter photo](images/photo.png)

## Circuit diagram

![Laser Goal Counter circuit diagram](images/circuit.png)

## How it works

- A laser and an LDR module sit across each goal.
- Three game modes: two players, most goals in a set time, and one goal before time runs out.
- One button runs the menu: short press for next, long press to select.
- The score and time show on an OLED and in the Serial Monitor.

## Wiring

| Part | Part pin | GPIO |
|---|---|---|
| LDR module, goal 1 | DO | 34 |
| LDR module, goal 2 | DO | 35 |
| Button to GND | Signal | 4 |
| Buzzer (optional) | + | 25 |
| OLED 128x64 | SDA | 21 |
| OLED 128x64 | SCL | 22 |

Also connect power and ground for every part.

## Libraries

Use the esp32 board package by Espressif, version 3.x.

Install these from the Arduino Library Manager:

- U8g2

## Setup

1. Open [`laser-goal-counter.ino`](laser-goal-counter.ino) in the Arduino IDE and choose the board.
2. Upload the sketch and open the Serial Monitor to check that it starts.

## Notes

- Power the LDR modules from 3V3, not 5V.
