#!/usr/bin/env python3
"""
Phone remote for the car. Serves index.html and forwards the phone's controls
to receiver.c as the same UDP packets the wheel laptop sends (port 8000), so
receiver.c needs no changes. Python standard library only.

If the phone goes quiet (page closed, phone locked, Wi-Fi gone) we stop
sending, and receiver.c's wheel-link timeout puts the car in the error state.

Run on the Pi:  python3 phone.py   then open http://<pi>:8080 on the phone.
Don't run the wheel laptop at the same time: both would steer.
"""

import json
import socket
import struct
import threading
import time
from http.server import BaseHTTPRequestHandler, ThreadingHTTPServer
from pathlib import Path

HTTP_PORT = 8080
RECEIVER = ("127.0.0.1", 8000)  # receiver.c R_PORT
SEND_MS = 20                    # how often we send to receiver.c
PHONE_TIMEOUT_MS = 300          # stop sending if the phone is quiet this long

SCALE = 328                     # receiver.c SCALE: axis value / 328 = -100..100
BTN_REVERSE, BTN_RIGHT, BTN_LEFT = 0, 4, 5  # wheel buttons (button_map.txt)

# 4-byte packet counter, then DIJOYSTATE2 (state.h): 6 axes, 2 sliders,
# 4 POVs, 128 buttons, 24 more ints we leave at 0
PACKET = struct.Struct("<I 6i 2i 4I 128s 24i")

PAGE = Path(__file__).parent / "index.html"  # read on every request, so edits need no restart

lock = threading.Lock()
controls = {"steer": 0, "speed": 0, "drive": "stop", "left": False, "right": False}
last_heard = 0.0                # time.monotonic() of the phone's last update


def clamp(value, low, high):
    return max(low, min(high, int(value)))


def to_packet(counter, c):
    """The phone's controls as a wheel packet for receiver.c"""
    buttons = bytearray(128)
    buttons[BTN_REVERSE] = c["drive"] == "reverse"
    buttons[BTN_LEFT] = c["left"]
    buttons[BTN_RIGHT] = c["right"]

    steer = c["steer"] * SCALE
    throttle = c["speed"] * SCALE if c["drive"] != "stop" else 0
    brake = 0

    return PACKET.pack(counter,
                       steer, throttle, 0, 0, 0, brake,
                       0, 0,
                       0, 0, 0, 0,
                       bytes(buttons),
                       *[0] * 24)


def sender():
    sock = socket.socket(socket.AF_INET, socket.SOCK_DGRAM)
    counter = 0
    while True:
        with lock:
            fresh = time.monotonic() - last_heard < PHONE_TIMEOUT_MS / 1000
            c = dict(controls)
        if fresh:
            sock.sendto(to_packet(counter, c), RECEIVER)
            counter += 1
        time.sleep(SEND_MS / 1000)


class Handler(BaseHTTPRequestHandler):
    def do_GET(self):
        self.send_response(200)
        self.send_header("Content-Type", "text/html; charset=utf-8")
        self.send_header("Cache-Control", "no-store")
        self.end_headers()
        self.wfile.write(PAGE.read_bytes())

    def do_POST(self):
        global last_heard
        try:
            body = json.loads(self.rfile.read(int(self.headers["Content-Length"])))
            new = {
                "steer": clamp(body["steer"], -100, 100),
                "speed": clamp(body["speed"], 0, 100),
                "drive": body["drive"] if body["drive"] in ("forward", "reverse") else "stop",
                "left": bool(body["left"]),
                "right": bool(body["right"]),
            }
        except (KeyError, TypeError, ValueError):
            self.send_response(400)
            self.end_headers()
            return

        with lock:
            controls.update(new)
            last_heard = time.monotonic()
        self.send_response(204)
        self.end_headers()

    def log_message(self, *args):
        pass  # one request every 50 ms: too much to print


if __name__ == "__main__":
    threading.Thread(target=sender, daemon=True).start()
    print(f"Phone remote on http://0.0.0.0:{HTTP_PORT}, sending to {RECEIVER}")
    ThreadingHTTPServer(("0.0.0.0", HTTP_PORT), Handler).serve_forever()
