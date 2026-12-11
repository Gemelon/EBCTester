# SPDX-FileCopyrightText: 2026 Thomas Stoll
# SPDX-License-Identifier: Apache-2.0
"""Screenshot fixture for the EBCTester V3 manuals.

Serves the real web assets of ESP32 Engine and EBCTester with simulated
device data. Test runs, batteries and plans come from a copy of a real
EBCTester database (read only). It never talks to hardware.

Usage: python fixture.py <repo-root> <engine-root> <database> <port>
The scenario (what the tester is doing) is switched with
GET /fixture/scenario?name=idle|manual|auto|resistance.
"""
import json
import sqlite3
import sys
import time
from http.server import BaseHTTPRequestHandler, ThreadingHTTPServer
from pathlib import Path
from urllib.parse import parse_qs, urlsplit

ROOT = Path(sys.argv[1])
ENGINE = Path(sys.argv[2])
DB = sys.argv[3]
PORT = int(sys.argv[4])
EC = ENGINE / "components"
C = ROOT / "components"
VERSION = "3.0.6"
DEVICE = "EBCTester"
SCENARIO = {"name": "idle"}
START = time.time()
# Device clock in the screenshots: 2026-12-10 10:30 Asia/Manila (02:30 UTC).
CLOCK_UTC = 1796869800

# Extension pages: id -> (folder, file stem, title, placement, section, order, group, advanced)
PAGES = {
    "tester-header": (C / "test_control/web", "header", "Tester", "header", None, 0, None),
    "dashboard": (C / "battery_dashboard/web", "dashboard", "Dashboard", "tab", "tester", 10, None),
    "battery": (C / "test_control/web", "battery", "Battery", "tab", "tester", 20, None),
    "manual": (C / "test_control/web", "manual", "Manual", "tab", "tester", 30, None),
    "auto": (C / "test_control/web", "auto", "Automatic", "tab", "tester", 40, None),
    "resistance": (C / "test_control/web", "resistance", "Internal resistance", "tab", "tester", 50, None),
    "test-runs": (C / "battery_dashboard/web", "test_runs", "Test runs", "tab", "tester", 60, None),
    "files": (EC / "eng_storage_web/web", "files", "Files", "tab", "admin", 110, None),
    "update": (EC / "eng_ota_web/web", "update", "Update", "tab", "admin", 120, None),
    "storage-settings": (EC / "eng_storage_web/web", "storage_settings", "Storage", "settings", None, 0, "storage"),
    "language-settings": (EC / "eng_i18n/web", "language_settings", "Language", "settings", None, 0, "i18n"),
    "skin-settings": (EC / "eng_skins/web", "skin_settings", "Design", "settings", None, 0, "skins"),
    "led-roles": (EC / "eng_status_led_web/web", "led_roles", "LEDs", "settings", None, 0, "led"),
    "tester-settings": (C / "test_control/web", "tester", "EBC tester", "settings", None, 0, "tester"),
    "db-check": (C / "test_control/web", "db_check", "SD database", "settings", None, 10, None),
    "mqtt-state": (C / "ha_mqtt/web", "mqtt", "Connection", "settings", None, 0, "mqtt"),
    "mariadb-state": (C / "mariadb_sync/web", "mariadb", "Backup", "settings", None, 0, "mariadb"),
}


def S(key, label, type_, value, help_=None, **extra):
    item = {"key": key, "label": label, "type": type_}
    if help_:
        item["help"] = help_
    if type_ in ("string",) and extra.get("secret"):
        item.pop("value", None)
    else:
        item["value"] = value
    item.update(extra)
    return item


ENABLED = lambda on: S("enabled", "Enabled", "bool", on, "Switches the module on or off.", reboot=True)

