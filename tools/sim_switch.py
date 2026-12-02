#!/usr/bin/env python3
"""
Simulador de interruptores PLC_ESP32 V2 para probar la estación central sin hardware.

Cada interruptor simulado sigue el protocolo plc/v1 (docs/protocolo.md) igual que el firmware:
  - sin token: se conecta como "adopt", se anuncia cada 30 s y, cuando la central aprueba,
    "toca la tapa" sola al cabo de --confirm-after segundos;
  - con token: se conecta con su id, publica status (con última voluntad), info, state y
    health, y responde a las órdenes set/toggle/identify/reboot/unadopt con su ack.
Los tokens se guardan en un JSON (--state, por defecto tools/sim_switches.json, fuera de git).

Requisitos: pip install "paho-mqtt>=2"

Ejemplos:
    python3 tools/sim_switch.py --host estacion-central.local            # 1 interruptor
    python3 tools/sim_switch.py --host 192.168.1.50 -n 5                 # 5 interruptores
    python3 tools/sim_switch.py --host 192.168.1.50 -n 3 --toggle-every 20   # cambios locales
    python3 tools/sim_switch.py --host 192.168.1.50 -n 50 --health 10    # base de la prueba de carga (#10)
"""
from __future__ import annotations

import argparse
import json
import random
import secrets
import signal
import sys
import threading
import time
from pathlib import Path

try:
    import paho.mqtt.client as mqtt
except ImportError:
    sys.exit('Falta paho-mqtt: pip install "paho-mqtt>=2"')

PREFIX = "plc/v1"
ANNOUNCE_EVERY_S = 30
_print_lock = threading.Lock()


def log(sid: str, msg: str) -> None:
    with _print_lock:
        print(f"{time.strftime('%H:%M:%S')} [{sid}] {msg}", flush=True)


class Store:
    """Tokens y nombres de los interruptores simulados, persistidos en JSON."""

    def __init__(self, path: Path):
        self.path = path
        self.lock = threading.Lock()
        try:
            self.data = json.loads(path.read_text())
        except (FileNotFoundError, json.JSONDecodeError):
            self.data = {}

    def get(self, sid: str) -> dict:
        with self.lock:
            return dict(self.data.get(sid, {}))

    def put(self, sid: str, **fields) -> None:
        with self.lock:
            self.data.setdefault(sid, {}).update(fields)
            self.path.write_text(json.dumps(self.data, indent=2))

    def drop_token(self, sid: str) -> None:
        with self.lock:
            self.data.get(sid, {}).pop("token", None)
            self.path.write_text(json.dumps(self.data, indent=2))


