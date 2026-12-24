#!/usr/bin/env python3
"""Show the second Steam's sign-in QR code in this terminal, refreshed every few seconds.
Scan it with the Steam Mobile app signed in to the SECOND account. Ctrl+C to stop.
  --once   print a single code and exit"""
import os, subprocess, sys, tempfile, time

RUNTIME = os.environ.get('XDG_RUNTIME_DIR', f'/run/user/{os.getuid()}')


def display():
    for n in range(8):
        name = f'gamescope-{n}'
        if not os.path.exists(f'{RUNTIME}/{name}'): continue
        env = dict(os.environ, WAYLAND_DISPLAY=name, GAMESCOPE_WAYLAND_DISPLAY=name)
        r = subprocess.run(['timeout', '3', 'gamescopectl'], env=env, capture_output=True, text=True)
        if 'Connector Name: Headless' in r.stdout + r.stderr: return env
    sys.exit('The second Steam is not running (start it with scripts/player2.sh).')


def grab(env, path):
    if os.path.exists(path): os.unlink(path)
    subprocess.run(['timeout', '4', 'gamescopectl', 'screenshot', path], env=env, capture_output=True)
    for _ in range(20):
        time.sleep(0.15)
        r = subprocess.run(['magick', path, '-resize', '1920x1080!', '-crop', '330x330+316+412', '+repage',
                            '-colorspace', 'gray', '-depth', '8', 'gray:-'], capture_output=True)
        if len(r.stdout) == 330 * 330: return r.stdout
    return None


def modules(px, w=330):
    """Read the QR grid: find the white card, then the code inside it."""
    dark = lambda x, y: px[y * w + x] < 128
    white = [(x, y) for y in range(w) for x in range(w) if px[y * w + x] > 240]
    if len(white) < 20000: return None
    x0, x1 = min(p[0] for p in white), max(p[0] for p in white)
    y0, y1 = min(p[1] for p in white), max(p[1] for p in white)
    ink = [(x, y) for y in range(y0 + 4, y1 - 3) for x in range(x0 + 4, x1 - 3) if dark(x, y)]
    if not ink: return None
    left, right = min(p[0] for p in ink), max(p[0] for p in ink) + 1
    top, bottom = min(p[1] for p in ink), max(p[1] for p in ink) + 1
    run = next(n for n in range(1, w) if not dark(left + n, top + 2))  # finder pattern: 7 modules wide
    size = round((right - left) / (run / 7))
    size = min(range(21, 178, 4), key=lambda s: abs(s - size))
    sx, sy = (right - left) / size, (bottom - top) / size
    grid = [[dark(int(left + (c + .5) * sx), int(top + (r + .5) * sy)) for c in range(size)] for r in range(size)]
    finder = ['1111111', '1000001', '1011101', '1011101', '1011101', '1000001', '1111111']
    ok = all(grid[r][c] == (finder[r][c] == '1') and grid[r][size - 7 + c] == (finder[r][c] == '1')
             and grid[size - 7 + r][c] == (finder[r][c] == '1') for r in range(7) for c in range(7))
    return grid if ok else None


def show(grid):
    n = len(grid); at = lambda r, c: 0 <= r < n and 0 <= c < n and grid[r][c]
    lines = []
    for r in range(-2, n + 2, 2):
        # black on white regardless of the terminal's theme; each character is two modules tall
        cells = ''.join({(0, 0): ' ', (1, 0): '▀', (0, 1): '▄', (1, 1): '█'}[int(at(r, c)), int(at(r + 1, c))] for c in range(-2, n + 2))
        lines.append('\033[38;2;0;0;0;48;2;255;255;255m' + cells + '\033[0m')
    return '\n'.join(lines)


env = display(); once = '--once' in sys.argv; path = tempfile.mktemp(suffix='.png')
try:
    while True:
        px = grab(env, path); g = modules(px) if px else None
        if not once: print('\033[2J\033[H', end='')
        if g:
            print(show(g)); print('Steam Mobile app (second account) > Steam Guard > Scan a QR code.  Ctrl+C to stop.')
        else:
            print('No QR code on screen: already signed in, or Steam is still loading.')
        if once: sys.exit(0 if g else 1)
        time.sleep(4)
except KeyboardInterrupt:
    pass
finally:
    if os.path.exists(path): os.unlink(path)
