"""Builds dist/RealWebBrowser-<version>.zip for upload. Version = second line of browser.luau."""
import re, sys, zipfile
from pathlib import Path
R = Path(__file__).parent
lua, asi = R / "scripts/browser.luau", R / "plugin/browser.asi"
v = re.search(r"Real Web Browser (\d+\.\d+\.\d+)", lua.read_text("utf8"))[1]
cpp = R / "plugin/browser.cpp"
assert f"REAL WEB BROWSER {v} " in (R / "README.txt").read_text("utf8"), "README.txt has another version"
assert f'#define VERSION "{v}"' in cpp.read_text("utf8"), "browser.cpp has another version"
assert re.fullmatch(r"\d+\.\d\.\d", v), "version.txt has no dots: after 0.9.9 comes 1.0.0, not 0.9.10"
assert int((R / "version.txt").read_text()) == int(v.replace(".", "")), "version.txt has another version"
assert asi.stat().st_mtime > cpp.stat().st_mtime, "browser.asi is older than its source: build first"
files = {"README.txt": R / "README.txt", "scripts/browser.luau": lua, "scripts/browser/icon.png": R / "scripts/browser/icon.png", "scripts/browser/leave.png": R / "scripts/browser/leave.png", "scripts/browser/camera_tall.png": R / "scripts/browser/camera_tall.png", "scripts/browser/camera_wide.png": R / "scripts/browser/camera_wide.png", "scripts/browser/camera_filters.png": R / "scripts/browser/camera_filters.png", "scripts/browser/camera_tall_rec.png": R / "scripts/browser/camera_tall_rec.png", "scripts/browser/camera_wide_rec.png": R / "scripts/browser/camera_wide_rec.png",
         "plugins/browser.asi": asi, "WebView2-LICENSE.txt": R / "plugin/WebView2-LICENSE.txt"}
# uBlock Origin Lite (GPLv3), unchanged; newer lists = unpack a newer uBOLite_<v>.edge.zip from github.com/uBlockOrigin/uBOL-home there
ubo = R / "scripts/browser/ublock"
assert (ubo / "manifest.json").exists() and (ubo / "LICENSE.txt").exists(), "scripts/browser/ublock is missing"
others = {f"scripts/browser/ublock/{f.relative_to(ubo).as_posix()}": f for f in ubo.rglob("*") if f.is_file()}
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
with zipfile.ZipFile(out, "a", zipfile.ZIP_DEFLATED, compresslevel=9) as z:
    for name, p in others.items(): z.write(p, name)
print(out, out.stat().st_size // 1024, "KB"); print("\n".join(files))
