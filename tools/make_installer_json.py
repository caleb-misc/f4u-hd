"""Writes F4U_HD_installer.json for a release: the build number from `#define INSTALLER_BUILD n` in gui\setup_gui.c, the size and the SHA-256 of the installer exe. The installer of every player reads it at start;
a higher build than its own is downloaded and replaces it (self_update in setup_gui.c). Upload it with the exe and release_files\whatsnew_*.txt.
  python -I make_installer_json.py <F4U_HD_Setup.exe> <out dir>"""
import hashlib, json, os, re, sys
exe, out = os.path.abspath(sys.argv[1]), os.path.abspath(sys.argv[2])
here = os.path.dirname(os.path.abspath(__file__))
cand = [os.path.join(here, "gui", "setup_gui.c"), os.path.join(here, "..", "gui", "setup_gui.c")]   # next to the lab copy of this script, or from tools\ in the repository
src = open(next(c for c in cand if os.path.exists(c)), encoding="utf-8").read()
build = int(re.search(r"#define INSTALLER_BUILD (\d+)", src).group(1))
data = open(exe, "rb").read()
os.makedirs(out, exist_ok=True)
json.dump({"installer": build, "file": "F4U_HD_Setup.exe", "size": len(data), "sha256": hashlib.sha256(data).hexdigest()}, open(os.path.join(out, "F4U_HD_installer.json"), "w"), indent=1)
print("build", build, len(data), hashlib.sha256(data).hexdigest())
