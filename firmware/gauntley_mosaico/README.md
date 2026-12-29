# Gauntley (ESP-Mosaico)

Gauntley is a green pixel eye in the style of the Adventure Core from Portal 2 that listens, thinks and talks. Hold the **AI button**, speak, let go.

    voice -> ElevenLabs speech-to-text -> n8n "Gauntley asks his agent" -> ElevenLabs voice

He can also reprogram himself: when asked to, his agent writes a small Lua script that controls the screen,
buttons, header pins, camera, vibration and sound. Scripts run inside a sandbox, so a bad one can't damage the
firmware. The full list of commands he is given is in `main/cloud.c` (`ABOUT`).

## Set up

1. Plug Gauntley in over USB, without holding a button.
2. Double-click `Set up Gauntley.bat` and enter four things:

| What | Where it comes from |
|---|---|
| Wi-Fi name | Your home Wi-Fi, 2.4 GHz |
| Wi-Fi password | The same Wi-Fi |
| ElevenLabs API key | elevenlabs.io > Developers > API Keys, with Text to Speech and Speech to Text allowed |
| Agent address | The public https address of the n8n webhook |

3. Hold the AI button and say hello.

On other systems: `pip install pyserial`, then run `gauntley_setup.py` in `tools`.
The Wi-Fi password and ElevenLabs key are stored only on the device (unencrypted flash).

## Wake word

Say "Gauntley" (or hey / hi / okay / yo Gauntley) and ask in the same breath. It is recognised on the device by ESP-SR
MultiNet7; audio is only sent for transcription after the wake word or the AI button. Phrases are the `wake` setting.

## Keyboard, mouse and IT checks

Over USB-C he is a serial port, keyboard and mouse at once. For Bluetooth, tell him to pair, choose Gauntley on the
computer and type the code on his screen; pairing closes after two minutes. Hold BOOT for 1 second to stop everything.
The `net` commands cover ping, sweep of his own /24, DNS, ports, web, certificates and Wi-Fi survey.

## Conversation

After each answer his agent decides whether to keep listening: a reply that ends in `[listen]` opens the microphone for up to
8 seconds, without his name or the button. `[quiet]` makes him ignore something that was not meant for him.

Tap the screen or press the AI button while he thinks or speaks to stop him; keep the button held to say something else.

## Gestures and rotation

Tell him what a movement should do; he then shows 1 of 5 to 5 of 5 while you repeat it. Ask him to delete one, or all of them. Up to 12 gestures are matched on the
device (`gest.c`, dynamic time warping on the gyro and accelerometer). The picture snaps to the nearest quarter turn. If it
comes up the wrong way, hold him so it looks right and say "this way is up".

## Commands and screenshots from a computer

`computer.run()` types one visible line into a new terminal on whatever he is a keyboard for, and `curl` sends the output back
over HTTPS. Nothing is installed; Windows, macOS and Linux have `curl`. He listens only while waiting for that one answer, on a
one-time address, and the typed line pins his key. The computer must be able to reach his Wi-Fi address. The macOS and Linux
versions are untested.

## How n8n knows it is him

At first start Gauntley makes a P-256 key pair on the device. He signs an ES256 token, good for two minutes, for each
request. The webhook uses JWT Auth with a PEM **public** key (algorithm ES256), so n8n holds no secret. The serial
command `pubkey` prints the public key; `newkey` replaces the pair, for example if he was lost, and then n8n needs the
new public key. The private key sits in unencrypted flash, so treat a lost device as a lost key.

The webhook is reached through Tailscale Funnel. Funnel makes everything on its port public, so give it a port of its own.

## Controls

| Do this | What happens |
|---|---|
| Hold the AI button | Talk to him (up to 30 s) |
| Hold the screen about 1 s | Talk to him while a script owns the AI button |
| Hold BOOT 1 s | Stop the running script |
| Hold AI while powering on | Start without the saved script |

The camera module works in the **left** slot only; while it is on, the left header pins belong to it.
Header pins are 3.3 V logic. Use a driver for motors, relays and LED strips.

## Build

ESP-IDF `release/v6.2`, plus a copy of <https://github.com/esp-mosaico/esp-mosaico-bsp> with `MOSAICO_BSP` pointing at it:

    idf.py --preview build

Flash with `idf.py -p COMx flash`. Send `flash` on the USB serial port first to enter download mode from software,
or hold BOOT while powering on. Other serial commands: `status pubkey newkey ask say lua stop forget camera mic reboot crash`
(`crash` shows where he last crashed; look the addresses up in the build's `.elf`).