SETTINGS = [
    ("system", "System", [S("name", "Device name", "string", DEVICE,
                            "Shown in the web interface and used for the network host name.", minLength=1, maxLength=32)]),
    ("network", "Network", [
        S("ssid", "Wi-Fi network (SSID)", "string", "HomeNetwork",
          "Network to join. Leave empty to use only the setup access point.", minLength=0, maxLength=32),
        S("password", "Wi-Fi password", "string", None, "Empty for open networks, otherwise 8-64 characters.",
          secret=True, isSet=True, minLength=0, maxLength=64),
        S("ap_mode", "Setup access point", "enum", "fallback",
          "fallback: only while no Wi-Fi connection exists. always: keep it on.", options=["fallback", "always"],
          advanced=True),
        S("ap_password", "Access point password", "string", None,
          "8-63 characters. Without one, the firmware default is used; if the firmware has none, a random password "
          "is generated. The password in use is printed on the serial console when the access point starts.",
          secret=True, isSet=False, advanced=True, minLength=0, maxLength=63),
        S("sntp", "Time server", "string", "pool.ntp.org",
          "NTP server for the system clock. Leave empty to disable time synchronization.", advanced=True,
          minLength=0, maxLength=64)]),
    ("web", "Web interface", [
        S("login", "Require login", "bool", True, "When off, everyone on the network can use and configure the device."),
        S("password", "Admin password", "string", None, "8-63 characters.", secret=True, isSet=True,
          minLength=8, maxLength=63),
        S("session_hours", "Stay logged in (hours)", "int", 168, None, min=1, max=8760, advanced=True)]),
    ("storage", "Storage", [ENABLED(True)]),
    ("ota", "Updates", [
        ENABLED(True),
        S("url", "Update server", "string", "https://ebctester.gemelon.de/EBCTester.json",
          "Address of the update file <project>.json on the server, for example "
          "https://example.org/test/my_project.json. Empty: no online updates.", minLength=0, maxLength=255),
        S("check", "Automatic check", "enum", "daily",
          "Looks for a newer firmware. Installing always needs a confirmation.", options=["off", "daily", "weekly"])]),
    ("led", "Status LED", [
        ENABLED(True),
        S("brightness", "Brightness", "int", 30, "In percent.", min=1, max=100),
        S("normal", "Light when everything is fine", "bool", True,
          "Dim green while the device runs normally. Off: the LED only lights up for other states.")]),
    ("rtc", "Real-time clock", [ENABLED(True)]),
    ("log", "Debug log", [ENABLED(False)]),
    ("tester", "EBC tester", [
        S("averaging", "Frames per stored measurement", "int", 20,
          "The tester sends about one frame per second. This many frames are averaged into one stored measurement. "
          "A mode, step, cycle or setpoint change always starts a new average.", min=1, max=120),
        S("device_id", "Device ID", "string", "EBC-A20", "Stored with plans and test runs in the database.",
          advanced=True, minLength=1, maxLength=64),
        S("bridge", "PC dongle bridge", "bool", False,
          "Forwards UART2 (PC dongle) to the tester unchanged, so PC software controls the tester. "
          "EBCTester then records nothing and only shows the bridge log.", reboot=True, advanced=True)]),
    ("mqtt", "Home Assistant MQTT", [
        ENABLED(False),
        S("host", "Broker host", "string", "", "Name or IP address of the MQTT broker, without mqtt://.",
          minLength=0, maxLength=127),
        S("port", "Port", "int", 1883, None, min=1, max=65535),
        S("user", "User name", "string", "", "A dedicated broker user with restricted topic permissions is recommended.",
          minLength=0, maxLength=63),
        S("password", "Password", "string", None, None, secret=True, isSet=False, minLength=0, maxLength=63),
        S("prefix", "Topic prefix", "string", "ebctester", "State and command topics start with this text.",
          advanced=True, minLength=1, maxLength=63),
        S("remote", "Allow remote start", "bool", False,
          "Home Assistant may start a test plan. Stop and abort are always accepted.")]),
    ("mariadb", "MariaDB", [
        ENABLED(False),
        S("host", "Server", "string", "", "Name or IP address of the MariaDB server.", minLength=0, maxLength=63),
        S("port", "Port", "int", 3306, None, min=1, max=65535),
        S("user", "User name", "string", "ebc_a20_user", None, minLength=0, maxLength=64),
        S("password", "Password", "string", None, None, secret=True, isSet=False, minLength=0, maxLength=64),
        S("database", "Database", "string", "ebc_a20", None, minLength=0, maxLength=64),
        S("auto", "Automatic backup", "bool", False,
          "Copies new test runs to MariaDB at the interval below. Manual test and transfer are available while "
          "this is off."),
        S("interval", "Backup interval (min)", "int", 15, "0 disables automatic backups.", min=0, max=1440)]),
    ("mdns", "Local name (mDNS)", [ENABLED(True)]),
]

