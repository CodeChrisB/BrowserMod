"""Builds dist/RealWebBrowser-<version>.zip for upload. Version = second line of browser.luau."""
import re, sys, zipfile
from pathlib import Path
R = Path(__file__).parent
lua, asi = R / "scripts/browser.luau", R / "plugin/browser.asi"
v = re.search(r"Real Web Browser (\d+\.\d+\.\d+)", lua.read_text("utf8"))[1]
cpp = R / "plugin/browser.cpp"
assert f"REAL WEB BROWSER {v} " in (R / "README.txt").read_text("utf8"), "README.txt has another version"
assert f'info->version = {{"{v}"' in cpp.read_text("utf8"), "browser.cpp has another version"
assert asi.stat().st_mtime > cpp.stat().st_mtime, "browser.asi is older than its source: build first"
files = {"README.txt": R / "README.txt", "scripts/browser.luau": lua, "scripts/browser/icon.png": R / "scripts/browser/icon.png", "scripts/browser/leave.png": R / "scripts/browser/leave.png",
         "plugins/browser.asi": asi, "WebView2-LICENSE.txt": R / "plugin/WebView2-LICENSE.txt"}
(R / "dist").mkdir(exist_ok=True)
out = R / f"dist/RealWebBrowser-{v}.zip"
with zipfile.ZipFile(out, "w", zipfile.ZIP_DEFLATED, compresslevel=9) as z:
    for name, p in files.items():
        b = p.read_bytes()
        for t in (b, b.replace(b"\0", b"")):  # also UTF-16
            m = re.search(rb"(?i).{0,20}(c:.users.|cbuch|buchberger|@gmail|coding.gta6).{0,40}", t)
            assert not m, f"private text in {name}: {m}"
        if name.endswith(".txt"): b = b.replace(b"\r\n", b"\n").replace(b"\n", b"\r\n")
        z.writestr(name, b)
print(out, out.stat().st_size // 1024, "KB"); print("\n".join(files))
