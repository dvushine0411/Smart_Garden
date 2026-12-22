#!/usr/bin/env python3
# =============================================================================
#  scenarios.py — Kiểm thử tích hợp TOÀN HỆ THỐNG trên máy tính
#
#  - Chạy firmware thật (src/*.cpp) đã build bằng shim (test/host/build/sim)
#  - Bật MQTT broker Mosquitto trong Docker
#  - Một client Python đóng vai ThingsBoard Cloud: trả lời attributes/request,
#    đẩy Shared Attributes, gửi Two-way RPC, nhận telemetry
#  - Điều khiển phần cứng ảo (đất, DHT, lửa, gas, thẻ RFID, Wi-Fi) và kiểm tra
#    mức chân relay / góc servo / còi thật sự được firmware xuất ra
#
#  Chạy:  python3 scenarios.py --sim ./build/sim            (toàn bộ)
#         python3 scenarios.py --sim ./build/sim-tsan --quick
#         python3 scenarios.py --only rfid,emergency
#  Yêu cầu: docker, pip install paho-mqtt
# =============================================================================
import argparse
import json
import os
import platform
import random
import re
import socket
import subprocess
import sys
import tempfile
import threading
import time
import traceback

try:
    import paho.mqtt.client as mqtt
except ImportError:
    print("Thieu paho-mqtt: pip install paho-mqtt")
    sys.exit(2)

SCALE = 4.0          # tốc độ thời gian ảo (sim chạy nhanh gấp SCALE lần)
LOG_DIR = None
SANITIZER_PATTERNS = ("WARNING: ThreadSanitizer", "ERROR: AddressSanitizer", "runtime error:",
                      "ERROR: LeakSanitizer", "WDT_TIMEOUT")


def real(sim_ms):
    return sim_ms / SCALE / 1000.0


def free_port():
    s = socket.socket()
    s.bind(("127.0.0.1", 0))
    p = s.getsockname()[1]
    s.close()
    return p


class TestFailure(Exception):
    pass


def check(cond, msg):
    if not cond:
        raise TestFailure(msg)


# -----------------------------------------------------------------------------
# MQTT broker (Docker)
# -----------------------------------------------------------------------------
class Broker:
    def __init__(self):
        self.port = random.randint(20000, 30000)
        self.name = f"sg-test-mosquitto-{os.getpid()}"
        self.confdir = tempfile.mkdtemp(prefix="sg_mosq_")
        with open(os.path.join(self.confdir, "mosquitto.conf"), "w") as f:
            f.write("listener 1883 0.0.0.0\nallow_anonymous true\nmax_keepalive 600\n")

    def start(self):
        # Docker Desktop/WSL đôi khi từ chối một số cổng (dải Windows giữ chỗ) -> thử cổng khác
        last = ""
        for attempt in range(8):
            subprocess.run(["docker", "rm", "-f", self.name], capture_output=True)
            r = subprocess.run(["docker", "run", "-d", "--name", self.name, "-p", f"127.0.0.1:{self.port}:1883",
                                "-v", f"{self.confdir}/mosquitto.conf:/mosquitto/config/mosquitto.conf:ro",
                                "eclipse-mosquitto:2"], capture_output=True, text=True)
            if r.returncode == 0:
                self.wait_ready()
                return
            last = r.stderr.strip()
            self.port = random.randint(20000, 30000)
        raise RuntimeError(f"Khong chay duoc Mosquitto trong Docker: {last}")

    def wait_ready(self, timeout=20):
        end = time.monotonic() + timeout
        while time.monotonic() < end:
            try:
                c = mqtt.Client(mqtt.CallbackAPIVersion.VERSION2, client_id="probe")
                c.connect("127.0.0.1", self.port, 5)
                c.disconnect()
                return
            except Exception:
                time.sleep(0.2)
        raise RuntimeError("Broker khong khoi dong duoc")

    def stop_service(self):
        subprocess.run(["docker", "stop", "-t", "0", self.name], check=True, capture_output=True)

    def start_service(self):
        subprocess.run(["docker", "start", self.name], check=True, capture_output=True)
        self.wait_ready()

    def remove(self):
        subprocess.run(["docker", "rm", "-f", self.name], capture_output=True)