MODULES = [
    ("network", "Network", "running", [("Mode", "Station + access point"), ("Wi-Fi", "HomeNetwork"),
                                       ("IP address", "192.168.1.47"), ("Signal", "-58 dBm"),
                                       ("Access point", "EBCTester-3F2A"), ("Time", "synchronized")]),
    ("web", "Web interface", "running", [("Sessions", "1")]),
    ("storage", "Storage", "running", [("Internal memory", "0.2 of 7.9 MiB used"), ("SD card", "41.3 MiB of 29.7 GiB used")]),
    ("i18n", "Language", "running", [("Languages", "en, de")]),
    ("skins", "Skins", "running", [("Active", "ebctester")]),
    ("ota", "Updates", "running", [("Version", VERSION), ("Last check", "2 hours ago")]),
    ("led", "Status LED", "running", [("LEDs", "2")]),
    ("rtc", "Real-time clock", "running", [("Chip", "DS3231"), ("Time", "valid")]),
    ("log", "Debug log", "disabled", []),
    ("tester", "EBC tester", "running", [("Tester", "EBC-A20"), ("Connected", "yes"), ("Frames", "61204")]),
    ("mqtt", "Home Assistant MQTT", "disabled", []),
    ("mariadb", "MariaDB", "disabled", []),
    ("mdns", "Local name (mDNS)", "running", [("Name", "EBCTester-3F2A.local")]),
]

# ---- database ---------------------------------------------------------------


def db():
    con = sqlite3.connect(f"file:{DB}?mode=ro", uri=True, check_same_thread=False)
    return con


def mask_serial(serial):
    if not serial:
        return serial
    return serial[:6] + "\u2022" * 6


def rows(sql, args=(), names=None):
    con = db()
    try:
        cur = con.execute(sql, args)
        names = names or [d[0] for d in cur.description]
        return [dict(zip(names, r)) for r in cur.fetchall()]
    finally:
        con.close()


def runs_list():
    batteries = rows("SELECT battery_id, label, manufacturer, serial_number, nominal_capacity_ah FROM ebc_battery "
                     "ORDER BY label COLLATE NOCASE", names=["id", "label", "manufacturer", "serial", "nominalAh"])
    for b in batteries:
        b["serial"] = mask_serial(b["serial"])
    runs = rows("SELECT r.run_id, r.battery_id, p.plan_name, r.started_at_utc, r.ended_at_utc, r.status, "
                "r.display_name FROM ebc_test_run r LEFT JOIN ebc_test_plan p ON p.plan_id = r.plan_id "
                "ORDER BY r.started_at_utc DESC LIMIT 300",
                names=["id", "batteryId", "plan", "started", "ended", "status", "name"])
    return {"batteries": batteries, "runs": runs}


