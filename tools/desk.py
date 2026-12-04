#!/usr/bin/env python3
"""Desktop control for multi-player tests and screenshots (KDE Wayland; DF runs under XWayland).

  desk.py windows                  the dev DF windows: name, pid, content x y w h (desktop pixels)
  desk.py place NAME X Y           move that window's frame to X,Y and raise it (KWin script)
  desk.py shot NAME OUT.png        capture that window's contents (needs it uncovered)
  desk.py run STEP [STEP...]       drive a virtual mouse; steps:
      at NAME X Y        pointer to pixel X,Y inside that window's content
      click [left|right|middle]    down [BUTTON]    up [BUTTON]
      sleep SECONDS      shot NAME OUT.png      sh 'SHELL COMMAND'

NAME is host, client, client2 or steam (the dwarfort running from df-dev, df-client, df-client2,
or the Steam install).
The mouse is a virtual absolute pointer made with /dev/uinput, which KWin treats as a real
one: it moves the desktop's pointer, and DF gets real SDL mouse events (map clicks and drags
work, unlike pushing SDL events or setting DF's mouse fields from Lua). One `run` is one
device: a button held down is released when the run ends.
"""
import ctypes
import fcntl
import os
import struct
import subprocess
import sys
import tempfile
import time

ROOT = os.path.abspath(os.path.join(os.path.dirname(__file__), "..", ".."))
GAMES = {"host": "df-dev", "client": "df-client", "client2": "df-client2",
         "steam": os.path.expanduser("~/.local/share/Steam/steamapps/common/Dwarf Fortress")}

# ---- X11 (XWayland): find DF windows and where their contents are on the desktop ----------

_x = ctypes.cdll.LoadLibrary("libX11.so.6")
_x.XOpenDisplay.restype = ctypes.c_void_p
_x.XOpenDisplay.argtypes = [ctypes.c_char_p]
_x.XDefaultRootWindow.restype = ctypes.c_ulong
_x.XDefaultRootWindow.argtypes = [ctypes.c_void_p]
_x.XTranslateCoordinates.argtypes = [ctypes.c_void_p, ctypes.c_ulong, ctypes.c_ulong, ctypes.c_int,
                                     ctypes.c_int, ctypes.POINTER(ctypes.c_int),
                                     ctypes.POINTER(ctypes.c_int), ctypes.POINTER(ctypes.c_ulong)]
_x.XGetGeometry.argtypes = [ctypes.c_void_p, ctypes.c_ulong, ctypes.POINTER(ctypes.c_ulong)] + \
    [ctypes.POINTER(ctypes.c_int)] * 2 + [ctypes.POINTER(ctypes.c_uint)] * 4
_x.XDisplayWidth.argtypes = _x.XDisplayHeight.argtypes = [ctypes.c_void_p, ctypes.c_int]
_dpy = _x.XOpenDisplay(None)
if not _dpy:
    sys.exit("cannot open the X display (XWayland)")
_root = _x.XDefaultRootWindow(_dpy)


def desktop_size():
    return _x.XDisplayWidth(_dpy, 0), _x.XDisplayHeight(_dpy, 0)


def game_pid(name):
    want = os.path.join(ROOT, GAMES[name])
    out = subprocess.run(["pgrep", "-x", "dwarfort"], capture_output=True, text=True).stdout.split()
    for pid in out:
        try:
            if os.readlink(f"/proc/{pid}/cwd") == want:
                return int(pid)
        except OSError:
            pass
    return None


def game_window(name):
    """(x11 window id, pid) of the game's top-level window."""
    pid = game_pid(name)
    if pid is None:
        sys.exit(f"no dwarfort running in {GAMES[name]}")
    ids = subprocess.run(["xprop", "-root", "_NET_CLIENT_LIST"], capture_output=True, text=True).stdout
    for wid in [w.rstrip(",") for w in ids.split() if w.startswith("0x")]:
        p = subprocess.run(["xprop", "-id", wid, "_NET_WM_PID"], capture_output=True, text=True).stdout
        if p.strip().endswith(f"= {pid}"):
            return int(wid, 16), pid
    sys.exit(f"no window for {name} (pid {pid})")


def content_rect(name):
    """Desktop x, y, w, h of the window's contents (no title bar)."""
    wid, _ = game_window(name)
    rx, ry, child = ctypes.c_int(), ctypes.c_int(), ctypes.c_ulong()
    _x.XTranslateCoordinates(_dpy, wid, _root, 0, 0, ctypes.byref(rx), ctypes.byref(ry), ctypes.byref(child))
    r, gx, gy = ctypes.c_ulong(), ctypes.c_int(), ctypes.c_int()
    w, h, bw, d = ctypes.c_uint(), ctypes.c_uint(), ctypes.c_uint(), ctypes.c_uint()
    _x.XGetGeometry(_dpy, wid, ctypes.byref(r), ctypes.byref(gx), ctypes.byref(gy), ctypes.byref(w),
                    ctypes.byref(h), ctypes.byref(bw), ctypes.byref(d))
    return rx.value, ry.value, w.value, h.value


