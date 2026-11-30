"""Makes the small hook files of a release: for each scale F4U_HD_winmm_x<N>.dll and F4U_HD_hook_x<N>.json (hook version, file, size, sha256), read by the installer (load_hook in gui\setup_gui.c).
  python -I make_hook_assets.py <version> <dll dir with winmm_hd_x18.dll, winmm_hd_x24.dll, winmm_hd_x36.dll> <out dir>
Example: python -I make_hook_assets.py v44r1 ..\\research\\rea_client_render_20261124\\hook\\out_v44r out\\hook"""
import hashlib
import json
import os
import shutil
import sys

version, src, out = sys.argv[1], os.path.abspath(sys.argv[2]), os.path.abspath(sys.argv[3])
os.makedirs(out, exist_ok=True)
for s in (18, 24, 36):
    dll = os.path.join(src, "winmm_hd_x%d.dll" % s)
    name = "F4U_HD_winmm_x%d.dll" % s
    shutil.copyfile(dll, os.path.join(out, name))
    data = open(dll, "rb").read()
    json.dump({"hook": version, "scale": s, "file": name, "size": len(data), "sha256": hashlib.sha256(data).hexdigest()}, open(os.path.join(out, "F4U_HD_hook_x%d.json" % s), "w"), indent=1)
    print(name, len(data), hashlib.sha256(data).hexdigest())
