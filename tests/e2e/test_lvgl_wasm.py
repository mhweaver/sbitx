#!/usr/bin/env python3
"""Playwright E2E test for the real compiled LVGL v9.2.2 WebAssembly console."""
import functools
import http.server
import os
import sys
import threading
import time
from pathlib import Path
from playwright.sync_api import sync_playwright

WASM_DIR = Path(os.environ.get("LVGL_WASM_DIR", "lvgl-ui/build-wasm")).resolve()


def launch_browser(p):
    for exe in ("/usr/bin/google-chrome", "/usr/bin/chromium", "/usr/bin/chromium-browser"):
        if os.path.exists(exe):
            return p.chromium.launch(headless=True, executable_path=exe)
    return p.chromium.launch(headless=True)


def start_server(directory: Path, csp_header: str = ""):
    class Handler(http.server.SimpleHTTPRequestHandler):
        def __init__(self, *args, **kwargs):
            super().__init__(*args, directory=str(directory), **kwargs)

        def end_headers(self):
            if csp_header:
                self.send_header("Content-Security-Policy", csp_header)
            super().end_headers()

    server = http.server.ThreadingHTTPServer(("127.0.0.1", 0), Handler)
    port = server.server_address[1]
    thread = threading.Thread(target=server.serve_forever, daemon=True)
    thread.start()
    return server, port