# -----------------------------------------------------------------------------
# ThingsBoard giả
# -----------------------------------------------------------------------------
class FakeThingsBoard:
    _seq = 0
    instances = []

    def __init__(self, port):
        FakeThingsBoard._seq += 1
        FakeThingsBoard.instances.append(self)
        self.port = port
        self.lock = threading.Condition()
        self.shared = {}             # Shared Attributes "trên Cloud"
        self.client_attrs = {}
        self.telemetry = []          # [(t_real, dict)]
        self.attr_requests = []
        self.responses = {}
        self.auto_respond = True
        self.rpc_id = 100
        self.c = mqtt.Client(mqtt.CallbackAPIVersion.VERSION2, client_id=f"fake-tb-{os.getpid()}-{FakeThingsBoard._seq}")
        self.c.on_message = self._on_message
        self.c.on_connect = self._on_connect
        self.subscribed = False
        self.c.on_subscribe = self._on_subscribe
        self.c.reconnect_delay_set(0.2, 1)
        self.c.connect("127.0.0.1", port, 30)
        self.c.loop_start()
        # chờ SUBACK: tránh bỏ lỡ bản tin đầu tiên của thiết bị
        self.wait(lambda: self.subscribed, 5000 * SCALE, "fake TB subscribe")

    def _on_connect(self, c, u, flags, rc, props=None):
        c.subscribe([("v1/devices/me/telemetry", 1), ("v1/devices/me/attributes", 1),
                     ("v1/devices/me/attributes/request/+", 1), ("v1/devices/me/rpc/response/+", 1)])

    def _on_subscribe(self, c, u, mid, reason_codes, props=None):
        with self.lock:
            self.subscribed = True
            self.lock.notify_all()

    def _on_message(self, c, u, msg):
        t = msg.topic
        try:
            payload = json.loads(msg.payload.decode())
        except Exception:
            payload = msg.payload.decode(errors="replace")
        with self.lock:
            if t == "v1/devices/me/telemetry":
                self.telemetry.append((time.monotonic(), payload))
            elif t == "v1/devices/me/attributes":
                if isinstance(payload, dict) and "fw_version" in payload:
                    self.client_attrs.update(payload)
            elif t.startswith("v1/devices/me/attributes/request/"):
                rid = t.rsplit("/", 1)[1]
                self.attr_requests.append(payload)
                if self.auto_respond:
                    keys = payload.get("sharedKeys", "").split(",")
                    resp = {"shared": {k: v for k, v in self.shared.items() if k in keys}}
                    self.c.publish(f"v1/devices/me/attributes/response/{rid}", json.dumps(resp), qos=1)
            elif t.startswith("v1/devices/me/rpc/response/"):
                self.responses[int(t.rsplit("/", 1)[1])] = (time.monotonic(), payload)
            self.lock.notify_all()

    def wait(self, pred, timeout_sim_ms, what):
        end = time.monotonic() + real(timeout_sim_ms)
        with self.lock:
            while not pred():
                left = end - time.monotonic()
                if left <= 0:
                    raise TestFailure(f"Het thoi gian cho: {what}")
                self.lock.wait(min(left, 0.05))

    def rpc(self, method, params=None, timeout_sim_ms=4000, raw=None):
        with self.lock:
            self.rpc_id += 1
            rid = self.rpc_id
        body = raw if raw is not None else json.dumps({"method": method, "params": params if params is not None else {}})
        t0 = time.monotonic()
        self.c.publish(f"v1/devices/me/rpc/request/{rid}", body, qos=1)
        self.wait(lambda: rid in self.responses, timeout_sim_ms, f"RPC {method}")
        t1, resp = self.responses[rid]
        return resp, (t1 - t0) * 1000.0 * SCALE   # độ trễ quy về ms ảo

    def push_attrs(self, d):
        with self.lock:
            self.shared.update(d)
        self.c.publish("v1/devices/me/attributes", json.dumps(d), qos=1)

    def mark(self):
        with self.lock:
            return len(self.telemetry)

    def latest(self):
        with self.lock:
            return dict(self.telemetry[-1][1]) if self.telemetry else {}

    def wait_telemetry(self, pred, timeout_sim_ms, what, since=0):
        found = {}

        def p():
            for _, d in self.telemetry[since:]:
                if pred(d):
                    found["d"] = d
                    return True
            return False
        self.wait(p, timeout_sim_ms, what)
        return found["d"]

    def close(self):
        if self in FakeThingsBoard.instances:
            FakeThingsBoard.instances.remove(self)
        try:
            self.c.disconnect()
            self.c.loop_stop()
        except Exception:
            pass


# -----------------------------------------------------------------------------
# Firmware giả lập
# -----------------------------------------------------------------------------
class Sim:
    def __init__(self, binary, nvs_file, port, name):
        self.binary = binary
        self.nvs = nvs_file
        self.port = port
        self.name = name
        self.lines = []
        self.cv = threading.Condition()
        self.proc = None
        self.logf = open(os.path.join(LOG_DIR, f"{name}.log"), "a")

    def start(self):
        env = dict(os.environ, SIM_TIME_SCALE=str(SCALE), SIM_NVS_FILE=self.nvs,
                   SIM_MQTT_HOST="127.0.0.1", SIM_MQTT_PORT=str(self.port),
                   TSAN_OPTIONS="halt_on_error=0 second_deadlock_stack=1",
                   ASAN_OPTIONS="detect_leaks=0")
        with self.cv:
            self.lines = []
        cmd = [self.binary]
        if "tsan" in os.path.basename(self.binary):
            # TSan + ASLR entropy cao trên kernel mới -> "unexpected memory mapping": tắt ASLR cho tiến trình sim
            cmd = ["setarch", platform.machine(), "-R", self.binary]
        self.proc = subprocess.Popen(cmd, stdin=subprocess.PIPE, stdout=subprocess.PIPE,
                                     stderr=subprocess.STDOUT, env=env, bufsize=0)
        threading.Thread(target=self._reader, daemon=True).start()
        self.wait_line(r"\[BOOT\] auto_mode=", 5000, "boot")

    def _reader(self):
        for raw in iter(self.proc.stdout.readline, b""):
            line = raw.decode(errors="replace").rstrip("\n")
            self.logf.write(line + "\n")
            self.logf.flush()
            with self.cv:
                self.lines.append(line)
                self.cv.notify_all()

    def send(self, line):
        self.proc.stdin.write((line + "\n").encode())
        self.proc.stdin.flush()

    def hw(self, cmd):
        self.send("@hw " + cmd)

    def mark(self):
        with self.cv:
            return len(self.lines)

    def wait_line(self, pattern, timeout_sim_ms, what=None, since=0):
        rx = re.compile(pattern)
        end = time.monotonic() + real(timeout_sim_ms)
        with self.cv:
            while True:
                for line in self.lines[since:]:
                    m = rx.search(line)
                    if m:
                        return m
                left = end - time.monotonic()
                if left <= 0:
                    raise TestFailure(f"Khong thay dong log '{what or pattern}'")
                self.cv.wait(min(left, 0.05))

    def count(self, pattern, since=0, until=None):
        rx = re.compile(pattern)
        with self.cv:
            return sum(1 for l in self.lines[since:until] if rx.search(l))

    def dump(self):
        m = self.mark()
        self.hw("dump")
        mm = self.wait_line(r"@hwstate (\{.*\})", 2000 * SCALE, "dump", since=m)
        return json.loads(mm.group(1))

    def wait_state(self, pred, timeout_sim_ms, what):
        end = time.monotonic() + real(timeout_sim_ms)
        while True:
            st = self.dump()
            if pred(st):
                return st
            if time.monotonic() > end:
                raise TestFailure(f"Phan cung khong dat trang thai: {what} (cuoi: {st})")
            time.sleep(0.03)

    def sleep(self, sim_ms):
        time.sleep(real(sim_ms))

    def buzzer_rises(self, since, until=None):
        return self.count(r"@hw pin 25=1", since, until)

    def stop(self):
        if self.proc and self.proc.poll() is None:
            try:
                self.hw("quit")
                self.proc.wait(timeout=5)
            except Exception:
                self.proc.kill()
                self.proc.wait()
        return self.proc.returncode if self.proc else None

    def problems(self):
        with self.cv:
            return [l for l in self.lines if any(p in l for p in SANITIZER_PATTERNS)]


