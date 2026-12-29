# AI Gauntlet

A fully 3D-printable, fabric-free gauntlet:
- a streamlined forearm pod that houses the power bank,
- an armour plate over the back of the hand with a round 1.75" AMOLED set in it like a jewel,
- a smooth slide-on ring for each of the four fingers (no thumb piece), each joined to a swivel yoke on the hand plate by a short link that is hinged at both ends, so the fingers splay sideways and curl at the knuckle.
- three deep, tool-free snap clasps (wrist end, middle, elbow end) to close the forearm.

It runs a voice + keyboard AI assistant:

- **Hold the on-screen gem (or the physical push-to-talk button) and talk.** ElevenLabs speech-to-text turns it into text, Claude answers, and ElevenLabs reads the answer aloud. The reply is also shown on screen.
- **PC mode:** plug the gauntlet's **PC dongle** (an ESP32-S3 USB stick that docks in the forearm pod) into any computer. It shows up as a normal USB keyboard and mouse, with no drivers. The gauntlet then controls that computer:
  - the round screen becomes a **trackpad** (drag to move, tap to click, hold to right-click);
  - **AIR** turns on the **air mouse**: turn your hand left/right and tilt it up/down to move the pointer, using the board's built-in motion sensor;
  - holding the gem **dictates**, typing whatever you say into the computer;
  - a button types Claude's last answer.
- **Bluetooth** works as a second path: pair the gauntlet to a computer as "AI Gauntlet" and it does the same over BLE.
- **Wi-Fi** reaches the Claude and ElevenLabs APIs; **Bluetooth LE** provides the HID link to your PC.

![Gauntlet](cad/renders/gauntlet_iso_20261128T210531Z.png)

![Dongle dock, lid hidden](cad/renders/dongle_dock_open_20261128T210547Z.png)

![Exploded](cad/renders/gauntlet_exploded_20261128T210555Z.png)

A top view with the fingers splayed is in `cad/renders/`.

---

## Interactive 3D view

Open `cad/gauntlet_assembly.step` in CAD Viewer; the `cad/.gauntlet_assembly.step.js` module next to it adds live controls in the viewer's file panel:

| Control | What it moves |
|---|---|
| Finger curl (0–80°) | Curls each finger at its two hinges (yoke end and ring end) |
| Finger spread (0–2) | Swings the fingers sideways on their swivel yokes (1 = as modelled) |
| Wrist bend (±40°) | Bends the hand at the two-pivot wrist link |
| Open forearm (0–70°) | Swings the top shell open on its hinge, carrying the pod and hand |
| Grip demo (animation) | Loops open hand → fist → open, with the wrist rocking |

Every motion uses the real hinge axes computed from the CAD source. If you change measurements, run `python make_viewer_controls.py` in `cad/` after regenerating the STEP.

## 1. Parts list