def run_case(browser, url: str, name: str, vw: int, vh: int):
    ctx = browser.new_context(viewport={"width": vw, "height": vh})
    page = ctx.new_page()
    errors = []
    page.on("console", lambda m: errors.append(m.text) if m.type == "error" else None)
    page.on("pageerror", lambda e: errors.append(str(e)))

    page.goto(url, wait_until="load")
    page.wait_for_function("() => window.__lvglWasm && window.__lvglWasm.getFrames() >= 4", timeout=20000)

    assert page.evaluate("() => window.__lvglWasm.getRigId()") == "qmx+"
    assert page.evaluate("() => window.__lvglWasm.getStyle()") == 0

    # Ensure rendered canvas has vivid non-blank pixels
    uniq_icom = page.evaluate("""() => {
      const c = document.getElementById('lvgl-canvas');
      const d = c.getContext('2d').getImageData(0, 0, c.width, c.height).data;
      const s = new Set(); let sum = 0;
      for (let i = 0; i < d.length; i += 64 * 4) {
        s.add((d[i] >> 4) + ',' + (d[i+1] >> 4) + ',' + (d[i+2] >> 4));
        sum += d[i] + d[i+1] + d[i+2];
      }
      return { colors: s.size, avg: sum / (d.length / 64 / 4 * 3) };
    }""")
    assert uniq_icom["colors"] >= 6, f"[{name}] LVGL canvas blank: {uniq_icom}"

    # Switch style -> Daylight Field -> verify canvas becomes bright
    page.evaluate("() => window.__lvglWasm.setStyle(1)")
    time.sleep(0.35)
    avg_day = page.evaluate("""() => {
      const c = document.getElementById('lvgl-canvas');
      const d = c.getContext('2d').getImageData(0, 0, c.width, c.height).data;
      let sum = 0, cnt = 0;
      for (let i = 0; i < d.length; i += 64 * 4) { sum += d[i] + d[i+1] + d[i+2]; cnt += 3; }
      return sum / cnt;
    }""")
    assert avg_day > uniq_icom["avg"] + 80, f"[{name}] Daylight style did not brighten ({avg_day:.1f} vs {uniq_icom['avg']:.1f})"

    # Switch style -> Night Ops -> switch rig to sBitx
    page.evaluate("() => window.__lvglWasm.setStyle(2)")
    time.sleep(0.25)
    assert page.evaluate("() => window.__lvglWasm.getStyle()") == 2
    page.evaluate("() => window.__lvglWasm.switchRig(true)")
    time.sleep(0.25)
    assert page.evaluate("() => window.__lvglWasm.getRigId()") == "sbitx"
    assert page.evaluate("() => window.__lvglWasm.getFreqHz()") == 14074000

    # Test Tab5 Hi-DPI locks exact 1280x720 resolution (even on narrow viewports)
    page.locator("#btn-tab5").click()
    time.sleep(0.25)
    assert page.evaluate("() => window.__lvglWasm.getHidpi()") == 1
    assert page.evaluate("() => window.__lvglWasm.getWidth()") == 1280
    assert page.evaluate("() => window.__lvglWasm.getHeight()") == 720
    assert page.evaluate("() => document.getElementById('stage').classList.contains('tab5-locked')")
    locked_box = page.locator("#lvgl-canvas").bounding_box()
    assert abs(locked_box["width"] - 1280) <= 1 and abs(locked_box["height"] - 720) <= 1, \
        f"[{name}] Tab5 locked canvas box mismatch: {locked_box}"

    # Disable Tab5 lock -> canvas unlocks to fit viewport
    page.evaluate("() => window.__lvglWasm.setHidpi(false)")
    time.sleep(0.25)
    assert page.evaluate("() => window.__lvglWasm.getHidpi()") == 0
    assert not page.evaluate("() => document.getElementById('stage').classList.contains('tab5-locked')")
    unlocked_box = page.locator("#lvgl-canvas").bounding_box()
    assert unlocked_box["width"] <= vw + 1, f"[{name}] Unlocked canvas exceeds viewport: {unlocked_box}"

    # Test real pointer click on canvas (no crash, frame counter keeps advancing)
    f0 = page.evaluate("() => window.__lvglWasm.getFrames()")
    box = page.locator("#lvgl-canvas").bounding_box()
    page.mouse.click(box["x"] + box["width"] * 0.25, box["y"] + box["height"] * 0.5)
    page.wait_for_function("(f) => window.__lvglWasm.getFrames() > f", arg=f0, timeout=8000)

    # Test real long-press drag-and-drop on MAIN deck tile 0 (BAND) -> tile 2 (STEP)
    if vw >= 1280:
        tile0_before = page.evaluate("() => window.__lvglWasm.getDeckTileId(0, 0)")
        assert tile0_before == "BAND", f"[{name}] unexpected tile 0 before drag: {tile0_before}"
        x0 = box["x"] + box["width"] * (777.0 / 1280.0)
        y0 = box["y"] + box["height"] * (141.0 / 720.0)
        x2 = box["x"] + box["width"] * (991.0 / 1280.0)
        y2 = y0

        page.mouse.move(x0, y0)
        page.mouse.down()
        time.sleep(0.85)
        assert page.evaluate("() => window.__lvglWasm.isDragging()") == 1, f"[{name}] long-press did not start drag"
        gx0 = page.evaluate("() => window.__lvglWasm.getDragGhostX()")

        page.mouse.move(x2, y2, steps=12)
        time.sleep(0.15)
        gx1 = page.evaluate("() => window.__lvglWasm.getDragGhostX()")
        assert gx1 > gx0 + 80, f"[{name}] drag ghost did not follow pointer: {gx0} -> {gx1}"
        tile2_live = page.evaluate("() => window.__lvglWasm.getDeckTileId(0, 2)")
        assert tile2_live == tile0_before, f"[{name}] live reflow did not move {tile0_before} to slot 2 (got {tile2_live})"

        page.mouse.up()
        time.sleep(0.15)
        assert page.evaluate("() => window.__lvglWasm.isDragging()") == 0, f"[{name}] drag did not finish on mouseup"
        tile2_after = page.evaluate("() => window.__lvglWasm.getDeckTileId(0, 2)")
        assert tile2_after == tile0_before, f"[{name}] committed reorder lost {tile0_before} at slot 2 (got {tile2_after})"

        # Test bottom overlay picker bar (click BAND now at slot 2) + Escape key dismissal
        page.mouse.move(x2, y2)
        page.mouse.down()
        time.sleep(0.12)
        page.mouse.up()
        time.sleep(0.15)
        assert page.evaluate("() => window.__lvglWasm.isPickerVisible()") == 1, f"[{name}] picker overlay did not open on BAND click"
        page.keyboard.press("Escape")
        time.sleep(0.15)
        assert page.evaluate("() => window.__lvglWasm.isPickerVisible()") == 0, f"[{name}] Escape did not close picker overlay"

    assert not errors, f"[{name}] errors: {errors}"
    ctx.close()
    print(f"  [PASS] {name} (icom_lum={uniq_icom['avg']:.1f}, day_lum={avg_day:.1f})")


def main():
    assert (WASM_DIR / "index.html").exists(), f"Missing {WASM_DIR / 'index.html'}"
    server, port = start_server(WASM_DIR)
    csp_server = None
    try:
        with sync_playwright() as p:
            browser = launch_browser(p)
            for name, vw, vh in [("desktop_1280x720", 1280, 720), ("phone_landscape_844x390", 844, 390)]:
                run_case(browser, f"http://127.0.0.1:{port}/index.html", f"LVGL WASM E2E {name}", vw, vh)

            single = WASM_DIR / "sbitx_lvgl_wasm_demo.html"
            if single.exists():
                csp_server, csp_port = start_server(WASM_DIR, csp_header="script-src 'unsafe-inline'")
                run_case(
                    browser,
                    f"http://127.0.0.1:{csp_port}/sbitx_lvgl_wasm_demo.html",
                    "LVGL Single-File Strict-CSP E2E (no wasm-unsafe-eval)",
                    1280,
                    720,
                )
            browser.close()
        print("LVGL WASM & Strict-CSP E2E suite passed")
    finally:
        server.shutdown()
        if csp_server:
            csp_server.shutdown()


if __name__ == "__main__":
    main()
