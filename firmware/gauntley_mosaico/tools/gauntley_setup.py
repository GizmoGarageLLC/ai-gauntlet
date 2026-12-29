#!/usr/bin/env python3
"""Sets up Gauntley over USB (needs pyserial): Wi-Fi, ElevenLabs key, agent address.
Every answer is saved on the device at once. Secrets are never shown or written to this computer."""
import getpass, sys, time
import serial
from serial.tools import list_ports

ASK = [  # name, title, where to find it, hidden
    ("wifi_ssid", "Wi-Fi name", "Your home Wi-Fi, exactly as your phone shows it. It must be 2.4 GHz.", False),
    ("wifi_pass", "Wi-Fi password", "The password for that Wi-Fi.", True),
    ("el_key", "ElevenLabs API key", "elevenlabs.io > Developers > API Keys > Create key.\n"
     "   Allow Text to Speech and Speech to Text. It starts with sk_", True),
    ("ask_url", "Agent address", "The public address of the n8n webhook. Starts with https://", False),
]


def command(line, wait=4, last=False):
    """Opens the port only for a moment, so nothing else is locked out while you type."""
    problem = "Gauntley not found on USB"
    for _ in range(12):
        ports = [p for p in list_ports.comports() if p.vid == 0x303A]
        if any(p.pid == 0x0020 for p in ports):
            sys.exit("Gauntley is in boot mode. Unplug him, plug him back in without holding a button, and run this again.")
        try:
            with serial.Serial(ports[0].device, 115200, timeout=0.3, write_timeout=3) as port:
                time.sleep(0.2)
                port.reset_input_buffer()
                port.write(line.encode() + b"\n")
                out, end = [], time.time() + wait
                while time.time() < end:
                    out.append(port.readline().decode("utf8", "replace").rstrip())
                    if out[-1].startswith(("OK", "ERR")):
                        return out
                return out
        except IndexError:
            pass
        except serial.SerialException as e:
            problem = str(e)
            if last and "ClearCommError" in problem:  # he restarted, as asked
                return []
        time.sleep(0.7)
    sys.exit(f"Can't talk to Gauntley: {problem}")


def stored():
    names = {a[0] for a in ASK}
    rows = (line.split(None, 1) for line in command("status"))
    return {r[0]: r[1] for r in rows if len(r) == 2 and r[0] in names}


def save(key, value):
    ok = command(f"set {key} {value.encode().hex()}")[-1].startswith("OK")
    print("   saved" if ok else "   FAILED - not saved")


def wait_for_wifi():
    print("Joining the Wi-Fi", end="", flush=True)
    for _ in range(8):
        time.sleep(3)
        print(".", end="", flush=True)
        if any("wifi up" in line for line in command("status")):
            print(" connected.")
            return
    print(" no luck. Check the Wi-Fi name and password, then run this again.")


def main():
    have = stored()
    print(f"GAUNTLEY SETUP - {len(ASK)} things to enter\n"
          "Right-click pastes. Passwords and keys stay invisible while you type or paste.\n"
          "Press Enter to keep one that is already saved.\n")
    for n, (key, title, where, hidden) in enumerate(ASK, 1):
        now = have.get(key, "(not set)")
        print(f"{n}. {title}\n   {where}")
        v = (getpass.getpass if hidden else input)(f"   {title} [{now.strip('()')}]: ").strip()
        if v:
            save(key, v)
        elif now == "(not set)":
            print("   skipped - still needed")
    have = stored()
    missing = [t for k, t, _, _ in ASK if have.get(k) == "(not set)"]
    command("reboot", 1, last=True)
    if "Wi-Fi name" not in missing:
        wait_for_wifi()
    print("\nSTILL MISSING: " + ", ".join(missing) + ". Run this again to add them." if missing
          else "\nAll set. Hold his AI button and say hello.")


if __name__ == "__main__":
    main()