def place(name, x, y):
    _, pid = game_window(name)
    js = f"""
for (const w of workspace.windowList()) {{
    if (w.pid == {pid}) {{
        const g = w.frameGeometry;
        w.frameGeometry = {{x: {x}, y: {y}, width: g.width, height: g.height}};
        workspace.activeWindow = w;
    }}
}}
"""
    with tempfile.NamedTemporaryFile("w", suffix=".js", delete=False) as f:
        f.write(js)
    try:
        tag = f"dfplex-desk-{os.getpid()}"
        sid = subprocess.run(["qdbus6", "org.kde.KWin", "/Scripting", "org.kde.kwin.Scripting.loadScript",
                              f.name, tag], capture_output=True, text=True, check=True).stdout.strip()
        subprocess.run(["qdbus6", "org.kde.KWin", f"/Scripting/Script{sid}", "org.kde.kwin.Script.run"],
                       check=True, capture_output=True)
        time.sleep(0.3)
        subprocess.run(["qdbus6", "org.kde.KWin", "/Scripting", "org.kde.kwin.Scripting.unloadScript", tag],
                       capture_output=True)
    finally:
        os.unlink(f.name)


def shot(name, out):
    wid, _ = game_window(name)
    subprocess.run(["import", "-silent", "-window", hex(wid), out], check=True)
    print(out)

# ---- the virtual mouse (uinput) -------------------------------------------------------------

UI_SET_EVBIT, UI_SET_KEYBIT, UI_SET_ABSBIT = 0x40045564, 0x40045565, 0x40045567
UI_DEV_SETUP, UI_ABS_SETUP, UI_DEV_CREATE, UI_DEV_DESTROY = 0x405C5503, 0x401C5504, 0x5501, 0x5502
EV_SYN, EV_KEY, EV_ABS = 0, 1, 3
ABS_X, ABS_Y = 0, 1
BUTTONS = {"left": 0x110, "right": 0x111, "middle": 0x112}


class Pointer:
    """An absolute pointer (like a VM tablet) whose range is the whole desktop."""

    def __init__(self):
        self.w, self.h = desktop_size()
        self.fd = os.open("/dev/uinput", os.O_WRONLY | os.O_NONBLOCK)
        fcntl.ioctl(self.fd, UI_SET_EVBIT, EV_KEY)
        for b in BUTTONS.values():
            fcntl.ioctl(self.fd, UI_SET_KEYBIT, b)
        fcntl.ioctl(self.fd, UI_SET_EVBIT, EV_ABS)
        for code, top in ((ABS_X, self.w - 1), (ABS_Y, self.h - 1)):
            fcntl.ioctl(self.fd, UI_SET_ABSBIT, code)
            fcntl.ioctl(self.fd, UI_ABS_SETUP, struct.pack("Hxx6i", code, 0, 0, top, 0, 0, 0))
        fcntl.ioctl(self.fd, UI_DEV_SETUP, struct.pack("HHHH80sI", 0x03, 0x1209, 0xDF01, 1, b"dfplex desk pointer", 0))
        fcntl.ioctl(self.fd, UI_DEV_CREATE)
        self.pos = None
        time.sleep(1.0)  # until the compositor has picked the device up

    def _emit(self, typ, code, value):
        os.write(self.fd, struct.pack("llHHi", 0, 0, typ, code, value))

    def _sync(self):
        self._emit(EV_SYN, 0, 0)

    def move(self, x, y, steps=12):
        x, y = max(0, min(self.w - 1, int(x))), max(0, min(self.h - 1, int(y)))
        sx, sy = self.pos or (x, y)
        for i in range(1, steps + 1):
            self._emit(EV_ABS, ABS_X, round(sx + (x - sx) * i / steps))
            self._emit(EV_ABS, ABS_Y, round(sy + (y - sy) * i / steps))
            self._sync()
            time.sleep(0.01)
        self.pos = (x, y)

    def button(self, b, down):
        self._emit(EV_KEY, BUTTONS[b], 1 if down else 0)
        self._sync()

    def click(self, b="left"):
        self.button(b, True)
        time.sleep(0.2)  # DF misses shorter presses
        self.button(b, False)

    def close(self):
        time.sleep(0.1)
        fcntl.ioctl(self.fd, UI_DEV_DESTROY)
        os.close(self.fd)


def run(steps):
    p = Pointer()
    try:
        i = 0
        while i < len(steps):
            s = steps[i]
            if s == "at":
                x0, y0, _, _ = content_rect(steps[i + 1])
                x, y = x0 + int(steps[i + 2]), y0 + int(steps[i + 3])
                p.move(x, y)
                # DF (SDL under XWayland) only takes the pointer's position from a motion
                # inside its window: after jumping in from elsewhere, nudge it
                time.sleep(0.05)
                p.move(x + 1, y, steps=1)
                time.sleep(0.05)
                p.move(x, y, steps=1)
                time.sleep(0.1)
                i += 4
            elif s in ("click", "down", "up"):
                named = i + 1 < len(steps) and steps[i + 1] in BUTTONS
                b = steps[i + 1] if named else "left"
                if s == "click":
                    p.click(b)
                else:
                    p.button(b, s == "down")
                i += 2 if named else 1
            elif s == "sleep":
                time.sleep(float(steps[i + 1]))
                i += 2
            elif s == "shot":
                shot(steps[i + 1], steps[i + 2])
                i += 3
            elif s == "sh":
                subprocess.run(steps[i + 1], shell=True)
                i += 2
            else:
                sys.exit(f"unknown step {s!r}")
    finally:
        p.close()


def main(argv):
    if not argv:
        sys.exit(__doc__)
    cmd = argv[0]
    if cmd == "windows":
        for name in GAMES:
            if game_pid(name):
                print(name, game_window(name)[1], *content_rect(name))
    elif cmd == "place":
        place(argv[1], int(argv[2]), int(argv[3]))
        print(argv[1], *content_rect(argv[1]))
    elif cmd == "shot":
        shot(argv[1], argv[2])
    elif cmd == "run":
        run(argv[1:])
    else:
        sys.exit(__doc__)


if __name__ == "__main__":
    main(sys.argv[1:])