# -----------------------------------------------------------------------------
# Kịch bản
# -----------------------------------------------------------------------------
class Ctx:
    def __init__(self, args, broker):
        self.args = args
        self.broker = broker
        self.tmp = tempfile.mkdtemp(prefix="sg_nvs_")
        self.sims = []

    def new(self, name, nvs=None, preset_shared=None, start=True):
        tb = FakeThingsBoard(self.broker.port)
        if preset_shared:
            tb.shared.update(preset_shared)
        sim = Sim(self.args.sim, nvs or os.path.join(self.tmp, f"{name}.bin"), self.broker.port, name)
        self.sims.append(sim)
        if start:
            sim.start()
        return sim, tb


TELEMETRY_KEYS = ["temperature", "humidity", "soil_moisture", "soil_raw", "gas_raw", "gas_detected",
                  "flame_detected", "pump_state", "pump_reason", "gate_state", "gate_reason", "auto_mode",
                  "emergency", "alarm_active", "sensor_fault_dht", "sensor_fault_soil", "uptime_s", "rssi"]


def t_boot_and_contract(ctx):
    sim, tb = ctx.new("boot")
    sim.wait_line(r"Da ket noi ThingsBoard", 8000, "MQTT connected")
    tb.wait(lambda: tb.attr_requests, 3000, "attributes/request")
    req = tb.attr_requests[0]
    keys = req["sharedKeys"].split(",")
    for k in ["auto_mode", "soil_low", "soil_high", "temp_high", "gas_threshold", "gate_auto_close_ms",
              "max_pump_run_ms", "pump_cooldown_ms", "safety_pump_on_fire", "auto_open_gate_on_emergency"]:
        check(k in keys, f"sharedKeys thieu {k}")
    tb.wait(lambda: "fw_version" in tb.client_attrs, 3000, "client attributes")
    check(tb.client_attrs["active_soil_low"] == 40, "active_soil_low")
    check(tb.client_attrs["mac"] == "24:6F:28:AB:CD:EF", "mac")
    d = tb.wait_telemetry(lambda d: "soil_moisture" in d and "temperature" in d, 6000, "telemetry day du")
    for k in TELEMETRY_KEYS:
        check(k in d, f"telemetry thieu {k}")
    check(d["pump_state"] is False and d["gate_state"] == "CLOSED" and d["auto_mode"] is True, f"gia tri {d}")
    check(d["soil_moisture"] == 50 and d["temperature"] == 28.0, f"cam bien {d}")
    # Nhịp định kỳ ~3 s ảo khi không có sự kiện
    m = tb.mark()
    sim.sleep(16000)
    n = tb.mark() - m
    check(4 <= n <= 7, f"so ban tin dinh ky trong 16 s = {n} (mong doi ~5)")
    # client ID theo MAC: dòng log
    sim.wait_line(r"clientId=smartgarden-246f28abcdef", 100, "client id")


def t_shared_attr_sync_on_connect(ctx):
    sim, tb = ctx.new("attrsync", preset_shared={"soil_low": 30, "soil_high": 70, "gas_threshold": 1500,
                                                 "safety_pump_on_fire": True, "temp_high": "33.5"})
    sim.wait_line(r"Shared attributes \(dong bo\)", 8000, "ap dung attributes")
    cfg, _ = tb.rpc("getConfig")
    check(cfg["soil_low"] == 30 and cfg["soil_high"] == 70 and cfg["gas_threshold"] == 1500, f"cfg {cfg}")
    check(cfg["safety_pump_on_fire"] is True and abs(cfg["temp_high"] - 33.5) < 0.01, f"cfg {cfg}")
    tb.wait(lambda: tb.client_attrs.get("active_soil_low") == 30, 3000, "client attr cap nhat")
    # Đẩy cập nhật trực tiếp + kiểm tra clamp/ràng buộc chéo
    tb.push_attrs({"soil_low": 95, "gate_auto_close_ms": 50})
    tb.wait(lambda: tb.client_attrs.get("active_soil_low") == 90, 3000, "clamp soil_low=90")
    check(tb.client_attrs["active_soil_high"] == 96, f"soil_high tu dich {tb.client_attrs['active_soil_high']}")
    check(tb.client_attrs["active_gate_auto_close_ms"] == 1000, "clamp gate_auto_close_ms")