def run_details(run_id):
    run = rows("SELECT r.run_id, r.battery_id, b.label, b.manufacturer, b.serial_number, b.nominal_capacity_ah, "
               "p.plan_name, r.started_at_utc, r.ended_at_utc, r.status, r.current_step, r.cycle_pass, "
               "r.firmware_version, r.notes, r.display_name FROM ebc_test_run r "
               "LEFT JOIN ebc_battery b ON b.battery_id = r.battery_id "
               "LEFT JOIN ebc_test_plan p ON p.plan_id = r.plan_id WHERE r.run_id = ?", (run_id,),
               names=["id", "batteryId", "batteryLabel", "manufacturer", "serial", "nominalAh", "plan", "started",
                      "ended", "status", "currentStep", "cyclePass", "firmware", "notes", "name"])
    if not run:
        return None
    run = run[0]
    run["serial"] = mask_serial(run["serial"])
    segments = rows(
        "SELECT s.segment_number, s.step_number, s.cycle_pass, s.setpoint_1, s.setpoint_2, s.setpoint_3, "
        "COALESCE(ps.mode, CASE a.mode_code % 10 WHEN 0 THEN 'D-CC' WHEN 1 THEN 'D-CP' WHEN 2 THEN 'C-CV' END), "
        "COALESCE(a.samples, 0), a.capacity, "
        "CAST(round((julianday(a.first_time) - 2440587.5) * 86400000.0) AS INTEGER), "
        "CAST(round((julianday(a.last_time) - 2440587.5) * 86400000.0) AS INTEGER), "
        "a.first_uptime, a.last_uptime FROM ebc_run_segment s JOIN ebc_test_run r ON r.run_id = s.run_id "
        "LEFT JOIN ebc_test_plan_step ps ON ps.plan_id = r.plan_id AND ps.step_number = s.step_number "
        "LEFT JOIN (SELECT segment_number, COUNT(*) AS samples, MAX(capacity_ah) AS capacity, "
        "MAX(mode_code) AS mode_code, MIN(captured_at_utc) AS first_time, MAX(captured_at_utc) AS last_time, "
        "MIN(device_uptime_ms) AS first_uptime, MAX(device_uptime_ms) AS last_uptime FROM ebc_measurement "
        "WHERE run_id = ?1 GROUP BY segment_number) a ON a.segment_number = s.segment_number "
        "WHERE s.run_id = ?1 ORDER BY s.segment_number", (run_id,),
        names=["n", "step", "cycle", "sp1", "sp2", "sp3", "mode", "samples", "capacityAh", "startMs", "endMs",
               "startUptime", "endUptime"])
    last = rows("SELECT segment_number, current_a, voltage_v, capacity_ah, mode_code, captured_at_utc "
                "FROM ebc_measurement WHERE run_id = ? ORDER BY sequence_number DESC LIMIT 1", (run_id,),
                names=["segment", "current", "voltage", "capacity", "modeCode", "time"])
    return {"run": run, "segments": segments, "last": last[0] if last else {}}


def measurements(run_id, max_points):
    con = db()
    try:
        total, first, last = con.execute("SELECT COUNT(*), MIN(sequence_number), MAX(sequence_number) "
                                         "FROM ebc_measurement WHERE run_id = ?", (run_id,)).fetchone()
        stride = (total + max_points - 1) // max_points if total > max_points else 1
        pts = con.execute(
            "SELECT segment_number, device_uptime_ms, "
            "CAST(round((julianday(captured_at_utc) - 2440587.5) * 86400000.0) AS INTEGER), "
            "current_a, voltage_v, capacity_ah FROM ebc_measurement WHERE run_id = ?1 AND ("
            "(sequence_number - ?2) % ?3 = 0 OR sequence_number = ?4 OR sequence_number IN "
            "(SELECT first_sequence FROM ebc_run_segment WHERE run_id = ?1) OR sequence_number + 1 IN "
            "(SELECT first_sequence FROM ebc_run_segment WHERE run_id = ?1)) ORDER BY sequence_number",
            (run_id, first or 0, stride, last or 0)).fetchall()
        return {"total": total, "stride": stride,
                "points": [[s, u, e, round(i, 3), round(v, 3), round(a, 4)] for s, u, e, i, v, a in pts]}
    finally:
        con.close()


def test_runs(q):
    page = int(q.get("page", ["0"])[0] or 0)
    all_runs = rows("SELECT r.run_id, COALESCE(r.display_name, ''), COALESCE(b.label, ''), r.started_at_utc, "
                    "COALESCE(p.plan_name, ''), r.status, COALESCE(r.battery_id, 0) FROM ebc_test_run r "
                    "LEFT JOIN ebc_battery b ON b.battery_id = r.battery_id "
                    "LEFT JOIN ebc_test_plan p ON p.plan_id = r.plan_id ORDER BY r.started_at_utc DESC",
                    names=["id", "name", "battery", "started", "plan", "status", "batteryId"])
    for r in all_runs:
        r["protected"] = r["status"] == "RUNNING"
    batteries = rows("SELECT battery_id, label FROM ebc_battery ORDER BY label COLLATE NOCASE", names=["id", "label"])
    return {"total": len(all_runs), "page": page, "pageSize": 50, "runs": all_runs[page * 50:(page + 1) * 50],
            "batteries": batteries}


