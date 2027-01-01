"""Installs Windows 98 SE in the app on the connected phone, the way a person does it: new disk, CD in the drive, keys.
  python tests/win98/install_in_app.py PICTURES CPUZ.iso SETTINGS.iso
PICTURES: folder from tools/make_windows98_image.sh, they show what to wait for. CPUZ.iso: cpuz98.iso from tools/get_cpuz.sh.
SETTINGS.iso: tools/windows/settings98.vbs on a CD, made with tools/make_cd.py SETTINGS.iso SETTINGS settings.vbs (lines must end with CR LF).
Run it with Python on Windows, phone unlocked, app installed (debug build). Takes about 22 minutes; the app stays in front.
By running it you accept the licence page of Windows. The product key comes from files/win98se.txt and goes straight into the
setup page: it is never shown, stored or photographed. Needs Pillow."""
import io
import os
import pathlib
import re
import subprocess
import sys
import time

from PIL import Image, ImageChops

root = pathlib.Path(__file__).resolve().parents[2]
adb = os.path.join(os.environ.get('ANDROID_HOME') or os.path.join(os.environ['LOCALAPPDATA'], 'Android', 'Sdk'), 'platform-tools', 'adb.exe')
app, name = 'org.emu386.app', 'Windows 98 fresh'
files = f'/sdcard/Android/data/{app}/files'
pages = {p.stem[3:]: Image.open(p).convert('L') for p in pathlib.Path(sys.argv[1]).glob('*.png')}
begin = time.time()


def shell(command): return subprocess.run([adb, 'shell', '-T'], input=command + '\n', capture_output=True, text=True, errors='replace').stdout.strip()
def ask(command):
    answer = shell(f'am broadcast -n {app}/.TestReceiver --es do {command}')
    if 'ERROR' in answer: sys.exit(answer[answer.index('ERROR'):])
    return answer.split('data="', 1)[1].rstrip('"') if 'data="' in answer else ''
def say(text): print(f'{(time.time() - begin) / 60:5.1f} min  {text}', flush=True)
def press(keys): shell(f'input {keys}')
def enter(): press('keyevent 66')
def write(text): press(f"text '{text}'")


def screen():
    ask(f'shot --es file {files}/check/now.png')
    try: return Image.open(io.BytesIO(subprocess.run([adb, 'exec-out', 'cat', f'{files}/check/now.png'], capture_output=True).stdout)).convert('L')
    except OSError: return None


def give_up(what):
    press('keyevent 3')  # home: the app keeps the session, so a person can look and go on
    sys.exit(f'{what} did not come. The PC waits in the app.')


def text(wanted, minutes, pause=1.0):
    end = time.time() + minutes * 60
    while wanted not in ask('text'):
        if time.time() > end: give_up(wanted)
        time.sleep(0.5)
    time.sleep(pause)


def page(wanted, minutes, percent=1.5, pause=1.0):
    """Waits until the screen looks like the reference picture."""
    end, best = time.time() + minutes * 60, 100.0
    while True:
        now = screen()
        if now and now.size == pages[wanted].size:
            count = ImageChops.difference(now, pages[wanted]).histogram()
            different = 100 * sum(count[40:]) / sum(count)
            best = min(best, different)
            if different <= percent: break
        if time.time() > end: give_up(f'{wanted} (nearest: {best:.1f}% different)')
        time.sleep(2)
    say(f'{wanted:16} {ask("status")[:60]}')
    time.sleep(pause)


keys = set(re.findall(r'\b(?:[A-Za-z0-9]{5}-){4}[A-Za-z0-9]{5}\b', (root / 'files/win98se.txt').read_text(errors='replace')))
if len(keys) != 1: sys.exit('there must be exactly one key in files/win98se.txt')

# --- the CDs and the new PC
if '"paused":false' in ask('status').replace(' ', ''): sys.exit('a PC is running in the app, go back to the list there first')
shell(f'mkdir -p {files}/check; am start -W -n {app}/.MainActivity')
have = shell(f'ls {files}/media')
for file, title in ((root / 'files/Windows 98 Second Edition.iso', 'Windows 98 SE.iso'), (pathlib.Path(sys.argv[2]), 'CPU-Z.iso'),
                    (pathlib.Path(sys.argv[3]), 'Settings.iso')):
    if title in have: continue
    subprocess.run([adb, 'push', str(file), f'{files}/check/{title}'], capture_output=True, check=True)
    ask(f"medium --es drive cd --es file '{files}/check/{title}'")
    shell(f"rm '{files}/check/{title}'")
folder = ask(f"create --es name '{name}' --es system win98 --ei mb 4096 --es cd 'Windows 98 SE.iso'")
say(f'new PC "{folder}", Windows 98 CD in the drive')
shell(f'am start -W -f 0x04000000 -n {app}/.MainActivity --es open {folder}')


def from_cd():
    text('Enter your choice', 1)
    write('2')
    enter()
    text('Start Windows 98 Setup', 2, pause=8)
    write('1')
    enter()


# --- an empty disk: one large partition, then start again
from_cd()
text('To set up Windows now, press ENTER', 3); enter()
text('Configure unallocated', 1); enter()
text('enable large disk support', 1); press('keyevent 20'); enter()
text('Setup will restart your computer now', 2); enter()
from_cd()
text('perform a routine check', 4); enter()
say('disk formatted')
page('welcome', 4); enter()
page('folder', 4); enter()
page('kind', 4); enter()
page('components', 2); enter()
page('computer-name', 2); write('EMU386'); enter()
page('country', 2); enter()
page('before-copying', 2); enter()
# Copies the files and starts again, from the hard disk, which the CD's menu chooses by itself
page('user', 25); write('Emu386'); enter()
page('licence', 2); press('keycombination 57 29'); time.sleep(1); enter()
time.sleep(6)
write(keys.pop().replace('-', '').upper()); enter()
time.sleep(8)  # no picture before this page is gone
page('after-key', 2); enter()
page('clock', 25, percent=8); enter()
page('login', 25, percent=20); enter()  # asks for the Windows password here, and for the network password in the picture: the app has the network off
page('first-start', 6, percent=5, pause=5)

# --- CPU-Z and the clock
press('keycombination 57 51'); time.sleep(1); press('keycombination 57 31'); time.sleep(5)
ask("insert --es drive cd --es name CPU-Z.iso"); time.sleep(5)
press('keycombination 113 111'); time.sleep(2); write('r'); time.sleep(3)
write('d:\\install.vbs'); enter()
page('cpu-z', 1, percent=8, pause=12)
ask("insert --es drive cd --es name Settings.iso"); time.sleep(5)
press('keycombination 113 111'); time.sleep(2); write('r'); time.sleep(3)
write('d:\\settings.vbs'); enter(); time.sleep(10)
ask('insert --es drive cd')
page('desktop', 2, percent=3)
press('keycombination 113 111'); time.sleep(2); write('u')
page('shutdown', 1, percent=5); enter()
for n in range(90):
    if '(not running)' in ask('status'): break
    time.sleep(1)
else: give_up('the end')
shell(f'rm -f {files}/check/now.png')
say('Windows has shut down and switched the PC off')
print(folder)