def t_rpc_roundtrip(ctx):
    sim, tb = ctx.new("rpc")
    sim.wait_line(r"Da ket noi ThingsBoard", 8000)
    r, _ = tb.rpc("getAutoMode")
    check(r is True, f"getAutoMode {r}")
    r, lat = tb.rpc("setAutoMode", False)
    check(r == {"ok": True, "auto_mode": False}, f"setAutoMode {r}")
    check(lat < 600, f"do tre RPC setter {lat:.0f} ms ao")
    tb.wait_telemetry(lambda d: d.get("mode") == "MANUAL", 2000, "telemetry MANUAL")
    r, lat = tb.rpc("setPump", True)
    check(r == {"ok": True, "pump_state": True}, f"setPump {r}")
    sim.wait_state(lambda s: s["pump_on"] and s["relay_pin"] == 0, 1000, "relay ON (active-LOW)")
    r, _ = tb.rpc("getPumpState")
    check(r is True, "getPumpState")
    r, _ = tb.rpc("setPump", {"value": False})
    check(r["pump_state"] is False, f"setPump off {r}")
    sim.wait_state(lambda s: not s["pump_on"] and s["relay_pin"] == 1, 1000, "relay OFF")
    m = sim.mark()
    r, _ = tb.rpc("setGate", "PULSE")
    check(r == {"ok": True, "gate_state": "OPEN"}, f"setGate {r}")
    sim.wait_line(r"@hw servo 90", 1500, "servo 90", since=m)
    r, _ = tb.rpc("getGateState")
    check(r is True, "getGateState")
    sim.wait_line(r"@hw servo 0 ", 6000, "servo tu dong ve 0", since=m)
    r, _ = tb.rpc("getGateState")
    check(r is False, "gate closed")
    r, _ = tb.rpc("setGate", True)
    check(r["gate_state"] == "OPEN", "setGate true=PULSE")
    r, _ = tb.rpc("setGate", "CLOSE")
    check(r["gate_state"] == "CLOSED", "setGate CLOSE")
    r, _ = tb.rpc("doMagic")
    check(r == {"ok": False, "error": "UNKNOWN_METHOD"}, f"unknown {r}")
    r, _ = tb.rpc(None, raw="{not json")
    check(r["ok"] is False, f"malformed {r}")
    r, _ = tb.rpc("setPump", "maybe")
    check(r == {"ok": False, "error": "BAD_PARAM"}, f"bad param {r}")
    st, _ = tb.rpc("getSystemState")
    check(st["mode"] == "MANUAL" and "fault_lock" in st, f"getSystemState {st}")
    r, _ = tb.rpc("setConfig", {"soil_low": 33, "bogus": 1})
    check(r["ok"] is True, f"setConfig {r}")
    cfg, _ = tb.rpc("getConfig")
    check(cfg["soil_low"] == 33, "setConfig ap dung")


def t_auto_irrigation(ctx):
    sim, tb = ctx.new("irrigation")
    sim.wait_line(r"Da ket noi ThingsBoard", 8000)
    m = tb.mark()
    sim.hw("soil_raw 3000")      # ~11% -> khô
    sim.wait_state(lambda s: s["pump_on"], 3000, "bom bat khi dat kho")
    d = tb.wait_telemetry(lambda d: d.get("pump_state") is True, 1500, "telemetry pump_state", since=m)
    check(d["pump_reason"] == "AUTO_SOIL" and d["soil_moisture"] == 11, f"{d}")
    sim.hw("soil_raw 2300")      # 50%: giữa ngưỡng -> vẫn bơm (hysteresis)
    sim.sleep(3000)
    check(sim.dump()["pump_on"], "hysteresis: van bom o 50%")
    sim.hw("soil_raw 1600")      # ~89% -> tắt
    sim.wait_state(lambda s: not s["pump_on"], 3000, "bom tat khi du am")
    sim.hw("soil_raw 3000")
    d = tb.wait_telemetry(lambda d: d.get("pump_reason") == "COOLDOWN", 4000, "COOLDOWN", since=tb.mark())
    check(not sim.dump()["pump_on"], "cooldown: chua bat lai")
    sim.wait_state(lambda s: s["pump_on"], 12000, "bom bat lai sau cooldown")
    # Nhiệt độ cao + ngưỡng giữa
    sim.hw("soil_raw 1600")
    sim.wait_state(lambda s: not s["pump_on"], 3000, "tat")
    sim.hw("dht 38 40")
    sim.hw("soil_raw 2380")     # ~46% < 52 (ngưỡng giữa) -> tưới vì nóng
    d = tb.wait_telemetry(lambda d: d.get("pump_reason") == "AUTO_TEMP", 16000, "AUTO_TEMP", since=tb.mark())


def t_dry_run_lock(ctx):
    sim, tb = ctx.new("dryrun", preset_shared={"max_pump_run_ms": 2000, "pump_cooldown_ms": 1000})
    sim.wait_line(r"Shared attributes \(dong bo\)", 8000)
    sim.hw("soil_raw 3600")     # cảm biến kẹt khô: không bao giờ ẩm lên
    sim.wait_line(r"FAULT_LOCK", 20000, "FAULT_LOCK sau 3 chu ky")
    d = tb.wait_telemetry(lambda d: d.get("pump_reason") == "FAULT_LOCK", 2000, "telemetry FAULT_LOCK")
    starts = sim.count(r"BOM BAT \(AUTO_SOIL\)")
    check(starts == 3, f"so lan bat bom truoc khi khoa = {starts}")
    sim.sleep(5000)
    check(not sim.dump()["pump_on"], "da khoa thi khong bom")
    r, _ = tb.rpc("clearFault")
    check(r["ok"] is True, "clearFault")
    sim.wait_state(lambda s: s["pump_on"], 2000, "bom chay lai sau clearFault")


def access_events(tb, since):
    with tb.lock:
        return [x["access_event"] for x in (m[1] if isinstance(m, tuple) else m for m in tb.telemetry[since:]) if "access_event" in x]