def resistance_history():
    out = []
    for r in rows("SELECT r.run_id, COALESCE(b.label, ''), r.status, r.started_at_utc, r.notes FROM ebc_test_run r "
                  "LEFT JOIN ebc_battery b ON b.battery_id = r.battery_id WHERE r.notes LIKE 'DCIR v1;%' "
                  "ORDER BY r.rowid DESC LIMIT 20", names=["runId", "battery", "status", "started", "notes"]):
        r["results"] = rows("SELECT result_number, captured_at_utc, requested_seconds, actual_seconds, "
                            "baseline_voltage_v, baseline_current_a, load_voltage_v, load_current_a, resistance_mohm, "
                            "valid, error FROM ebc_resistance_result WHERE run_id = ? ORDER BY result_number",
                            (r["runId"],), names=["number", "capturedUtc", "requested", "actual", "baselineVoltage",
                                                  "baselineCurrent", "voltage", "current", "milliohms", "valid",
                                                  "error"])
        out.append(r)
    return out


MODE_CODES = {"D-CC": 1, "D-CP": 2, "C-CV": 3, "WAIT": 4, "CYCLE": 5}


def plan(name):
    steps = rows("SELECT s.mode, s.current_a, s.power_w, s.voltage_v, s.cutoff_current_a, s.max_runtime_minutes, "
                 "s.wait_minutes, s.cycle_total_runs FROM ebc_test_plan_step s JOIN ebc_test_plan p USING (plan_id) "
                 "WHERE p.plan_name = ? ORDER BY s.step_number", (name,),
                 names=["mode", "current", "power", "voltage", "cutoff", "minutes", "wait", "cycles"])
    out = []
    for s in steps:
        m = MODE_CODES[s["mode"]]
        if m == 1:
            out.append([1, round(s["current"] * 100), round(s["voltage"] * 100), s["minutes"] or 0])
        elif m == 2:
            out.append([2, round(s["power"]), round(s["voltage"] * 100), s["minutes"] or 0])
        elif m == 3:
            out.append([3, round(s["current"] * 100), round(s["voltage"] * 100), round((s["cutoff"] or 0) * 100)])
        elif m == 4:
            out.append([4, 0, 0, s["wait"]])
        else:
            out.append([5, 0, 0, s["cycles"]])
    return {"name": name, "steps": out}


# ---- simulated tester state ---------------------------------------------------

LIMITS = {"chargeVoltage": 18, "dischargeVoltage": 30, "chargeCurrent": 5, "dischargeCurrent": 20, "power": 85}
PLAN_NAME = "Two Standard Cycles"


def frames():
    return 61204 + int((time.time() - START) * 1)


def tester_status():
    sc = SCENARIO["name"]
    active = sc in ("manual", "auto")
    if sc == "auto":
        mode, mode_name, cur, volt, cap, sp = 0x0A, "D-CC active", 20.01, 3.198, 112.347, (20.0, 2.55, 0)
    elif sc == "manual":
        mode, mode_name, cur, volt, cap, sp = 0x0C, "C-CV active", 4.998, 3.338, 61.208, (5.0, 3.6, 1.0)
    else:
        mode, mode_name, cur, volt, cap, sp = 0x02, "C-CV stopped", 0.0, 3.331, 0.0, (5.0, 3.6, 1.0)
    running_plan = sc == "auto"
    return {
        "controlsBusy": active, "bridgeEnabled": False, "bridgeActive": False,
        "link": {"connected": True, "hasFrame": True, "hasModel": True, "autoConnect": True, "pending": False,
                 "mode": mode, "modeName": mode_name, "active": active, "model": 9, "detectedModel": 9,
                 "hasDetectedModel": True, "detectedModelName": "EBC-A20", "detectedModelKnown": True,
                 "detectedModelEnabled": True, "detectedVersionKnown": False, "detectedVersionPending": False,
                 "detectedVersion": 0, "controlEnabled": True, "modelMismatch": False, "modelName": "EBC-A20",
                 "modelKnown": True, "error": "", "limits": LIMITS, "current": cur, "voltage": volt,
                 "capacity": cap, "power": round(cur * volt, 3), "setpoint1": sp[0], "setpoint2": sp[1],
                 "setpoint3": sp[2], "framesOk": frames(), "framesBad": 3, "ageMs": 420},
        "plan": {"state": "running" if running_plan else "idle", "step": 3 if running_plan else 0, "steps": 6,
                 "cycle": 1, "stepElapsed": 20118 if running_plan else 0,
                 "message": "Step 3 of 6 running." if running_plan else "", "name": PLAN_NAME},
        "recorder": {"active": active, "failed": False, "runId": "4b1e0f6c-5d2a-4c7e-9a31-0f6d2b8e7a15" if active else "",
                     "written": 1342 if active else 0, "pending": 0, "dropped": 0, "error": ""},
        "battery": "LiFePo4 101", "databaseReady": True,
    }


