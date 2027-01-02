# mac.py <name=program>...: stops of the console and of a page in a window of its own, pressed with nothing else open, with Settings
# open and with Organ settings open; then a file dialog from each. One line for each scene.
import json, os, shutil, subprocess as sp, sys, time, urllib.request as ur
from PIL import Image

OUT = os.path.abspath('out'); os.makedirs(OUT, exist_ok=True)
DATA = os.path.expanduser('~/Library/Masterpiece'); API = 'http://127.0.0.1:8099/api/v1'
def run(*a):
    try: r = sp.run(a, capture_output=True, text=True, timeout=60); return (r.stdout + r.stderr).strip()
    except sp.TimeoutExpired: return 'timed out'
def get(path): return json.load(ur.urlopen(API + path, timeout=3))
def put(path, v): ur.urlopen(ur.Request(API + path, json.dumps({'value': v}).encode(), {'Content-Type': 'application/json'}, method='PUT'), timeout=3).read()
def switches(): r = get('/switches'); return r['items'] if isinstance(r, dict) else r
def drawn(): return [s['index'] for s in switches() if get('/switches/%d/value' % s['index'])['value']]
def shot(n): f = '%s/%s.png' % (OUT, n); run('screencapture', '-x', f); return f
def script(t): return run('osascript', '-e', 'tell application "System Events" to tell (first process whose unix id is %d)\n%s\nend tell' % (pid, t))
def windows(mine=True):
    w = [l.split('|', 7) for l in run('./mouse', 'list').split('\n') if l.count('|') >= 7]
    return [dict(pid=int(x[0]), layer=int(x[1]), box=tuple(map(int, x[2:6])), owner=x[6], title=x[7]) for x in w if not mine or int(x[0]) == pid]
def window(t): return next((w for w in windows() if w['title'].startswith(t)), None)
def place(t, x, y, w, h): return script('set position of (first window whose name starts with "%s") to {%d, %d}\nset size of (first window whose name starts with "%s") to {%d, %d}' % (t, x, y, t, w, h))
def knob(pic, box):  # the middle of the first red block in that window
    im = Image.open(pic).convert('RGB'); k = im.width / SCREEN[0]; px = im.load(); x0, y0, w, h = [int(v * k) for v in box]; s = int(20 * k)
    red = lambda x, y: 0 <= x < im.width and 0 <= y < im.height and px[x, y][0] > 150 and px[x, y][1] < 115 and px[x, y][2] < 115
    for y in range(y0 + int(60 * k), y0 + h - s, 6):
        for x in range(x0 + 4, x0 + w - s, 6):
            if all(red(x + dx, y + dy) for dx in (0, s // 2, s) for dy in (0, s // 2, s)): return (x + s // 2) / k, (y + s // 2) / k
def press(scene, t):
    for i in drawn(): put('/switches/%d/value' % i, 0)
    time.sleep(0.4); w = window(t)
    if not w: return 'no window'
    at = knob(shot('%s-%s-%s' % (N, scene, t.split()[0])), w['box'])
    if not at: return 'no stop in sight'
    run('./mouse', 'click', str(at[0]), str(at[1])); time.sleep(0.5); return 'yes' if drawn() else 'NO'

SCREEN = tuple(map(int, run('./mouse', 'size').split())); print('screen', SCREEN, run('sw_vers', '-productVersion'))
for a in sys.argv[1:]:
    N, program = a.split('=', 1); shutil.rmtree(DATA, ignore_errors=True); os.makedirs(DATA + '/organs')
    open(DATA + '/settings.mpglobal', 'w').write('samplecache 0\ncompress 0\nupdatecheck 0\napi 1\napiport 8099\napilocal 1\n')
    open(DATA + '/organs/Two-Screens-4711.mporgan', 'w').write('# Masterpiece per-organ settings\npagewindow 1 20 430 480 300 -1 0 0\n')
    p = sp.Popen([program, '--odf', os.path.abspath('two/OrganDefinitions/TwoScreens.Organ_Hauptwerk_xml'), '--log', OUT + '/%s.log' % N], stdout=open(OUT + '/%s.out' % N, 'w'), stderr=sp.STDOUT); pid = p.pid
    for i in range(120):
        time.sleep(0.5)
        try:
            if len(switches()) >= 8: break
        except Exception: pass
    time.sleep(2); print(N, 'ready after', (i + 1) / 2, 's;', script('set frontmost to true')); shot(N + '-start')
    print(N, 'windows', [(w['title'], w['layer'], w['box']) for w in windows()]); half = SCREEN[0] // 2
    print(N, place('Masterpiece', 0, 30, half, SCREEN[1] // 2 - 30), place('Right jamb', 0, SCREEN[1] // 2 + 10, half, SCREEN[1] // 2 - 90))
    print('%s | nothing open | console %s | page window %s' % (N, press('alone', 'Masterpiece'), press('alone', 'Right jamb')))
    for scene, menu, item, title, button in (('settings', 'Settings', 'General...', 'Settings', 'Choose...'), ('organ-settings', 'Organ', 'Reverb...', 'Organ settings', 'Load impulse response...')):
        r = script('set frontmost to true\ndelay 0.3\nclick menu item "%s" of menu 1 of menu bar item "%s" of menu bar 1' % (item, menu)); time.sleep(1.5); w = window(title)
        if not w: print(N, '|', scene, '| no such window:', r[-200:]); shot('%s-%s-none' % (N, scene)); continue
        place(title, half + 10, 40, min(w['box'][2], half - 20), min(w['box'][3], SCREEN[1] - 130)); time.sleep(0.5)
        line = '%s | %s | console %s | page window %s' % (N, scene, press(scene, 'Masterpiece'), press(scene, 'Right jamb'))
        w = window(title); line += ' | on top: %s' % (w and w['layer'] > 0)
        r = script('repeat with e in (entire contents of window "%s")\ntry\nif (class of e is button) and ((name of e is "%s") or (description of e is "%s")) then\nset q to position of e\nset z to size of e\nreturn ((item 1 of q) + (item 1 of z) / 2 as text) & " " & ((item 2 of q) + (item 2 of z) / 2 as text)\nend if\nend try\nend repeat\nreturn "none"' % (title, button, button))
        try: x, y = [float(v.replace(',', '.')) for v in r.split()]
        except ValueError: print(line, '| no button:', r[-200:]); x = None
        if x is not None:
            run('./mouse', 'click', str(x), str(y)); time.sleep(3); shot('%s-%s-dialog' % (N, scene))
            order = [(q['owner'], q['title'], q['layer']) for q in windows(False)][:5]
            print(line, '| front to back:', order); script('key code 53'); time.sleep(1)
        script('click (first button of window "%s" whose subrole is "AXCloseButton")' % title); time.sleep(1)
        if window(title): print(N, '|', scene, '| the window did not close')
    p.terminate()
    try: p.wait(10)
    except sp.TimeoutExpired: p.kill(); print(N, 'did not end by itself')