| Qty | Part | Notes |
|---|---|---|
| 1 | Waveshare **ESP32-S3-Touch-AMOLED-1.75-B** (the version **with the black case**, SKU 31262) | Cased: 51.0 mm dia × 12.1 mm deep (Waveshare outline drawing). PWR / microSD / BOOT on one side of the rim, USB-C on the other. Has mics, codec, speaker header, IMU and PMU on board. |
| 1 | **INIU Pocket Rocket P50** 10 000 mAh 45 W power bank | 83 × 52 × 26 mm. Slides into the forearm pod from the elbow end. |
| 1 | **ESP32-S3 USB-A stick** for the PC dongle: [M5Stack AtomS3U](https://docs.m5stack.com/en/core/AtomS3U) (53 × 20 × 10.3 mm) or [LilyGO T-Dongle-S3](https://wiki.lilygo.cc/products/t-dongle-series/t-dongle-s3/) (58.6 × 17.9 × 8.7 mm) | Docks under the snap-on lid in the pod's nose. Plug it into the computer you want to control. |
| 1 | Thin USB-C ↔ USB-C cable, ~40 cm (right-angle end at the board is ideal) | Power bank → display board. It runs in the channel beside the dongle and out of the pod's nose. |
| 1 | 20 mm round 8 Ω 1–2 W speaker with a **MX1.25 2-pin** plug | Plugs into the board's speaker connector. Sits in the ring on the backplate. |
| 1 | 3 mm steel rod (or M3 threaded rod), 190 mm | Forearm hinge pin. Glue or cap the ends. |
| 4 | M3 × 16 screws + M3 nyloc nuts | Wrist link pivots. |
| 4 | M2 × 6 self-tapping screws | Jewel backplate. |
| 2 | M3 × 10 screws | Pod tail cap (self-tap into the pod). |
| ~20 cm | 1.75 mm filament | Pins for the 8 finger hinges (yoke end and ring end) and 4 splay pivots. Melt or flatten the ends to retain them. |
| 1 | 7 mm panel-mount momentary push button (normally open) | Physical push-to-talk → GPIO16. |
| 1 | 3 mm LED + 330 Ω resistor (optional) | Status light → GPIO17. |
| — | Dupont jumper wires (female) | Button/LED to the board's 8-pin header. |
| — | PETG or ASA (armour) — PETG is best for the finger clips and forearm clasps | Optional: adhesive EVA foam strips inside the shells for comfort (still fabric-free). |

## 2. Printed parts (`cad/parts/`)

Each part has a `.step`, a `.stl` and a `.3mf`. All dimensions are parametric in `cad/gauntlet_lib.py`. The cased display's size and its button / SD / USB-C positions are the `BOARD_*` and `CASE_*` parameters near the top.

| Part | Material | Orientation / supports |
|---|---|---|
| `bracer_top` | PETG/ASA | Stand it on the **flat elbow end**. 8 mm brim; tree supports under the pod. |
| `pod_tail_cap` | PETG/ASA | Flat rear face down. |
| `bay_cap` | PETG/ASA | Top surface up, supports under the hollow. The side ridges snap into grooves in the dock. |
| `bracer_bottom` | PETG/ASA | Stand on the elbow end, 8 mm brim. Hinge knuckles print as clean vertical cylinders. |

**Clasps:** three snap clasps (`CLASP_STATIONS`): one near the wrist, one in the middle, one near the elbow. Each tongue is 18 mm wide and reaches 22 mm below the seam, and its barb hooks 2.4 mm into a pocket in a raised keeper. Use PETG (not PLA) for `bracer_top` so the tongues flex instead of cracking. If a clasp is too stiff to close, raise `CLASP_RAMP` (a gentler lead-in) or lower `CLASP_T`; if it lets go too easily, raise `CLASP_BARB` (hook depth).

| `hand_shell` | PETG/ASA | Jewel facing up, organic/tree supports under the curved plate. 0.12–0.16 mm layers give the bezel facets a clean finish. |
| `pod_backplate` | PETG | Fingers up, supports under the curve. |
| `wrist_link` | PETG | Upside down, raised crossbar on the bed (as on the print plates). The arch is self-supporting; add small supports under the hand-end lugs if they sag. |
| `<index/middle/ring/pinky>_yoke` (4 parts) | PETG | Flat side down, no supports. |
| `<index/middle/ring/pinky>_ring` (4 parts) | PETG | Stand the ring on its front face with the two hinge ears pointing up; no supports. |
| `<index/middle/ring/pinky>_link` (4 parts) | PETG | Lay it on its flat side so the pin holes are vertical; no supports. |

Suggested settings: 4 walls, 25 % gyroid, 0.2 mm layers (0.12–0.16 for the hand shell).

### Variant: ESP-Mosaico hand top
For Espressif's square, cased **ESP-Mosaico** (ESP32-S31, about 1.8" square) instead of the round Waveshare display. Print these two parts in place of `hand_shell` and `pod_backplate`; everything else is unchanged. Parameters are in `cad/mosaico_lib.py`, and the full assembly is `cad/gauntlet_assembly_mosaico.step`.

| Part | Plate | Orientation / supports |
|---|---|---|
| `hand_shell_mosaico` | `plate6_dark_mosaico_hand_shell` | Screen opening up, tree supports under the curved plate and the side openings. |
| `pod_backplate_mosaico` | `plate7_gold_mosaico_backplate` | Solid square on the bed; small supports under the rim. |

- With your fingers pointing away from you, **USB-C, POWER and BOOT face right**, the **AI button and speaker face left**, and the two GPIO headers face the fingers (H1) and the wrist (H2). Both GPIO sides are open.
- **Camera module:** it only works in H2, and at the wrist it hits the wrist link. To use it, fit the device turned 180°: the camera then sits over the fingers and USB-C faces left. The frame is symmetric, so no reprint is needed. Jumper leads fit on both sides either way.
- The device rests on one solid square, held by 4 × M2 × 6 screws. The pockets in the square clear the device's own screw heads. If it rattles, raise `SQUARE_EXTRA_H`; if the backplate won't close, lower it.
- The AI button and built-in speaker replace the separate push-to-talk button, LED and 20 mm speaker, so this top has no holes for them.
- **Firmware:** `gauntlet_main` targets the Waveshare board and will not run on the Mosaico without a port.

### Fit it to your arm
Edit the top of `cad/gauntlet_lib.py`:

```python
WRIST_WIDTH_IN = 2.5     # inches, side to side across the wrist where the bracer ends
FOREARM_WIDTH_IN = 3.7   # inches, across the widest part of the forearm (elbow end)
HAND_R = 85.0          # curvature across the back of your hand
BRACER_LENGTH = 185.0
COMFORT_CLEARANCE = 4.5  # gap all round; +1 mm = +6.3 mm (1/4") of inside circumference
```

`WRIST_CIRC_IN` / `FOREARM_CIRC_IN` (tape measurements) override the widths. If the fit is only a little tight or loose, change `COMFORT_CLEARANCE`.

Then regenerate (from the `cad/` folder, using a Python env that has build123d and the CAD skill's `cadpy`):

```bash
python <cad-skill>/scripts/step parts/bracer_top.py --stl bracer_top.stl --3mf bracer_top.3mf
# ...repeat for each part, then:
python <cad-skill>/scripts/step gauntlet_assembly.py
```

### Hand measurements (already entered)
The hand is sized from your measurements, in inches, at the top of the hand section of `gauntlet_lib.py`:

```python
HAND_LENGTH_IN = 4.2   # wrist crease -> base of middle/ring fingers
HAND_WIDTH_IN = 3.2    # across the knuckles
DIGITS_IN = {          # (tip, middle, bottom)
    "pinky": (1.0, 0.7, 0.8), "ring": (1.1, 0.9, 0.9), "middle": (1.0, 0.9, 1.0),
    "index": (1.1, 0.8, 0.9), "thumb": (1.2, 0.9),
}
```

From these the model places each yoke's hinge over your knuckle (about 20 mm behind the finger crease, set by `MCP_BACK`) and each ring on the base of the finger, just past the palm crease.

Ring size comes from the base value in `FINGER_R` (finger radius, mm) plus `RING_CLEAR` (1.4 mm slip clearance). That gives inner diameters of about 21.4 / 22.0 / 21.0 / 19.0 mm for the index, middle, ring and pinky fingers. The ring has to pass over your middle knuckle, so print `middle_ring` first. If it won't go on, raise `RING_CLEAR`; if it spins loose, lower it. `RING_PAST_CREASE` slides the ring along the finger.

Print the cheap `wrist_link` and one finger yoke first and test-fit the `hand_shell` before committing to the big bracer prints.

## 3. Assembly

1. **Forearm.** Lay `bracer_top` onto `bracer_bottom` so their knuckles alternate. Slide the 3 mm rod through the hinge on the thumb side and glue or cap the ends. To close it, swing the top shell down: the three snap tongues on the pinky side click into their catches. To open it, pull each tongue's bottom tab outward.
2. **Power bank.** Remove the `pod_tail_cap` and slide the P50 into the pod from the elbow end, **ports first** (toward the wrist). Screw the cap back on with 2 × M3 × 10. The side window gives access to the bank's button; it starts 1.5 mm behind the point where the pod slopes in (`WINDOW_EDGE_GAP`).
3. **Dongle dock.** Lay the USB-C cable from the bank's port along the pinky-side channel of the dock and across the floor trench (under the dongle) and out through the upright 7 × 16 mm slot in the middle of the nose (`CABLE_EXIT`), then **under** the wrist link's raised crossbar to the hand. Drop the PC dongle into the dock beside it, then snap the `bay_cap` on. To remove the cap, lever it up at the slot in its front end.
4. **Wrist link.** Bolt `wrist_link` between the bracer lugs and the hand-shell lugs with 4 × M3 × 16 and nyloc nuts. Snug them, but leave them free to pivot. The pod is set back from the wrist end (`POD_SETBACK`, 12 mm), so a nut driver can reach the bracer-end nuts.
5. **Jewel.** Drop the cased display face-first into the setting (it's sized for the 51 mm case, 0.4 mm clearance all round) so the glass rests on the bezel lip. Turn it so that the **PWR / microSD / BOOT side faces the fingers** and **USB-C faces the wrist**; the setting has matching openings:
   - two 6 mm button holes at ±34° with the wall thinned to 1.2 mm around them, so a fingertip or nail reaches the PWR and BOOT buttons;
   - a 15 × 3 mm microSD slot between them, in a recess, so the card can be pushed in and out (a fingernail or the tip of a pen helps with the push-push socket);
   - the cable port toward the wrist, tall enough to reach the case's USB-C socket.

   Plug the USB-C cable in, plug the speaker into the case's SPK socket, and seat the speaker in the backplate ring. Screw `pod_backplate` on with 4 × M2 × 6; its four fingers press on the case back.
   - If the display rattles, increase `RETAINER_FINGER_H`. If the backplate won't close, decrease it.
   - With USB-C toward the wrist, the screen's "up" points to the pinky side (the 8-pin header ends up on the thumb side, by the GPIO slot), so set the display rotation in the firmware to suit how you read it.
   - The case's 8-pin header faces the backplate with about 8 mm of clearance, too little for straight Dupont housings. Use right-angle or low-profile leads.
6. **Fingers.** For each finger:
   - **Yoke (splay):** set the `_yoke` on top of its tab on the hand plate's front edge. Pin it vertically: this is the splay pivot that lets the finger swing sideways.
   - **Link (curl):** put one end of the `_link` between the yoke's two knuckles and pin it across. The end whose knuckle sits level with the bar's underside goes to the ring; the end whose knuckle hangs below the bar goes to the yoke.
   - **Ring:** put the link's other end between the ring's two ears and pin it the same way. The ring can then tilt to stay square to the finger as it curls.
   - **Pins:** use a length of 1.75 mm filament for every pin, and melt both ends slightly into a mushroom so it stays in. Slide each finger into its ring.
7. **Push-to-talk / LED.** Mount the 7 mm button in the hole on the thumb side of the jewel setting; the inside of the wall is spot-faced for the nut. Run Dupont leads to the header (see GPIO below). The optional LED can poke out through the small GPIO slot on the rear-thumb side of the setting, or you can use that slot for your own expansion leads.

There's no palm strap. The hand plate is held in place by the wrist link and the four finger rings.

## 4. Wiring

```
INIU P50 USB-C ──(40 cm C-C cable)──► AMOLED board USB-C          (power only)
PC dongle (ESP32-S3 stick) ── docked in the pod, or plugged into the computer you control
        ▲ ESP-NOW radio, encrypted ▲  (no wires between the gauntlet and the dongle)
AMOLED board speaker MX1.25 ◄── 20 mm speaker
AMOLED header pin 8 (GPIO16) ── push button ── header pin 2 (GND)
AMOLED header pin 6 (GPIO17) ── 330 Ω ── LED ── GND   (optional)
```

### GPIO: the board's 8-pin expansion header (H2, 2.54 mm)

| Pin | Signal | Used for in the gauntlet |
|---|---|---|
| 1 | VBUS (5 V) | Not used. You could power 5 V accessories from it. |
| 2 | GND | Button / LED ground |
| 3 | 3V3 | Spare 3.3 V for sensors |
| 4 | GPIO44 – UART0 RX | Debug console (USB-UART adapter TX) |
| 5 | GPIO43 – UART0 TX | Debug console (USB-UART adapter RX) |
| 6 | **GPIO17** | **Status LED** (on = listening, fast blink = thinking, slow blink = speaking) |
| 7 | **GPIO18** | **Spare** – `gpio_ext_aux_read()` / `gpio_ext_aux_output()` in firmware |
| 8 | **GPIO16** | **Push-to-talk button** (active low, internal pull-up, debounced) |

The GPIOs are **3.3 V only**; never feed 5 V into pins 4–8. The pin numbers come from Waveshare's hardware reference. Check them against the silkscreen on your board before wiring. The other ESP32-S3 pins are all used by the display, touch, audio, SD card and PMU, so these three (16/17/18) are the only free general-purpose GPIOs.

The only cable is power: one USB-C cable from the bank to the hand. The dongle talks to the gauntlet by radio. There is no soldering apart from the optional button/LED leads (Dupont jumpers).

Things to check:
- **Power-bank auto-off:** The board draws roughly 150–300 mA with Wi-Fi and the screen on, which is normally above the P50's shut-off threshold. If the bank turns itself off during idle periods, use its low-current mode if it has one. Or add a small 3.7 V LiPo to the board's battery connector as a buffer; the on-board AXP2101 handles charging.

## 5. Firmware

There are two programs: `firmware/gauntlet_main` (ESP-IDF ≥ 5.5) runs on the gauntlet, and `firmware/pc_dongle` (Arduino) runs on the USB stick.

### Gauntlet (`firmware/gauntlet_main`)

| File | What it does |
|---|---|
| `main.c` | State machine: talk to Claude, PC mode (trackpad / dictation / type reply) |
| `ui.c` | LVGL 9 round UI. The status ring and TALK gem change colour per state: sapphire = idle, ruby = listening, amethyst = transcribing, topaz = thinking, emerald = speaking |
| `audio.c` | Dual-mic capture and speaker playback through the Waveshare BSP codecs |
| `elevenlabs.c` | Speech-to-text (`scribe_v2`) and streaming TTS as raw `pcm_16000`, so no MP3 decoder is needed |
| `claude.c` | Claude Messages API over HTTPS. Uses `claude-opus-5-5` at effort `low` so spoken replies come back quickly, with server-side refusal fallback enabled. Full conversation history is kept and replayed unchanged, and it auto-resets after 12 turns. |
| `pc_link.c` | Encrypted ESP-NOW link to the PC dongle, plus fan-out to Bluetooth |
| `usb_input.c` | *Optional* USB keyboard/mouse receiver on the gauntlet (off by default; `GAUNTLET_ENABLE_USB_HOST` in `app.h`) |
| `gpio_ext.c` | Push-to-talk button (GPIO16), status LED (GPIO17), spare GPIO18 |
| `imu_mouse.c` | Air mouse: QMI8658 IMU driver on the BSP's I2C bus, with gyro bias calibration, deadzone and pointer acceleration |
| `ble_hid.c` | BLE HID keyboard + mouse ("AI Gauntlet"), the second path for PC mode |

### Setup
```bash
cd firmware/gauntlet_main
cp main/secrets.example.h main/secrets.h      # Wi-Fi, Anthropic + ElevenLabs keys, voice ID, LINK_SECRET
idf.py set-target esp32s3
idf.py build
```

### Flashing
1. Unplug the power cable from the board and connect the board to your PC with a USB-C data cable.
2. Hold **BOOT**, plug it in (or tap reset), and release.
3. Run `idf.py -p COMx flash`.

Logs go to UART0, on header pins 4/5 (GPIO44 RX / GPIO43 TX). Use a 3.3 V USB-UART adapter if you want to watch them.

### Controls
| Input | Action |
|---|---|
| Hold the gem (touch) **or** the push-to-talk button | Ask Claude: record, then release to send. In PC mode it dictates into the computer instead. |
| Long-press the "AI GAUNTLET" title | New conversation |
| **USB** button (left) | Toggle PC mode |
| In PC mode: drag on the screen | Move the mouse pointer |
| In PC mode: tap / hold on the screen | Left click / right click |
| In PC mode: **keyboard** button (right) | Type Claude's last reply into the computer |
| In PC mode: **AIR** button (left, upper) | Air mouse on/off: turn the hand = pointer X, tilt = pointer Y |
| In PC mode: long-press **AIR** | Recalibrate the air mouse (rest your hand still for about 1 s) |

The status row shows a USB symbol while the dongle is linked and a Bluetooth symbol while a computer is paired over BLE. To pair over Bluetooth, look for **"AI Gauntlet"** in the computer's Bluetooth settings.

### Air mouse tuning
The air mouse pauses automatically when you turn your palm up, so you can move your arm freely, and while no dongle or Bluetooth computer is connected. Tune it at the top of `main/imu_mouse.c`:
- `AIR_GAIN` sets the pointer speed.
- `AIR_ACCEL` sets how much faster quick flicks go.
- `AIR_DEADZONE_DPS` ignores small tremor.
- If an axis moves the wrong way or feels swapped, change `AIR_X_AXIS` / `AIR_Y_AXIS` (0/1/2) and flip `AIR_X_SIGN` / `AIR_Y_SIGN`. The right values depend on how the board is rotated in the jewel setting.

### PC dongle (`firmware/pc_dongle`, Arduino)
1. Install the **esp32** board package (3.x) in the Arduino IDE.
2. Copy `pc_dongle/config.example.h` to `config.h` and set `LINK_SECRET` to the **same** value as in the gauntlet's `secrets.h`.
3. In the Tools menu, pick your stick's board (or "ESP32S3 Dev Module") and set **USB Mode: USB-OTG (TinyUSB)** and **USB CDC On Boot: Disabled**.
4. Hold the stick's button while plugging it in, then upload.

How it pairs:
- Plug the dongle into a computer. It searches the Wi-Fi channels for the gauntlet, and the gauntlet answers only if the dongle proves it knows `LINK_SECRET`.
- From then on, all keyboard and mouse traffic is encrypted.
- If the link drops (the gauntlet goes out of range or changes channel), the dongle releases all keys and searches again.
- The gauntlet stays on its Wi-Fi router's channel, so the dongle follows it there; nothing needs configuring.

## 6. Status / caveats

- **CAD:** Generated and checked. All 19 printed parts are single valid solids, and there are no unintended collisions in the assembly. The fingers are shown straight and splayed (`FINGER_SPLAY_DEG`). The clasp snap force and the ring fit haven't been tested, so print a test piece of each first. The only contact is the backplate fingers reaching past the display board's rear components to its PCB, which is by design. Purchased-part sizes come from retail/datasheet figures, so measure your own board and bank and adjust before printing.
- **Firmware:** The gauntlet code is written against the Waveshare BSP (`waveshare/esp32_s3_touch_amoled_1_75` v3.0.1; its display, audio and I2C calls were checked against the downloaded package headers), ESP-NOW, and ESP-IDF's `esp_hidd` + NimBLE APIs. The dongle sketch's USB HID and ESP-NOW calls were checked against the installed ESP32 Arduino core 3.3.0 headers. Neither program has been **compiled or run on hardware yet**, so expect a short round of compile fixes on first build.
- **Why not a Logitech receiver?** Logitech Unifying/Bolt receivers run closed, encrypted firmware on a radio the ESP32 doesn't have, so they can't be paired to the gauntlet. The ESP32-S3 stick is the programmable equivalent.
- **Secrets:** API keys are compiled into the firmware. Keep `secrets.h` private (it's git-ignored), and treat the gauntlet like any device holding a key.
- **Camera:** Removed for now. The display board has no free camera interface, so a camera would need a separate board (for example, an XIAO ESP32S3 Sense over UART on header pins 6/7). `claude_ask()` already accepts a JPEG for when you add it back.