def t_rfid(ctx):
    sim, tb = ctx.new("rfid")
    sim.wait_line(r"Da ket noi ThingsBoard", 8000)
    sim.sleep(500)
    m = sim.mark()
    tm = tb.mark()
    sim.hw("card A3 4F 12 9B")
    sim.wait_line(r"@hw servo 90", 1500, "servo mo", since=m)
    d = tb.wait_telemetry(lambda d: d.get("gate_reason") == "RFID_ALLOW", 1500, "RFID_ALLOW", since=tm)
    check(d["last_uid"] == "A3 4F 12 9B" and d["last_uid_valid"] is True, f"{d}")
    sim.wait_line(r"@hw servo 0 ", 6000, "servo tu dong dong", since=m)
    check(sim.buzzer_rises(m) == 1, f"bip hop le = {sim.buzzer_rises(m)} (mong doi 1)")
    # Thẻ lạ
    m = sim.mark()
    tm = tb.mark()
    sim.hw("card 11:22:33:44")
    d = tb.wait_telemetry(lambda d: d.get("gate_reason") == "RFID_DENY", 1500, "RFID_DENY", since=tm)
    check(d["last_uid_valid"] is False, "deny")
    sim.sleep(1500)
    check(sim.buzzer_rises(m) == 3, f"bip tu choi = {sim.buzzer_rises(m)} (mong doi 3)")
    check(sim.count(r"@hw servo 90", m) == 0, "the la khong duoc mo cong")
    # Thêm thẻ qua RPC rồi quẹt lại
    r, _ = tb.rpc("addCard", "11 22 33 44")
    check(r == {"ok": True, "uid": "11 22 33 44", "count": 2}, f"addCard {r}")
    cards, _ = tb.rpc("listCards")
    check("11 22 33 44" in cards, f"listCards {cards}")
    sim.sleep(2500)    # vượt RFID_REPEAT_GUARD_MS
    m = sim.mark()
    sim.hw("card 11223344")
    sim.wait_line(r"@hw servo 90", 1500, "the moi duoc mo", since=m)
    r, _ = tb.rpc("removeCard", "11 22 33 44")
    check(r["ok"] is True and r["count"] == 1, f"removeCard {r}")
    r, _ = tb.rpc("removeCard", "11 22 33 44")
    check(r == {"ok": False, "error": "NOT_FOUND", "uid": "11 22 33 44"}, f"removeCard 2 {r}")
    r, _ = tb.rpc("addCard", "zz")
    check(r["error"] == "BAD_UID", f"addCard bad {r}")
    # Thẻ để yên trên đầu đọc: chỉ tính 1 lần
    sim.sleep(4500)
    m = sim.mark()
    sim.hw("cardhold A3 4F 12 9B")
    sim.sleep(6000)
    n = sim.count(r"RFID HOP LE", m)
    sim.hw("cardremove")
    check(n == 1, f"the de yen bi doc lap {n} lan")
    # Mỗi lần quẹt = đúng 1 access_event, kể cả cùng thẻ quẹt lại
    tm = tb.mark()
    for _ in range(2):
        sim.sleep(2500)
        sim.hw("card A3 4F 12 9B")
    sim.sleep(1500)
    ev = access_events(tb, tm)
    check([(e["uid"], e["ok"]) for e in ev] == [("A3 4F 12 9B", True)] * 2, f"access_event {ev}")


def t_emergency_flame(ctx):
    sim, tb = ctx.new("flame")
    sim.wait_line(r"Da ket noi ThingsBoard", 8000)
    sim.hw("soil_raw 3000")
    sim.wait_state(lambda s: s["pump_on"], 3000, "dang tuoi")
    m = sim.mark()
    tm = tb.mark()
    t0 = sim.dump()["t"]
    sim.hw("flame 1")
    sim.wait_line(r"KHAN CAP: LUA", 1000, "vao khan cap", since=m)
    st = sim.wait_state(lambda s: not s["pump_on"], 500, "dung bom khi khan cap")
    check(st["t"] - t0 < 600, f"phan ung khan cap cham {st['t'] - t0} ms")
    sim.wait_line(r"@hw servo 90", 1000, "mo cong thoat hiem", since=m)
    d = tb.wait_telemetry(lambda d: d.get("emergency") is True, 1500, "telemetry emergency", since=tm)
    check(d["flame_detected"] and d["gate_reason"] == "EMERGENCY" and d["mode"] == "EMERGENCY", f"{d}")
    sim.sleep(2000)
    check(sim.buzzer_rises(m) >= 3, "coi hu lien tuc")
    r, _ = tb.rpc("setPump", True)
    check(r == {"ok": False, "error": "EMERGENCY_ACTIVE", "pump_state": False}, f"setPump bi chan {r}")
    r, _ = tb.rpc("setGate", "CLOSE")
    check(r["error"] == "EMERGENCY_ACTIVE", "setGate CLOSE bi chan")
    r, _ = tb.rpc("silenceAlarm", 10)
    check(r["ok"] is True, "silenceAlarm")
    sim.sleep(300)
    m2 = sim.mark()
    sim.sleep(3000)
    check(sim.buzzer_rises(m2) == 0, "da tat tieng")
    check(tb.latest().get("alarm_muted") is True and tb.latest().get("emergency") is True, "van bao dong")
    # Hết lửa -> 3 s sau mới thoát
    m3 = sim.mark()
    sim.hw("flame 0")
    sim.wait_line(r"Het khan cap", 5000, "thoat khan cap", since=m3)
    sim.wait_line(r"@hw servo 0 ", 7000, "cong tu dong sau khan cap", since=m3)
    # Bật safety_pump_on_fire từ Cloud -> có lửa thì bơm
    tb.push_attrs({"safety_pump_on_fire": True})
    sim.wait_line(r"Cau hinh thay doi", 2000, "ap dung safety_pump_on_fire", since=m3)
    sim.hw("soil_raw 1600")
    sim.sleep(3000)
    sim.hw("flame 1")
    d = tb.wait_telemetry(lambda d: d.get("pump_reason") == "FIRE_SAFETY", 2000, "FIRE_SAFETY", since=tb.mark())
    sim.wait_state(lambda s: s["pump_on"], 1000, "relay bom chua chay")
    sim.hw("flame 0")