def tester_settings():
    b = rows("SELECT label, manufacturer, serial_number, manufactured_on, notes, nominal_capacity_ah FROM ebc_battery "
             "WHERE label = 'LiFePo4 101'", names=["label", "manufacturer", "serial", "date", "notes", "capacity"])[0]
    b["serial"] = mask_serial(b["serial"])
    b["notes"] = b["notes"] or "Hithium 280 Ah cell, bought March 2025."
    return {"model": 9, "manual": {"chargeCurrent": 5, "chargeVoltage": 3.6, "chargeCutoff": 1, "dischargeCurrent": 20,
                                   "dischargeCutoff": 2.55, "dischargeMinutes": 0, "power": 60, "powerCutoff": 2.55,
                                   "powerMinutes": 0},
            "autoConnect": True, "battery": b, "plan": plan(PLAN_NAME)}


RES_CONFIG = {"automatic": False, "chargeCurrent": 5, "chargeVoltage": 3.45, "chargeCutoff": 1, "capacityAh": 280,
              "targetSoc": 50, "prepCurrent": 10, "cutoffVoltage": 2.6, "maxVoltage": 3.6, "maxPower": 85,
              "restSeconds": 600, "baselineSeconds": 3, "idleCurrent": 0.05, "pulseCurrent": 10, "pulseSeconds": 12,
              "time1": 1, "time2": 5, "time3": 10, "timingTolerance": 1.5, "maxGap": 3, "maxChargeSeconds": 86400,
              "maxPrepSeconds": 86400, "minVoltageDrop": 0.001}


def resistance_status():
    if SCENARIO["name"] != "resistance":
        return {"config": RES_CONFIG, "busy": False, "phase": "idle", "message": "", "runId": "", "elapsed": 0,
                "removedAh": 0, "targetAh": 0, "baselineVoltage": 0, "baselineCurrent": 0, "onsetUncertainty": 0,
                "results": []}
    base = (CLOCK_UTC - 300) * 1000
    res = []
    for req, act, u, mohm in ((1, 1.62, 3.2990, 0.60), (5, 5.58, 3.2975, 0.75), (10, 10.61, 3.2962, 0.88)):
        res.append({"captured": True, "valid": True, "requested": req, "actual": act, "epochMs": base + act * 1000,
                    "voltage": u, "current": 10.0, "milliohms": mohm, "error": ""})
    return {"config": RES_CONFIG, "busy": False, "phase": "complete", "message": "Measurement completed.",
            "runId": "c7d1e2f3-0a4b-4c5d-8e9f-1a2b3c4d5e6f", "elapsed": 627, "removedAh": 0, "targetAh": 0,
            "baselineVoltage": 3.3050, "baselineCurrent": 0.0, "onsetUncertainty": 1.0, "results": res}


# ---- engine APIs --------------------------------------------------------------


ADVANCED_PAGES = {"storage-settings"}


def ui():
    pages = []
    for pid, (folder, stem, title, placement, section, order, group) in PAGES.items():
        p = {"id": pid, "title": title, "placement": placement, "order": order, "html": True,
             "js": (folder / f"{stem}.js").exists()}
        if section:
            p["section"] = section
        if group:
            p["group"] = group
        if pid in ADVANCED_PAGES:
            p["advanced"] = True
        pages.append(p)
    return {"navStyle": "tabs", "startPage": "dashboard", "identify": True,
            "hardware": {"mode": "factory", "active": True},
            "sections": [{"id": "tester", "title": "Tester", "order": 10},
                         {"id": "admin", "title": "Administration", "order": 1000}],
            "pages": pages}


def status():
    uptime = 3 * 86400 + 5 * 3600 + 12 * 60 + int(time.time() - START)
    return {"device": {"name": DEVICE, "id": "3F2A1C", "project": "EBCTester", "version": VERSION, "idf": "v6.0.1",
                       "engine": "0.4.0", "engineGit": "v0.4.0", "chip": "ESP32-S3", "revision": 2, "uptime": uptime,
                       "heapFree": 8417340, "heapMin": 8102112, "stable": True},
            "modules": [{"name": n, "title": t, "state": s, "items": [{"label": a, "value": b} for a, b in items]}
                        for n, t, s, items in MODULES]}


