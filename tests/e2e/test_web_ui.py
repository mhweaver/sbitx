#!/usr/bin/env python3
import os
import sys
import time
from playwright.sync_api import sync_playwright

BASE_URL = os.environ.get("SBITXD_URL", "http://127.0.0.1:18081")
VIEWPORTS = [
    ("desktop_tab5_1280x720", 1280, 720),
    ("pi_gen1_800x480", 800, 480),
    ("phone_portrait_390x844", 390, 844),
]


def launch_browser(p):
    # Prefer system google-chrome if available (avoids extra download on devboxes),
    # falling back to Playwright's bundled chromium (e.g., on GitHub Actions).
    for exe in ("/usr/bin/google-chrome", "/usr/bin/chromium", "/usr/bin/chromium-browser"):
        if os.path.exists(exe):
            return p.chromium.launch(headless=True, executable_path=exe)
    return p.chromium.launch(headless=True)


def verify_viewport(browser, name, width, height):
    context = browser.new_context(viewport={"width": width, "height": height})
    page = context.new_page()

    console_errors = []
    page_errors = []
    page.on("console", lambda m: console_errors.append(m.text) if m.type == "error" else None)
    page.on("pageerror", lambda err: page_errors.append(str(err)))

    page.goto(BASE_URL, wait_until="networkidle")
    page.wait_for_function(
        "() => document.getElementById('conn-badge')?.dataset?.state === 'connected'",
        timeout=8000,
    )

    # 1. Top bar compliance: NO STYLE button in top cluster
    top_text = page.locator("#top-cluster").inner_text()
    assert "STYLE" not in top_text.upper(), f"[{name}] STYLE must NOT appear in top bar"
    assert page.locator("#smeter-canvas").is_visible(), f"[{name}] S-meter must be visible"
    assert page.locator("#btn-tx").is_visible(), f"[{name}] TX button must be visible"
    assert page.locator("#btn-tune").is_visible(), f"[{name}] TUNE button must be visible"

    # 2. Contextual FOCUS strip must start hidden (no permanent bottom VFO bar)
    assert page.locator("#focus-strip").is_hidden(), f"[{name}] FOCUS strip should be hidden initially"

    # 3. Verify portrait phone stacks vertically without horizontal overflow
    if width <= 620:
        left_box = page.locator("#dock-left").bounding_box()
        right_box = page.locator("#dock-right").bounding_box()
        assert left_box and right_box, f"[{name}] both docks should have bounding boxes"
        assert right_box["y"] >= left_box["y"] + left_box["height"] - 5, (
            f"[{name}] expected vertical stack: left={left_box}, right={right_box}"
        )
        overflow = page.evaluate("() => document.documentElement.scrollWidth - window.innerWidth")
        assert overflow <= 4, f"[{name}] horizontal overflow detected: {overflow}px"

    # 4. VFO tuning via wheel + VFO A/B swap
    vfo_before = page.locator("#vfo-a-digits").inner_text()
    page.locator("#vfo-a").hover()
    page.mouse.wheel(0, -120)
    page.wait_for_function(
        "(prev) => document.getElementById('vfo-a-digits').textContent !== prev",
        arg=vfo_before,
        timeout=4000,
    )
    vfo_after_wheel = page.locator("#vfo-a-digits").inner_text()
    page.locator("#vfo-b-btn").click()
    page.wait_for_function(
        "(prev) => document.getElementById('vfo-a-digits').textContent !== prev",
        arg=vfo_after_wheel,
        timeout=4000,
    )
    # Swap back
    page.locator("#vfo-b-btn").click()
    time.sleep(0.15)

    # 5. Arm a numeric FOCUS tile (IF) -> FOCUS strip appears & ENC1 MFK follows IF -> close returns MFK to AF
    assert page.evaluate("() => window.__unifiedConsole.state.mfk_target") == "AF", (
        f"[{name}] MFK must default to AF when FOCUS strip is closed"
    )
    page.locator("[data-tile-id='IF']").first.click()
    assert page.locator("#focus-strip").is_visible(), f"[{name}] FOCUS strip should appear when IF armed"
    page.wait_for_function(
        "() => window.__unifiedConsole.state.mfk_target === 'IF'",
        timeout=3000,
    )
    af_before_if_step = page.evaluate("() => window.__unifiedConsole.state.af_gain")
    if_before_step = page.evaluate("() => window.__unifiedConsole.state.if_gain")
    page.evaluate("() => window.__unifiedConsole.client.send('mfk.step', { ticks: 2 })")
    page.wait_for_function(
        "(prev) => window.__unifiedConsole.state.if_gain !== prev",
        arg=if_before_step,
        timeout=3000,
    )
    assert page.evaluate("() => window.__unifiedConsole.state.af_gain") == af_before_if_step, (
        f"[{name}] ENC1 step while IF focused must not alter AF gain"
    )
    val_before = page.locator("#focus-value").inner_text()
    page.locator("#focus-inc-fine").click()
    page.wait_for_function(
        "(prev) => document.getElementById('focus-value').textContent !== prev",
        arg=val_before,
        timeout=3000,
    )
    page.locator("#focus-close").click()
    assert page.locator("#focus-strip").is_hidden(), f"[{name}] FOCUS strip should hide on X"
    page.wait_for_function(
        "() => window.__unifiedConsole.state.mfk_target === 'AF'",
        timeout=3000,
    )
    if_after_close = page.evaluate("() => window.__unifiedConsole.state.if_gain")
    af_before_af_step = page.evaluate("() => window.__unifiedConsole.state.af_gain")
    page.evaluate("() => window.__unifiedConsole.client.send('mfk.step', { ticks: -1 })")
    page.wait_for_function(
        "(prev) => window.__unifiedConsole.state.af_gain !== prev",
        arg=af_before_af_step,
        timeout=3000,
    )
    assert page.evaluate("() => window.__unifiedConsole.state.if_gain") == if_after_close, (
        f"[{name}] ENC1 step after FOCUS strip closes must control AF, not IF"
    )

    # 6. Dock tab move (<MOVE / MOVE>) + close both docks -> Custom Dashboard -> card toggle -> restore
    page.locator("#btn-move-left").click()
    assert page.locator("#tabs-left [data-tab-module='MAIN']").is_visible(), f"[{name}] MAIN should move to Left Dock"
    page.locator("#btn-move-right").click()
    assert page.locator("#tabs-right [data-tab-module='MAIN']").is_visible(), f"[{name}] MAIN should move back to Right Dock"

    page.locator("#btn-close-left").click()
    page.locator("#btn-close-right").click()
    assert page.locator("#dashboard-view").is_visible(), f"[{name}] closing both docks must reveal Custom Dashboard"
    page.locator("[data-dash-card='LOG']").click()
    assert page.locator("[data-card-module='LOG']").is_visible(), f"[{name}] toggling LOG card must render it in Dashboard"

    # Restore Left & Right docks via top strip
    page.locator("#btn-dock-left").click()
    page.locator("#btn-dock-right").click()
    assert page.locator("#dashboard-view").is_hidden(), f"[{name}] restoring docks hides Dashboard"

    # 7. DIGI tab: edit FT8 fields & click a live simulated decode row
    page.locator("#tabs-left [data-tab-module='DIGI']").click()
    page.locator("#digi-call").fill("K7TEST")
    page.locator("#digi-grid").fill("DN70")
    page.locator("#digi-sent").fill("-05")
    page.locator("#digi-rcvd").fill("-09")
    page.locator("#digi-tone").fill("1450")
    page.locator("#digi-tone").dispatch_event("change")
    page.wait_for_selector(".decode-row[data-decode-row]", timeout=6000)
    page.locator(".decode-row[data-decode-row]").first.click()
    time.sleep(0.2)

    # 8. SET tab: switch across all 3 faceplate styles (Daylight Field, Night Ops, Icom TFT)
    page.locator("#tabs-right [data-tab-module='SET']").click()
    page.locator("[data-style-opt='daylight']").click()
    assert page.evaluate("() => document.documentElement.getAttribute('data-style')") == "daylight"
    page.locator("[data-style-opt='night']").click()
    assert page.evaluate("() => document.documentElement.getAttribute('data-style')") == "night"
    page.locator("[data-style-opt='icom']").click()
    assert page.evaluate("() => document.documentElement.getAttribute('data-style')") == "icom"

    # 9. Verify native spectrum frames are flowing into the UI
    page.locator("#tabs-left [data-tab-module='PAN']").click()
    page.wait_for_function(
        "() => window.__unifiedConsole?.panView?.lastFrame?.count > 50",
        timeout=5000,
    )

    assert not console_errors, f"[{name}] console errors: {console_errors}"
    assert not page_errors, f"[{name}] page errors: {page_errors}"
    context.close()
    print(f"  [PASS] E2E viewport {name} ({width}x{height})")


def main():
    with sync_playwright() as p:
        browser = launch_browser(p)
        failed = 0
        for name, w, h in VIEWPORTS:
            try:
                verify_viewport(browser, name, w, h)
            except Exception as exc:
                failed += 1
                print(f"  [FAIL] E2E viewport {name}: {exc}", file=sys.stderr)
        browser.close()
    print(f"Web UI E2E suite: {len(VIEWPORTS) - failed}/{len(VIEWPORTS)} viewports passed")
    return 0 if failed == 0 else 1


if __name__ == "__main__":
    sys.exit(main())