def t_gas(ctx):
    sim, tb = ctx.new("gas", preset_shared={"safety_pump_on_fire": True}, start=False)
    sim.start()
    sim.hw("gas_raw 2500")     # vượt ngưỡng ngay lúc cấp nguồn
    sim.sleep(8000)
    check(sim.count(r"KHAN CAP") == 0, "khong bao dong trong thoi gian lam nong")
    d = tb.wait_telemetry(lambda d: d.get("gas_warmup") is True, 3000, "gas_warmup")
    sim.wait_line(r"KHAN CAP: GAS", 16000, "phat hien gas sau khi lam nong")
    d = tb.wait_telemetry(lambda d: d.get("gas_detected") is True, 2000, "telemetry gas")
    check(d["gas_raw"] == 2500 and d["gas_warmup"] is False, f"{d}")
    check(not sim.dump()["pump_on"], "ro gas khong bat bom")
    sim.wait_line(r"@hw servo 90", 1500, "mo cong thoat khi")
    m = sim.mark()
    sim.hw("gas_raw 1750")      # trong vùng trễ (1700..1800) -> vẫn báo
    sim.sleep(5000)
    check(sim.count(r"Het khan cap", m) == 0, "hysteresis gas")
    sim.hw("gas_raw 1600")
    sim.wait_line(r"Het khan cap", 5000, "het gas", since=m)


def t_offline_first(ctx):
    sim, tb = ctx.new("offline")
    sim.wait_line(r"Da ket noi ThingsBoard", 8000)
    m = sim.mark()
    sim.hw("wifi 0")
    sim.wait_line(r"Mat ket noi Wi-Fi", 8000, "mat wifi", since=m)
    sim.sleep(500)
    tm = tb.mark()
    sim.hw("soil_raw 3000")
    sim.wait_state(lambda s: s["pump_on"], 3000, "tuoi tu dong khi offline")
    sim.hw("card A3 4F 12 9B")
    sim.wait_line(r"@hw servo 90", 1500, "quet the khi offline", since=m)
    sim.send("gate close")
    sim.wait_line(r"\[CLI\] OK cong = DONG", 2000, "CLI khi offline", since=m)
    sim.sleep(6000)
    check(tb.mark() == tm, "khong co telemetry khi mat mang")
    req_before = len(tb.attr_requests)
    sim.hw("wifi 1")
    sim.wait_line(r"Da ket noi ThingsBoard", 12000, "ket noi lai", since=m)
    d = tb.wait_telemetry(lambda d: True, 3000, "telemetry sau ket noi lai", since=tm)
    check(d["pump_state"] is True, f"telemetry phan anh trang thai moi nhat {d}")
    check(len(tb.attr_requests) > req_before, "gui lai attributes/request khi ket noi lai")
    sim.sleep(1500)
    ev = access_events(tb, tm)
    check(len(ev) == 1 and ev[0]["age_ms"] >= 5000, f"the quet khi offline duoc gui bu {ev}")


def t_shadow_sync(ctx):
    sim, tb = ctx.new("shadow", preset_shared={"soil_low": 30, "auto_mode": True})
    sim.wait_line(r"Shared attributes \(dong bo\)", 8000)
    m = sim.mark()
    sim.send("set soil_low 45")                 # đổi local qua CLI
    sim.wait_line(r"\[CLI\] OK", 2000, "CLI set", since=m)
    r, _ = tb.rpc("setAutoMode", False)         # đổi local qua RPC
    # Khi thiết bị offline, Cloud đổi soil_high
    sim.hw("wifi 0")
    sim.wait_line(r"Mat ket noi Wi-Fi", 8000, since=m)
    with tb.lock:
        tb.shared["soil_high"] = 80
    sim.hw("wifi 1")
    sim.wait_line(r"Da ket noi ThingsBoard", 12000, since=m)
    sim.wait_line(r"Shared attributes \(dong bo\)", 3000, "dong bo lai", since=m)
    sim.sleep(1000)
    cfg, _ = tb.rpc("getConfig")
    check(cfg["soil_low"] == 45, f"thay doi local soil_low bi ghi de: {cfg['soil_low']}")
    check(cfg["auto_mode"] is False, "thay doi local auto_mode bi ghi de")
    check(cfg["soil_high"] == 80, f"thay doi Cloud khi offline khong duoc ap dung: {cfg['soil_high']}")


def t_persistence(ctx):
    nvs = os.path.join(ctx.tmp, "persist.bin")
    sim, tb = ctx.new("persist1", nvs=nvs)
    sim.wait_line(r"Da ket noi ThingsBoard", 8000)
    sim.send("set soil_low 33")
    sim.send("card add DE AD BE EF")
    tb.rpc("setAutoMode", False)
    tb.rpc("calibrateSoil", {"dry": 3500, "wet": 1300})
    sim.wait_line(r"\[NVS\] Da luu", 3000, "ghi NVS")
    sim.sleep(1500)
    sim.stop()
    tb.close()
    sim2, tb2 = ctx.new("persist2", nvs=nvs)
    sim2.wait_line(r"Da nap cau hinh tu NVS", 100)
    sim2.wait_line(r"Da nap 2 the RFID", 100)
    sim2.wait_line(r"Da ket noi ThingsBoard", 8000)
    cfg, _ = tb2.rpc("getConfig")
    check(cfg["soil_low"] == 33 and cfg["auto_mode"] is False, f"{cfg}")
    check(cfg["soil_adc_dry"] == 3500 and cfg["soil_adc_wet"] == 1300, f"{cfg}")
    cards, _ = tb2.rpc("listCards")
    check(cards == ["A3 4F 12 9B", "DE AD BE EF"], f"{cards}")
    # lệnh reboot
    sim2.send("reboot")
    sim2.proc.wait(timeout=5)
    check(sim2.proc.returncode == 3, "reboot -> ESP.restart()")


