#!/usr/bin/env python3
# Send key presses to the gamescope X display.
#   DISPLAY=:0 scripts/xkey.py Return Escape      tap keys in order
#   DISPLAY=:0 scripts/xkey.py w:3.5               hold W for 3.5 seconds
#   DISPLAY=:0 scripts/xkey.py q*30               mash Q 30 times, about 10 presses a second
#   DISPLAY=:0 scripts/xkey.py w+a:2               hold W and A together for 2 seconds
#   DISPLAY=:0 scripts/xkey.py move:640,360 mouse1  point at a pixel and click
#   DISPLAY=:0 scripts/xkey.py mouse3:2          hold a mouse button (1 left, 3 right)
import ctypes, ctypes.util, sys, time

X = ctypes.cdll.LoadLibrary(ctypes.util.find_library('X11'))
T = ctypes.cdll.LoadLibrary(ctypes.util.find_library('Xtst'))
X.XOpenDisplay.restype = ctypes.c_void_p
X.XStringToKeysym.restype = ctypes.c_ulong
X.XKeysymToKeycode.argtypes = [ctypes.c_void_p, ctypes.c_ulong]
T.XTestFakeKeyEvent.argtypes = [ctypes.c_void_p, ctypes.c_uint, ctypes.c_int, ctypes.c_ulong]
X.XFlush.argtypes = [ctypes.c_void_p]
d = X.XOpenDisplay(None)
if not d:
    sys.exit('cannot open display')


def code(name):
    return X.XKeysymToKeycode(d, X.XStringToKeysym(name.encode()))


T.XTestFakeButtonEvent.argtypes = [ctypes.c_void_p, ctypes.c_uint, ctypes.c_int, ctypes.c_ulong]

for arg in sys.argv[1:]:
    if arg.startswith('move:'):
        x, y = map(int, arg[5:].split(','))
        T.XTestFakeMotionEvent.argtypes = [ctypes.c_void_p, ctypes.c_int, ctypes.c_int, ctypes.c_int, ctypes.c_ulong]
        for step in (3, 0):  # arrive with a small movement, so hovering registers
            T.XTestFakeMotionEvent(d, -1, x + step, y, 0)
            X.XFlush(d)
            time.sleep(0.1)
        continue
    if arg.startswith('mouse'):
        button, _, secs = arg[5:].partition(':')
        T.XTestFakeButtonEvent(d, int(button), 1, 0)
        X.XFlush(d)
        time.sleep(float(secs or 0.1))
        T.XTestFakeButtonEvent(d, int(button), 0, 0)
        X.XFlush(d)
        continue
    if '*' in arg:
        name, times = arg.split('*')
        for _ in range(int(times)):
            for down in (1, 0):
                T.XTestFakeKeyEvent(d, code(name), down, 0)
                X.XFlush(d)
                time.sleep(0.05)
        continue
    names, _, hold = arg.partition(':')
    codes = [code(n) for n in names.split('+')]
    for kc in codes:
        T.XTestFakeKeyEvent(d, kc, 1, 0)
    X.XFlush(d)
    time.sleep(float(hold) if hold else 0.08)
    for kc in codes:
        T.XTestFakeKeyEvent(d, kc, 0, 0)
    X.XFlush(d)
    time.sleep(0.3)
    print('sent', arg, codes)
