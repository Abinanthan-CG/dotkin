"""Makes the page of the animals' home: python src/home/make.py            (only the page: add page; if stale: add auto)"""
import base64, os, subprocess, sys
HERE = os.path.dirname(os.path.abspath(__file__)); ROOT = os.path.dirname(os.path.dirname(HERE)); OUT = os.path.join(ROOT, "build", "app-designs")
os.makedirs(OUT, exist_ok=True)
WASM = os.path.join(OUT, "home.wasm")

def wasm_stale():
    if not os.path.exists(WASM):
        return True
    wm = os.path.getmtime(WASM)
    src_dir = os.path.join(ROOT, "src")
    candidates = [os.path.join(HERE, "home.cpp")]
    for fn in os.listdir(src_dir):
        if fn.endswith((".h", ".hpp")):
            candidates.append(os.path.join(src_dir, fn))
    for dirpath, _, filenames in os.walk(os.path.join(HERE, "wasm")):
        for fn in filenames:
            candidates.append(os.path.join(dirpath, fn))
    return any(os.path.getmtime(p) > wm for p in candidates)

mode = sys.argv[1] if len(sys.argv) > 1 else "full"
if mode == "full" or (mode == "auto" and wasm_stale()) or not os.path.exists(WASM):
    subprocess.run([sys.executable, os.path.join(HERE, "wasm", "build.py"), os.path.join(HERE, "home.cpp"), WASM], check=True)
page = open(HERE + "/home.html", encoding="utf-8").read()
for mark, name in (("@THINGS@", "things.js"), ("@PETS@", "pets.js"), ("@TOYS@", "toys.js"), ("@UI@", "ui.js")):
    if mark in page: page = page.replace(mark, open(HERE + "/" + name, encoding="utf-8").read())
assert page.count("@WASM@") == 1
open(OUT + "/dotkin-home.html", "w", encoding="utf-8", newline="\n").write(page.replace("@WASM@", base64.b64encode(open(WASM, "rb").read()).decode()))
print("build/app-designs/dotkin-home.html")