def session():
    return {"device": DEVICE, "loginRequired": True, "authenticated": SCENARIO.get("auth", True),
            "utc": CLOCK_UTC + int(time.time() - START),
            "footer": {"copyright": "© 2026 Thomas Stoll", "version": VERSION, "connection": True}}


def storage():
    return {"formatAllowed": True, "media": [
        {"id": "sd", "title": "SD card", "configured": True, "mounted": True, "needsFormat": False, "formatting": False,
         "total": 31_902_400_512, "used": 43_319_296, "message": "Mounted"},
        {"id": "flash", "title": "Internal memory", "configured": True, "mounted": True, "needsFormat": False,
         "formatting": False, "total": 8_257_536, "used": 196_608, "message": "Mounted"}]}


def storage_list(q):
    medium = q.get("m", ["sd"])[0]
    path = q.get("path", [""])[0]
    t0 = CLOCK_UTC - 3600
    if medium == "sd" and path == "":
        return {"entries": [
            {"name": "languages", "dir": True, "size": 0, "mtime": t0 - 86400 * 9},
            {"name": "skins", "dir": True, "size": 0, "mtime": t0 - 86400 * 9},
            {"name": "ebc_a20.db", "dir": False, "size": 42_745_856, "mtime": t0},
            {"name": "ebc_a20.db.backup-2026-11-30", "dir": False, "size": 30_408_704, "mtime": t0 - 86400 * 10}],
            "truncated": False}
    if medium == "flash" and path == "":
        return {"entries": [{"name": "state", "dir": True, "size": 0, "mtime": t0}], "truncated": False}
    return {"entries": [], "truncated": False}


def ota():
    return {"phase": "idle", "message": "", "version": VERSION, "project": "EBCTester", "built": "Dec  9 2026 18:42:10",
            "slot": "ota_0", "slotSize": 4 * 1024 * 1024, "rollback": True, "pendingVerify": False, "rejected": "",
            "configured": True, "lastCheck": 7200, "available": True, "latest": "3.0.7",
            "notes": "Example release notes: improvements and bug fixes.", "size": 1_843_200, "done": 0, "total": 0,
            "generation": 1, "usbOnly": False, "usbVersion": "", "installUrl": "https://gemelon.github.io/EBCTester/",
            "upload": True}


def text_for(path):
    if path.endswith(".js"):
        return "application/javascript; charset=utf-8"
    if path.endswith(".css"):
        return "text/css; charset=utf-8"
    if path.endswith(".png"):
        return "image/png"
    return "text/html; charset=utf-8"