def t_cli(ctx):
    sim, tb = ctx.new("cli")
    m = sim.mark()
    sim.hw("soil_raw 3300")
    sim.sleep(2500)
    sim.send("calib dry")
    sim.wait_line(r"Do duoc raw=3300", 2000, "calib dry", since=m)
    sim.hw("soil_raw 1350")
    sim.sleep(2500)
    sim.send("calib wet")
    sim.wait_line(r"Do duoc raw=1350", 2000, "calib wet", since=m)
    sim.send("config")
    sim.wait_line(r"soil_adc_dry\s+= 3300", 2000, "dry luu", since=m)
    sim.wait_line(r"soil_adc_wet\s+= 1350", 2000, "wet luu", since=m)
    sim.hw("soil_raw 3250")
    sim.sleep(2500)
    sim.send("calib wet")                       # chênh < 200 so với dry -> từ chối
    sim.wait_line(r"LOI: BAD_CALIB", 2000, "tu choi hieu chuan sai", since=m)
    sim.send("set soil_low 999")
    sim.wait_line(r"Canh bao: soil_low ngoai", 2000, since=m)
    sim.send("set nope 1")
    sim.wait_line(r"Dung: set <khoa>", 2000, since=m)
    sim.send("flyaway")
    sim.wait_line(r"Lenh khong ro: 'flyaway'", 2000, since=m)
    sim.send("x" * 300)
    sim.wait_line(r"Dong lenh qua dai", 2000, since=m)
    sim.hw("card 99 88 77 66")
    sim.wait_line(r"RFID TU CHOI: 99 88 77 66", 2000, since=m)
    sim.send("card add-last")
    sim.wait_line(r"OK them the 99 88 77 66 \(tong 2\)", 2000, since=m)
    sim.send("card list")
    sim.wait_line(r"2\. 99 88 77 66", 2000, since=m)
    sim.send("reset-config")
    sim.wait_line(r"OK da khoi phuc mac dinh", 2000, since=m)
    sim.send("sim soil 20")
    d = tb.wait_telemetry(lambda d: d.get("sim_active") is True, 4000, "sim_active")
    sim.wait_state(lambda s: s["pump_on"], 13000, "sim soil -> bom (sau cooldown toi da 10 s)")
    sim.send("sim off")
    sim.send("pump off")
    sim.send("auto off")
    sim.wait_line(r"OK da cap nhat cau hinh \(che do MANUAL\)", 2000, since=m)
    sim.send("pump on")
    sim.wait_line(r"OK bom = BAT", 2000, since=m)
    sim.send("status")
    sim.wait_line(r"Bom\s+: BAT \(MANUAL\)", 2000, "status", since=m)
    sim.send("sim flame 1")
    sim.wait_line(r"KHAN CAP: LUA", 2000, since=m)
    sim.send("alarm mute 5")
    sim.wait_line(r"OK tat tieng 5 s", 2000, since=m)
    sim.send("sim flame off")
    sim.wait_line(r"Het khan cap", 6000, since=m)


def t_sensor_faults(ctx):
    sim, tb = ctx.new("faults")
    sim.wait_line(r"Da ket noi ThingsBoard", 8000)
    sim.hw("dht fail")
    d = tb.wait_telemetry(lambda d: d.get("sensor_fault_dht") is True, 12000, "sensor_fault_dht", since=tb.mark())
    check("temperature" not in d, "khong gui temperature khi loi")
    sim.hw("dht 27 55")
    tb.wait_telemetry(lambda d: d.get("sensor_fault_dht") is False and d.get("temperature") == 27.0, 6000, "DHT hoi phuc", since=tb.mark())
    sim.hw("soil_raw 3000")
    sim.wait_state(lambda s: s["pump_on"], 3000, "dang tuoi")
    sim.hw("soil_raw 4095")       # rút cảm biến
    d = tb.wait_telemetry(lambda d: d.get("sensor_fault_soil") is True, 8000, "soil fault", since=tb.mark())
    sim.wait_state(lambda s: not s["pump_on"], 1000, "dung bom khi cam bien dat loi")
    check(tb.wait_telemetry(lambda d: d.get("pump_reason") == "FAULT_LOCK", 2000, "FAULT_LOCK") is not None, "")
    sim.hw("soil_raw 2300")
    sim.hw("soil_noise 900")      # chân ADC thả nổi
    sim.sleep(5000)
    check(tb.latest().get("sensor_fault_soil") is True, "phat hien chan ADC tha noi")
    sim.hw("soil_noise 10")
    tb.wait_telemetry(lambda d: d.get("sensor_fault_soil") is False, 6000, "dat hoi phuc", since=tb.mark())


def t_broker_outage(ctx):
    sim, tb = ctx.new("outage")
    sim.wait_line(r"Da ket noi ThingsBoard", 8000)
    m = sim.mark()
    tb.close()
    ctx.broker.stop_service()
    try:
        sim.wait_line(r"Mat ket noi MQTT", 60000, "phat hien mat MQTT", since=m)
        sim.hw("soil_raw 3000")
        sim.wait_state(lambda s: s["pump_on"], 3000, "logic local van chay khi mat broker")
        sim.sleep(11000)
        retries = sim.count(r"Ket noi thingsboard.cloud", m)
        check(2 <= retries <= 4, f"so lan thu lai trong ~11 s = {retries} (backoff 5 s)")
    finally:
        ctx.broker.start_service()
    tb2 = FakeThingsBoard(ctx.broker.port)
    m2 = sim.mark()
    sim.wait_line(r"Da ket noi ThingsBoard", 15000, "ket noi lai broker", since=m)
    d = tb2.wait_telemetry(lambda d: "pump_state" in d, 7000, "telemetry sau khi broker song lai")
    # telemetry đầu tiên sau kết nối lại phải khớp trạng thái relay thật
    sim.sleep(300)
    check(d["pump_state"] == sim.dump()["pump_on"] or sim.count(r"BOM (BAT|TAT)", m2) > 0, f"telemetry lech phan cung {d}")
    tb2.close()