class SimSwitch:
    def __init__(self, sid: str, args, store: Store):
        self.id = sid
        self.args = args
        self.store = store
        self.relay = False
        self.source = "boot"
        self.started = time.monotonic()
        self.reboots = 1
        self.client: mqtt.Client | None = None
        self.adopted = False
        self.restart = threading.Event()
        self.stop = threading.Event()
        self.last_announce = 0.0
        self.waiting_confirm = False
        self.confirmed = False  # solo tras "tocar la tapa" se aceptan credenciales

    # ---------------------------------------------------------------- temas y envío
    def t(self, suffix: str) -> str:
        return f"{PREFIX}/dev/{self.id}/{suffix}"

    def pub(self, topic: str, payload: dict, retain: bool = False, qos: int = 1) -> None:
        if self.client:
            self.client.publish(topic, json.dumps(payload, separators=(",", ":")), qos=qos, retain=retain)

    def publish_state(self) -> None:
        self.pub(self.t("state"), {"relay": self.relay, "source": self.source, "ts": int(time.time())}, retain=True)

    def publish_health(self) -> None:
        self.pub(self.t("health"), {
            "uptime_s": int(time.monotonic() - self.started), "rssi": random.randint(-75, -45),
            "heap_free": 180000, "reboots": self.reboots, "reset_reason": "power_on",
            "parent": None, "ts": int(time.time()),
        }, qos=0)

    def announce(self) -> None:
        self.pub(f"{PREFIX}/adopt/{self.id}", {"model": "plc-esp32-v2", "fw": "sim", "api": 1,
                                                "name": self.store.get(self.id).get("name", f"Simulado {self.id[-4:]}")})
        self.last_announce = time.monotonic()

    # ---------------------------------------------------------------- callbacks MQTT
    def on_connect(self, client, userdata, flags, reason, props):
        if reason.is_failure:
            log(self.id, f"conexión rechazada: {reason}")
            return
        if self.adopted:
            log(self.id, "conectado con alta")
            self.pub(self.t("status"), {"online": True}, retain=True)
            self.pub(self.t("info"), {"id": self.id, "name": self.store.get(self.id).get("name", self.id),
                                      "room": "", "model": "plc-esp32-v2", "fw": "sim", "api": 1,
                                      "ip": "127.0.0.1", "page": None}, retain=True)
            self.publish_state()
            client.subscribe(self.t("cmd"), qos=1)
        else:
            log(self.id, "conectado sin alta: anunciándose")
            client.subscribe(f"{PREFIX}/adopt/{self.id}/reply", qos=1)
            self.announce()

    def on_disconnect(self, client, userdata, flags, reason, props):
        if not self.stop.is_set():
            log(self.id, f"desconectado ({reason})")

    def on_message(self, client, userdata, msg):
        try:
            data = json.loads(msg.payload)
        except json.JSONDecodeError:
            return
        if msg.topic.endswith("/reply"):
            self.handle_adopt(data)
        elif msg.topic == self.t("cmd"):
            self.handle_cmd(data)

    # ---------------------------------------------------------------- alta
    def handle_adopt(self, data: dict) -> None:
        op = data.get("op")
        if op == "confirm":
            log(self.id, f"la central aprobó: 'toco la tapa' en {self.args.confirm_after} s")
            self.waiting_confirm = True
            threading.Timer(self.args.confirm_after, self.press_lid).start()
        elif op == "credentials" and self.confirmed and isinstance(data.get("token"), str):
            token = data["token"]
            self.store.put(self.id, token=token, name=data.get("name") or self.store.get(self.id).get("name", self.id))
            log(self.id, "alta completada: reconectando con el token")
            self.confirmed = False
            self.restart.set()
        elif op == "credentials":
            log(self.id, "credenciales sin confirmación física: ignoradas")
        elif op == "reject":
            log(self.id, "la central rechazó el alta")

    def press_lid(self) -> None:
        if not self.waiting_confirm:
            return
        self.waiting_confirm = False
        self.confirmed = True
        self.pub(f"{PREFIX}/adopt/{self.id}", {"confirmed": True})
        log(self.id, "tapa tocada: alta confirmada")

    # ---------------------------------------------------------------- órdenes
    def handle_cmd(self, data: dict) -> None:
        cid = data.get("cid", "")
        op = data.get("op")
        err = None
        if op == "set" and isinstance(data.get("on"), bool):
            self.set_relay(data["on"], "remote")
        elif op == "toggle":
            self.set_relay(not self.relay, "remote")
        elif op == "identify":
            log(self.id, f"parpadeando {data.get('seconds')} s")
        elif op == "reboot":
            log(self.id, "reinicio ordenado")
            self.reboots += 1
            self.restart.set()
        elif op == "unadopt":
            log(self.id, "baja ordenada: vuelve al modo de alta")
            self.pub(self.t("status"), {"online": False}, retain=True)
            self.store.drop_token(self.id)
            self.restart.set()
        else:
            err = "invalid_op"
        ack = {"cid": cid, "ok": err is None}
        if err:
            ack["error"] = err
        self.pub(self.t("ack"), ack)

    def set_relay(self, on: bool, source: str) -> None:
        if on != self.relay:
            self.relay, self.source = on, source
            log(self.id, f"relé {'ENCENDIDO' if on else 'apagado'} ({source})")
            self.publish_state()

    # ---------------------------------------------------------------- bucle
    def connect(self) -> None:
        token = self.store.get(self.id).get("token")
        self.adopted = bool(token)
        c = mqtt.Client(mqtt.CallbackAPIVersion.VERSION2, client_id=self.id, clean_session=not self.adopted)
        c.username_pw_set(self.id if self.adopted else "adopt", token if self.adopted else "adopt")
        if self.adopted:
            c.will_set(self.t("status"), '{"online":false}', qos=1, retain=True)
        c.on_connect, c.on_disconnect, c.on_message = self.on_connect, self.on_disconnect, self.on_message
        c.reconnect_delay_set(1, 60)
        self.client = c
        c.connect_async(self.args.host, self.args.port, keepalive=30)
        c.loop_start()

    def disconnect(self) -> None:
        if self.client:
            self.client.loop_stop()
            self.client.disconnect()
            self.client = None

    def run(self) -> None:
        self.connect()
        next_health = time.monotonic() + self.args.health
        next_toggle = time.monotonic() + (self.args.toggle_every or 1e12)
        while not self.stop.wait(0.5):
            now = time.monotonic()
            if self.restart.is_set():
                self.restart.clear()
                self.disconnect()
                time.sleep(1)
                self.connect()
                continue
            if self.client and self.client.is_connected():
                if self.adopted and now >= next_health:
                    self.publish_health()
                    next_health = now + self.args.health
                if not self.adopted and not self.waiting_confirm and now - self.last_announce >= ANNOUNCE_EVERY_S:
                    self.announce()
                if self.adopted and now >= next_toggle:
                    self.set_relay(not self.relay, random.choice(["s1", "button"]))
                    next_toggle = now + self.args.toggle_every
        self.disconnect()


def main() -> int:
    p = argparse.ArgumentParser(description="Simulador de interruptores PLC_ESP32 V2 (protocolo plc/v1)")
    p.add_argument("--host", required=True, help="broker: IP o nombre de la estación central")
    p.add_argument("--port", type=int, default=1883)
    p.add_argument("-n", "--count", type=int, default=1, help="número de interruptores")
    p.add_argument("--state", type=Path, default=Path(__file__).with_name("sim_switches.json"))
    p.add_argument("--confirm-after", type=float, default=2.0, help="segundos hasta 'tocar la tapa'")
    p.add_argument("--health", type=float, default=60.0, help="periodo del mensaje de salud (s)")
    p.add_argument("--toggle-every", type=float, default=0, help="cambios locales cada N s (0 = nunca)")
    args = p.parse_args()

    store = Store(args.state)
    known = list(store.data.keys())
    ids = known[: args.count] + [secrets.token_hex(6) for _ in range(max(0, args.count - len(known)))]
    for sid in ids:
        store.get(sid) or store.put(sid, name=f"Simulado {sid[-4:]}")

    switches = [SimSwitch(sid, args, store) for sid in ids]
    threads = [threading.Thread(target=s.run, daemon=True) for s in switches]
    for th in threads:
        th.start()
    print(f"{len(switches)} interruptores simulados contra {args.host}:{args.port} (Ctrl-C para salir)")

    done = threading.Event()
    signal.signal(signal.SIGINT, lambda *_: done.set())
    done.wait()
    for s in switches:
        s.stop.set()
    for th in threads:
        th.join(timeout=3)
    return 0


if __name__ == "__main__":
    sys.exit(main())
