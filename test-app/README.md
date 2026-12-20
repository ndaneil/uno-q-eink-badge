# UNO Q e-ink board – hardware self-test (App Lab app)

Tests the shield described in `uno-q-eink.kicad_sch` / `.kicad_pcb`.

## Pin map (from the PCB netlist)

| Part | Signal | UNO Q pin |
|---|---|---|
| SW6 / SW5 / SW4 / SW3 / SW2 | button to GND | D2 / D3 / D4 / D5 / D7 |
| WS2812B D1→D12 | DIN of D1 | D6 (PB1) |
| E-ink U1 | RES / D/C / CS | D8 / D9 / D10 |
| E-ink U1 | SCL / SDA | D13 / D11 (SPI2) |
| E-ink U1 | BUSY | **not connected** |

## What it does

1. **LEDs**: a red, green and blue dot runs along D1…D12, then the whole chain goes red, green, blue and white.
2. **E-ink**: draws a test screen with a border on the outermost pixels, text, a checkerboard, stripes and a solid block. If all of it is sharp, the panel and SPI wiring work.
3. **Buttons**: each press lights the LEDs in that button's colour (SW6 red, SW5 green, SW4 blue, SW3 yellow, SW2 magenta). The first press of each button redraws the screen with that box filled and marked "OK". You get "ALL BUTTONS OK" once all five are pressed.

The Python side logs every step and button event to the App Lab console. It also starts the self-test again once it connects, so the log shows the LED test.

## Implementation notes

- No libraries needed. The WS2812 driver (`ws2812.h`) bit-bangs PB1 with DWT cycle-counter timing, because no NeoPixel library is known to support the UNO Q Zephyr core. The e-ink driver (`epd42.h`) is a minimal SSD1683 driver.
- BUSY is not routed, so the driver waits a fixed 4.5 s after each full refresh and then puts the panel to sleep.