def t_rc522_unplug(ctx):
    sim, tb = ctx.new("rc522")
    sim.wait_line(r"Da ket noi ThingsBoard", 8000)
    m = sim.mark()
    sim.hw("rc522 0")
    sim.wait_line(r"RC522 khong phan hoi", 12000, "health check phat hien", since=m)
    tb.wait_telemetry(lambda d: d.get("rfid_ready") is False, 2000, "rfid_ready false", since=tb.mark())
    sim.hw("rc522 1")
    sim.wait_line(r"RC522 san sang", 7000, "tu khoi tao lai", since=m)
    m2 = sim.mark()
    sim.hw("card A3 4F 12 9B")
    sim.wait_line(r"@hw servo 90", 1500, "doc the sau khi cam lai", since=m2)


def t_rpc_burst(ctx):
    sim, tb = ctx.new("burst")
    sim.wait_line(r"Da ket noi ThingsBoard", 8000)
    ids = []
    for i in range(40):
        with tb.lock:
            tb.rpc_id += 1
            rid = tb.rpc_id
        method = ["setGate", "getGateState", "getSystemState", "setPump", "listCards"][i % 5]
        params = {"setGate": "OPEN" if i % 2 else "CLOSE", "setPump": bool(i % 2)}.get(method, {})
        tb.c.publish(f"v1/devices/me/rpc/request/{rid}", json.dumps({"method": method, "params": params}), qos=1)
        ids.append(rid)
    tb.wait(lambda: all(i in tb.responses for i in ids), 15000, "tat ca 40 RPC duoc tra loi")
    busy = sum(1 for i in ids if isinstance(tb.responses[i][1], dict) and tb.responses[i][1].get("error") == "BUSY")
    check(busy == 0, f"{busy} RPC bi BUSY")
    r, _ = tb.rpc("getSystemState")
    check("uptime_s" in r, "van khoe sau burst")


def t_telemetry_rate(ctx):
    sim, tb = ctx.new("rate", preset_shared={"telemetry_interval_ms": 10000})
    sim.wait_line(r"Shared attributes \(dong bo\)", 8000)
    sim.sleep(1000)
    m = tb.mark()
    sim.sleep(31000)
    n = tb.mark() - m
    check(2 <= n <= 4, f"telemetry_interval_ms=10000 -> {n} ban tin / 31 s")
    # chuỗi sự kiện dồn dập được gom: tối đa 1 bản tin / TELEMETRY_MIN_GAP_MS (250 ms)
    t_start = sim.dump()["t"]
    m = tb.mark()
    for _ in range(10):
        tb.rpc("setGate", "OPEN")
        tb.rpc("setGate", "CLOSE")
    t_end = sim.dump()["t"]
    sim.sleep(1000)
    n = tb.mark() - m
    window = t_end - t_start + 1000
    limit = window // 250 + 2
    check(n <= limit, f"{n} ban tin trong {window} ms ao (toi da {limit}) -> khong gom su kien")
    check(n >= 2, f"qua it ban tin su kien ({n})")


ALL = [
    ("boot", t_boot_and_contract, True),
    ("attrsync", t_shared_attr_sync_on_connect, False),
    ("rpc", t_rpc_roundtrip, True),
    ("irrigation", t_auto_irrigation, False),
    ("dryrun", t_dry_run_lock, False),
    ("rfid", t_rfid, True),
    ("emergency", t_emergency_flame, True),
    ("gas", t_gas, False),
    ("offline", t_offline_first, True),
    ("shadow", t_shadow_sync, False),
    ("persistence", t_persistence, False),
    ("cli", t_cli, True),
    ("faults", t_sensor_faults, False),
    ("outage", t_broker_outage, False),
    ("rc522", t_rc522_unplug, False),
    ("burst", t_rpc_burst, True),
    ("rate", t_telemetry_rate, False),
]


def main():
    global SCALE, LOG_DIR
    ap = argparse.ArgumentParser()
    ap.add_argument("--sim", default="./build/sim")
    ap.add_argument("--quick", action="store_true", help="chi chay bo kich ban rut gon (dung cho TSan/ASan)")
    ap.add_argument("--only", default="", help="danh sach ten kich ban, cach nhau dau phay")
    ap.add_argument("--scale", type=float, default=None)
    args = ap.parse_args()
    SCALE = args.scale or (2.0 if args.quick else 4.0)
    LOG_DIR = tempfile.mkdtemp(prefix="sg_logs_")
    only = [s for s in args.only.split(",") if s]
    tests = [t for t in ALL if (not only or t[0] in only) and (not args.quick or t[2])]

    broker = Broker()
    broker.start()
    ctx = Ctx(args, broker)
    results = []
    try:
        for name, fn, _ in tests:
            t0 = time.monotonic()
            err = None
            try:
                fn(ctx)
            except TestFailure as e:
                err = str(e)
            except Exception:
                err = traceback.format_exc()
            for tb in list(FakeThingsBoard.instances):
                tb.close()
            for s in ctx.sims:
                s.stop()
                for p in s.problems():
                    err = (err or "") + f"\n    [{s.name}] {p}"
            ctx.sims = []
            dt = time.monotonic() - t0
            results.append((name, err))
            print(f"{'[PASS]' if not err else '[FAIL]'} {name:<12} ({dt:5.1f} s){'' if not err else '  -> ' + err}",
                  flush=True)
    finally:
        broker.remove()
    failed = [r for r in results if r[1]]
    print(f"\n==> {len(results) - len(failed)}/{len(results)} kich ban dat. Log: {LOG_DIR}")
    sys.exit(1 if failed else 0)


if __name__ == "__main__":
    main()
