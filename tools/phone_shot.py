# Saves a picture of the phone screen for the documentation: python tools/phone_shot.py NAME -> docs/screenshots/NAME.png
# Works only while this project's app is in front, and cuts off the status bar, which could show private notifications.
import io, os, pathlib, subprocess, sys
from PIL import Image

root = pathlib.Path(__file__).resolve().parent.parent
sdk = os.environ.get("ANDROID_HOME") or os.path.join(os.environ["LOCALAPPDATA"], "Android", "Sdk")
adb = os.path.join(sdk, "platform-tools", "adb.exe")


def in_front():
    out = subprocess.run([adb, "shell", "dumpsys", "activity", "activities"], capture_output=True, text=True, encoding="utf-8", errors="replace").stdout
    return any("org.emu386.app" in line for line in out.splitlines() if "ResumedActivity" in line)


if not in_front():
    sys.exit("The emulator app is not in front.")
png = subprocess.run([adb, "exec-out", "screencap", "-p"], capture_output=True, check=True).stdout
if not in_front():
    sys.exit("The app in front changed, nothing saved.")
picture = Image.open(io.BytesIO(png)).convert("RGB")
if picture.height > picture.width:
    picture = picture.crop((0, 112, picture.width, picture.height - 117))  # status bar and navigation bar
path = root / "docs" / "screenshots" / (sys.argv[1] + ".png")
path.parent.mkdir(parents=True, exist_ok=True)
picture.save(path, optimize=True)
print(path, picture.size)
