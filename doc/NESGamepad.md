# NES controllers on the Tang Nano 20K

Original NES controllers work with 5 V, and the FPGA with 3.3 V. So they are connected through level shifters. This wiring is in use with
two original NES controllers.

## What you need

- One or two NES controllers, and sockets for them
- A 4 channel bi-directional logic level shifter (3.3 V to 5 V) for each controller
- Wires

## Wiring

<img src="images/NESGamepad_wiring_levelShifter.png" width=600>

| Signal | Wire color in the picture | Joystick 1 pin | Joystick 2 pin |
|--------|---------------------------|----------------|----------------|
| Clock  | Purple                    | 27             | 26             |
| Latch  | Blue                      | 28             | 29             |
| Data   | Green                     | 25             | 30             |

The controllers and the HV side of the level shifters get 5 V (red), the LV side gets 3.3 V (orange). Ground (black) is connected everywhere.

SNES controllers use the same three signals and pins. The FPGA design detects which kind is connected.