class Handler(BaseHTTPRequestHandler):
    def log_message(self, fmt, *args):
        pass

    def send(self, body, ctype="application/json; charset=utf-8", code=200):
        if not isinstance(body, (bytes, bytearray)):
            body = json.dumps(body).encode() if ctype.startswith("application/json") else body.encode()
        self.send_response(code)
        self.send_header("Content-Type", ctype)
        self.send_header("Content-Length", str(len(body)))
        self.send_header("Cache-Control", "no-store")
        self.end_headers()
        self.wfile.write(body)

    def file(self, path):
        self.send(Path(path).read_bytes(), text_for(str(path)))

    def do_GET(self):
        u = urlsplit(self.path)
        p, q = u.path, parse_qs(u.query)
        web = EC / "eng_web/web"
        if p == "/":
            return self.file(web / "index.html")
        if p in ("/app.js", "/app.css"):
            return self.file(web / p[1:])
        if p == "/skin.css":
            return self.file(ROOT / "main/brand/ebctester.css")
        if p == "/favicon.ico":
            return self.send(b"", "image/x-icon", 204)
        if p.startswith("/ext/"):
            name = p[5:]
            pid, ext = name.rsplit(".", 1)
            folder, stem, *_ = PAGES[pid]
            return self.file(folder / f"{stem}.{ext}")
        if p == "/ui/ebct/icon.png":
            return self.file(ROOT / "main/brand/brand_icon.png")
        if p == "/ui/ebct/logo.png":
            return self.file(ROOT / "main/brand/brand_logo.png")
        if p == "/ui/ebct/ebct.css":
            return self.file(ROOT / "main/brand/ebct.css")
        if p == "/ui/dashboard/chart.js":
            return self.file(C / "battery_dashboard/assets/chart.umd.js")
        if p == "/fixture/scenario":
            SCENARIO["name"] = q.get("name", ["idle"])[0]
            SCENARIO["auth"] = q.get("auth", ["1"])[0] == "1"
            return self.send({"ok": True})
        api = {
            "/api/session": session, "/api/ui": ui, "/api/status": status,
            "/api/settings": lambda: {"groups": [{"module": m, "title": t, "settings": s} for m, t, s in SETTINGS]},
            "/api/time": lambda: {"utc": CLOCK_UTC + int(time.time() - START), "source": "ntp"},
            "/api/i18n/languages": lambda: {"default": "en", "languages": [
                {"code": "en", "name": "English"}, {"code": "de", "name": "Deutsch"}]},
            "/api/i18n/catalog": lambda: {"parts": []},
            "/api/skins": lambda: {"active": "ebctester", "files": True, "skins": [
                {"name": "default", "title": "Default", "builtin": True, "complete": True, "compatible": True},
                {"name": "dark", "title": "Dark", "builtin": True, "complete": True, "compatible": True},
                {"name": "ebctester", "title": "EBCTester", "builtin": True, "complete": True, "compatible": True}]},
            "/api/led/roles": lambda: {"roles": ["system", "tester"], "max": 16, "functions": [
                {"id": "system", "title": "System"}, {"id": "tester", "title": "Tester"}, {"id": "off", "title": "Off"}]},
            "/api/storage": storage, "/api/ota": ota,
            "/api/tester/header": lambda: {"model": "EBC-A20", "connected": True, "framesOk": frames()},
            "/api/tester/status": tester_status, "/api/tester/settings": tester_settings,
            "/api/tester/catalog": lambda: {"databaseReady": True,
                                            "batteries": [r["label"] for r in rows("SELECT label FROM ebc_battery ORDER BY label COLLATE NOCASE")],
                                            "plans": [r["plan_name"] for r in rows("SELECT plan_name FROM ebc_test_plan ORDER BY plan_name")]},
            "/api/tester/resistance": resistance_status,
            "/api/tester/resistance/history": resistance_history,
            "/api/tester/db-check": lambda: {"state": "ok", "percent": 100, "elapsedS": 412, "problems": 0,
                                             "finishedAt": CLOCK_UTC - 86400 * 2, "databaseSize": 42_745_856,
                                             "message": "No problems found.", "canStart": True, "blockedReason": ""},
            "/api/mqtt/status": lambda: {"state": "disabled", "message": "Module is switched off."},
            "/api/mariadb/status": lambda: {"settings": {"enabled": False, "host": "", "port": 3306, "user": "ebc_a20_user",
                                                         "database": "ebc_a20", "intervalMinutes": 15, "passwordSet": False},
                                            "state": "disabled", "busy": False, "message": "", "schemaState": "disabled",
                                            "schemaMessage": "", "lastSuccess": 0, "lastAttempt": 0, "lastRuns": 0,
                                            "lastMeasurements": 0, "pendingRuns": 0, "serverVersion": "",
                                            "networkConnected": True, "databaseReady": True},
            "/api/db/runs": runs_list,
        }
        if p in api:
            return self.send(api[p]())
        if p == "/api/db/run":
            d = run_details(q["id"][0])
            return self.send(d) if d else self.send({"error": "Not found."}, code=404)
        if p == "/api/db/measurements":
            return self.send(measurements(q["id"][0], int(q.get("max", ["1500"])[0])))
        if p == "/api/test-runs":
            return self.send(test_runs(q))
        if p == "/api/storage/list":
            return self.send(storage_list(q))
        self.send({"error": "Not found."}, code=404)

    def do_POST(self):
        p = urlsplit(self.path).path
        if p == "/api/login":
            SCENARIO["auth"] = True
        self.send({"ok": True, "message": "Simulated."})


if __name__ == "__main__":
    ThreadingHTTPServer(("127.0.0.1", PORT), Handler).serve_forever()
