# SPDX-FileCopyrightText: 2026 Thomas Stoll
# SPDX-License-Identifier: Apache-2.0
"""Creates the V3 manual screenshots from the fixture server (simulated data only).

Usage: python docs/manual/tools/shots.py <engine-root> <database> [file.png ...]
  engine-root: ESP32 Engine working copy (or external/esp32-engine)
  database:    an EBCTester SQLite database (opened read-only)
Requires Playwright (pip install playwright pillow; playwright install chromium).
Set CHROME to use an installed browser instead. Never accesses hardware.
"""
import os
import subprocess
import sys
import time
from pathlib import Path

from playwright.sync_api import sync_playwright

REPO = Path(__file__).resolve().parents[3]
ENGINE = sys.argv[1] if len(sys.argv) > 1 else str(REPO / "external/esp32-engine")
DATABASE = sys.argv[2] if len(sys.argv) > 2 else "ebc_a20.db"
ONLY = set(sys.argv[3:])
OUT = REPO / "docs" / "images" / "manual"
OUT.mkdir(parents=True, exist_ok=True)
HERE = Path(__file__).parent
PORT = 8811
BASE = f"http://127.0.0.1:{PORT}"
# Run shown on the dashboard: LiFePo4 101, plan "Two Standard Cycles".
DASHBOARD_RUN = "070688f5-524e-4fbc-b6eb-6a43489633e4"
WIDTH = 1280


def want(name):
    return not ONLY or name in ONLY


def scenario(page, name, auth=True):
    page.evaluate(f"fetch('/fixture/scenario?name={name}&auth={1 if auth else 0}')")
    page.wait_for_timeout(300)


LOADS = [0]


def go(page, page_id, wait=2200):
    LOADS[0] += 1  # a new query string forces a full page load
    page.goto(f"{BASE}/?n={LOADS[0]}#{page_id}")
    page.wait_for_timeout(wait)


def full(page, name):
    if want(name):
        page.screenshot(path=str(OUT / name), full_page=True)


def part(page, selector, name):
    if want(name):
        node = page.locator(selector).first
        node.scroll_into_view_if_needed()
        page.wait_for_timeout(250)
        node.screenshot(path=str(OUT / name))


def run(browser):
    ctx = browser.new_context(viewport=dict(width=WIDTH, height=900), device_scale_factor=1.5,
                              locale="en-GB", timezone_id="Asia/Manila")
    page = ctx.new_page()
    page.on("dialog", lambda d: d.dismiss())
    page.goto(BASE + "/")

    # Login
    scenario(page, "idle", auth=False)
    go(page, "dashboard", 1500)
    part(page, "#view-login", "login.png")
    scenario(page, "idle")

    # Tester section
    go(page, "dashboard", 2500)
    page.select_option("select[name=battery]", "9")
    page.wait_for_timeout(300)
    page.select_option("select[name=run]", DASHBOARD_RUN)
    page.click("[data-action=load]")
    page.wait_for_timeout(3000)
    part(page, "header", "header.png")
    full(page, "dashboard.png")
    go(page, "battery")
    full(page, "battery.png")
    scenario(page, "manual")
    go(page, "manual", 3000)
    full(page, "manual.png")
    scenario(page, "auto")
    go(page, "auto", 3000)
    full(page, "auto.png")
    scenario(page, "resistance")
    go(page, "resistance", 3000)
    full(page, "resistance.png")
    scenario(page, "idle")
    go(page, "test-runs", 2500)
    full(page, "test-runs.png")

    # Administration
    go(page, "overview")
    full(page, "overview.png")
    go(page, "files")
    full(page, "sd-card.png")
    go(page, "update")
    full(page, "updates.png")
    go(page, "system")
    full(page, "system.png")
    go(page, "settings", 3500)
    full(page, "settings.png")
    if want("settings-top.png"):
        page.screenshot(path=str(OUT / "settings-top.png"), full_page=True,
                        clip=dict(x=0, y=0, width=WIDTH, height=1230))
    for module, name in [("system", "settings-system.png"), ("network", "settings-network.png"),
                         ("web", "settings-web.png"), ("storage", "settings-storage.png"),
                         ("ota", "settings-updates.png"), ("led", "settings-leds.png"),
                         ("tester", "settings-tester.png"), ("mqtt", "settings-mqtt.png"),
                         ("mariadb", "settings-mariadb.png")]:
        part(page, f'form[data-module="{module}"]', name)
    for root, name in [("db-check", "settings-db-check.png"), ("language-settings", "settings-language.png"),
                       ("skin-settings", "settings-design.png")]:
        part(page, f'[data-page-root="{root}"]', name)
    page.check("#show-advanced")
    page.wait_for_timeout(500)
    part(page, 'form[data-module="network"]', "settings-network-advanced.png")
    ctx.close()


if __name__ == "__main__":
    fixture = subprocess.Popen([sys.executable, str(HERE / "fixture.py"), str(REPO), ENGINE, DATABASE, str(PORT)])
    time.sleep(1)
    try:
        with sync_playwright() as p:
            chrome = os.environ.get("CHROME")
            browser = p.chromium.launch(executable_path=chrome) if chrome else p.chromium.launch()
            run(browser)
            browser.close()
    finally:
        fixture.terminate()
    # Palette reduction keeps the repository and the PDFs small without blurring text.
    from PIL import Image
    for image in OUT.glob("*.png"):
        if (not ONLY or image.name in ONLY) and image.stat().st_mtime > time.time() - 600:
            Image.open(image).convert("RGB").quantize(256, method=Image.Quantize.MEDIANCUT,
                                                      dither=Image.Dither.NONE).save(image, optimize=True)
