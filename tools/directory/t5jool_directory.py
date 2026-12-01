#!/usr/bin/env python3
"""T5Jool community directory: server list, hole-punch helper and UDP relay.

Speaks the T5IX1 protocol used by the game's server browser
(src/openblops_directory), so the game can list it next to the OpenBLOPS
directory. Python 3.8+, standard library only.

    python3 t5jool_directory.py --port 3076 --relay-ports 3100-3115

Open the directory port and the relay range for UDP in the firewall.
"""
import argparse
import asyncio
import hashlib
import hmac
import json
import logging
import os
import re
import secrets
import signal
import time

PREFIX = b"T5IX1 "
MAX_PACKET = 1200
COOKIE_LIFE = 300          # clients renew theirs every 240 s
HOST_LIFE = 35             # hosts send a heartbeat every 10 s
RELAY_BIND_LIFE = 20       # time to bind both sides of a relay
RELAY_IDLE_LIFE = 120      # an active relay with no traffic closes after this
MAX_HOSTS = 512
TOKEN = re.compile(r"^[A-Za-z0-9_-]+$")

log = logging.getLogger("t5jool-directory")


def token(s, maximum, empty=False):
    if not isinstance(s, str):
        return False
    if not s:
        return empty
    return len(s) <= maximum and bool(TOKEN.match(s))


def safe_text(s, maximum):
    return (isinstance(s, str) and 0 < len(s) <= maximum
            and all(32 <= ord(c) <= 126 and c not in '\\";' for c in s))


def is_int(v):
    return isinstance(v, int) and not isinstance(v, bool)


def read_host(h):
    """Validates a published host the same way the game's ReadRow does."""
    if not isinstance(h, dict):
        return None
    mode = h.get("mode")
    if mode not in ("mp", "zm"):
        return None
    zm = mode == "zm"
    if (h.get("protocol") != 1044 or h.get("direct") != 1 or h.get("anim") != (4 if zm else 0)
            or h.get("state") != "match" or h.get("platform") not in ("pc", "switch")
            or not token(h.get("compat"), 32)):
        return None
    m = h.get("map")
    if not token(m, 48) or not m.startswith("zombie_" if zm else "mp_"):
        return None
    if (not safe_text(h.get("name"), 48) or not token(h.get("gametype"), 24)
            or not token(h.get("mod"), 32, True)):
        return None
    players, cap = h.get("players"), h.get("maxplayers")
    if (not is_int(players) or not is_int(cap) or players < 0 or cap < 1
            or cap > (4 if zm else 18) or players > cap or not isinstance(h.get("password"), bool)):
        return None
    keys = ("mode", "protocol", "direct", "anim", "compat", "name", "map", "gametype", "mod",
            "players", "maxplayers", "password", "platform", "state")
    return {k: h[k] for k in keys}


def dumps(obj):
    return json.dumps(obj, separators=(",", ":"), ensure_ascii=True)


class Host:
    def __init__(self, addr, row, cookie, now):
        self.addr = addr
        self.row = row
        self.cookie = cookie
        self.id = secrets.token_hex(8)
        self.seen = now


class Relay:
    def __init__(self, port, client_token, host_token, client_ip, host_addr, now):
        self.port = port
        self.tokens = {"client": client_token, "host": host_token}
        self.expect_ip = {"client": client_ip, "host": host_addr[0]}
        self.bound = {}
        self.created = now
        self.active = now
        self.transport = None

    def ready(self):
        return len(self.bound) == 2


class RelayProtocol(asyncio.DatagramProtocol):
    def __init__(self, server, port):
        self.server = server
        self.port = port

    def connection_made(self, transport):
        self.transport = transport

    def datagram_received(self, data, addr):
        relay = self.server.relays.get(self.port)
        if not relay:
            return
        now = time.monotonic()
        if data.startswith(b"T5RB1 "):
            parts = data[6:200].decode("ascii", "replace").split(" ")
            if len(parts) != 2 or parts[0] not in relay.tokens:
                return
            role, tok = parts
            if not hmac.compare_digest(tok, relay.tokens[role]) or addr[0] != relay.expect_ip[role]:
                return
            relay.bound[role] = addr
            state = "ready" if relay.ready() else "waiting"
            self.transport.sendto(("T5RA1 %s %s" % (state, tok)).encode(), addr)
            if relay.ready():
                relay.active = now
            return
        if not relay.ready():
            return
        if addr == relay.bound["client"]:
            self.transport.sendto(data, relay.bound["host"])
        elif addr == relay.bound["host"]:
            self.transport.sendto(data, relay.bound["client"])
        else:
            return
        relay.active = now


class Directory(asyncio.DatagramProtocol):
    def __init__(self, args):
        self.args = args
        self.secret = os.urandom(32)
        self.hosts = {}           # (ip, port) -> Host
        self.relays = {}          # port -> Relay
        self.free_ports = list(range(args.relay_first, args.relay_last + 1))
        self.relay_transports = {}
        self.rate = {}            # ip -> [window start, count]
        self.transport = None

    # -- plumbing ---------------------------------------------------------
    def connection_made(self, transport):
        self.transport = transport

    def send(self, addr, obj):
        wire = PREFIX + dumps(obj).encode("ascii")
        if len(wire) <= MAX_PACKET:
            self.transport.sendto(wire, addr)

    def reply(self, addr, request, obj):
        obj = dict(obj)
        obj["request"] = request
        self.send(addr, obj)

    def error(self, addr, request, code):
        self.reply(addr, request, {"op": "error", "error": code})

    def limited(self, ip):
        now = time.monotonic()
        w = self.rate.get(ip)
        if not w or now - w[0] > 1.0:
            self.rate[ip] = [now, 1]
            return False
        w[1] += 1
        return w[1] > self.args.rate

    # -- cookies ----------------------------------------------------------
    def make_cookie(self, addr):
        stamp = str(int(time.time()))
        mac = hmac.new(self.secret, ("%s|%s|%d" % (stamp, addr[0], addr[1])).encode(), hashlib.sha256)
        return stamp + "." + mac.hexdigest()[:40]

    def check_cookie(self, addr, cookie):
        if not isinstance(cookie, str) or "." not in cookie:
            return False
        stamp, _, mac = cookie.partition(".")
        if not stamp.isdigit() or time.time() - int(stamp) > COOKIE_LIFE:
            return False
        good = hmac.new(self.secret, ("%s|%s|%d" % (stamp, addr[0], addr[1])).encode(), hashlib.sha256)
        return hmac.compare_digest(mac, good.hexdigest()[:40])

    # -- requests ---------------------------------------------------------
    def datagram_received(self, data, addr):
        if len(data) > MAX_PACKET or not data.startswith(PREFIX) or self.limited(addr[0]):
            return
        try:
            msg = json.loads(data[len(PREFIX):].decode("ascii"))
        except (ValueError, UnicodeDecodeError):
            return
        if not isinstance(msg, dict):
            return
        op, request = msg.get("op"), msg.get("request")
        if not isinstance(op, str) or not token(request, 64):
            return
        if op == "hello":
            # The padded hello keeps the reply smaller than the request.
            if len(data) < 160:
                return
            self.reply(addr, request, {"op": "cookie", "cookie": self.make_cookie(addr)})
            return
        cookie = msg.get("cookie")
        if not self.check_cookie(addr, cookie):
            self.error(addr, request, "bad_cookie")
            return
        handler = {"heartbeat": self.heartbeat, "bye": self.bye, "list": self.list,
                   "join": self.join}.get(op)
        if handler:
            handler(addr, request, cookie, msg)

    def heartbeat(self, addr, request, cookie, msg):
        row = read_host(msg.get("host"))
        if not row:
            self.error(addr, request, "bad_host")
            return
        now = time.monotonic()
        host = self.hosts.get(addr)
        if host is None:
            if len(self.hosts) >= MAX_HOSTS:
                self.error(addr, request, "directory_full")
                return
            host = self.hosts[addr] = Host(addr, row, cookie, now)
            log.info("host %s:%d listed: %s %s (%s)", addr[0], addr[1], row["map"], row["gametype"], row["name"])
        host.row, host.cookie, host.seen = row, cookie, now
        self.reply(addr, request, {"op": "ok", "id": host.id})

    def bye(self, addr, request, cookie, msg):
        host = self.hosts.pop(addr, None)
        if host:
            log.info("host %s:%d left", addr[0], addr[1])

    @staticmethod
    def matches(row, msg):
        return (row["mode"] == msg.get("mode") and row["compat"] == msg.get("compat")
                and row["protocol"] == msg.get("protocol") and row["anim"] == msg.get("anim"))

    def list(self, addr, request, cookie, msg):
        cursor = msg.get("cursor")
        if not is_int(cursor) or cursor < 0 or cursor > 4096:
            self.error(addr, request, "bad_cursor")
            return
        rows = sorted((h for h in self.hosts.values() if self.matches(h.row, msg)), key=lambda h: h.id)
        if cursor >= len(rows):
            self.reply(addr, request, {"op": "list", "rows": [], "next": None})
            return
        row = dict(rows[cursor].row)
        row["id"] = rows[cursor].id
        nxt = cursor + 1 if cursor + 1 < len(rows) and cursor + 1 <= 4096 else None
        self.reply(addr, request, {"op": "list", "rows": [row], "next": nxt})

    def join(self, addr, request, cookie, msg):
        host = next((h for h in self.hosts.values() if h.id == msg.get("id")), None)
        if not host or not self.matches(host.row, msg):
            self.error(addr, request, "not_found")
            return
        via = msg.get("via")
        if via == "direct":
            self.send(host.addr, {"op": "punch", "auth": host.cookie, "peer": [addr[0], addr[1]]})
            self.reply(addr, request, {"op": "join", "via": "direct", "endpoint": [host.addr[0], host.addr[1]],
                                       "host": host.row})
        elif via == "relay":
            if self.args.no_relay:
                self.error(addr, request, "relay_disabled")
                return
            relay = self.open_relay(addr[0], host.addr)
            if not relay:
                self.error(addr, request, "relay_busy")
                return
            self.send(host.addr, {"op": "relay", "auth": host.cookie, "port": relay.port,
                                  "token": relay.tokens["host"]})
            self.reply(addr, request, {"op": "join", "via": "relay", "port": relay.port,
                                       "token": relay.tokens["client"], "host": host.row})
            log.info("relay %d: %s -> %s:%d", relay.port, addr[0], host.addr[0], host.addr[1])
        else:
            self.error(addr, request, "bad_via")

    # -- relays -----------------------------------------------------------
    def open_relay(self, client_ip, host_addr):
        if not self.free_ports:
            return None
        port = self.free_ports.pop(0)
        relay = Relay(port, secrets.token_hex(16), secrets.token_hex(16), client_ip, host_addr,
                      time.monotonic())
        self.relays[port] = relay
        return relay

    def close_relay(self, port):
        if self.relays.pop(port, None):
            self.free_ports.append(port)
            log.info("relay %d closed", port)

    async def start_relays(self, loop):
        for port in range(self.args.relay_first, self.args.relay_last + 1):
            transport, _ = await loop.create_datagram_endpoint(
                lambda p=port: RelayProtocol(self, p), local_addr=(self.args.bind, port))
            self.relay_transports[port] = transport

    def sweep(self):
        now = time.monotonic()
        for addr in [a for a, h in self.hosts.items() if now - h.seen > HOST_LIFE]:
            log.info("host %s:%d expired", addr[0], addr[1])
            del self.hosts[addr]
        for port, r in list(self.relays.items()):
            if (not r.ready() and now - r.created > RELAY_BIND_LIFE) or (r.ready() and now - r.active > RELAY_IDLE_LIFE):
                self.close_relay(port)
        self.rate = {ip: w for ip, w in self.rate.items() if now - w[0] <= 2.0}


async def main():
    p = argparse.ArgumentParser(description=__doc__.splitlines()[0])
    p.add_argument("--bind", default="0.0.0.0")
    p.add_argument("--port", type=int, default=3076)
    p.add_argument("--relay-ports", default="3100-3115", help="UDP range for relays, e.g. 3100-3115")
    p.add_argument("--no-relay", action="store_true")
    p.add_argument("--rate", type=int, default=40, help="packets per second per IP")
    p.add_argument("--verbose", action="store_true")
    args = p.parse_args()
    first, _, last = args.relay_ports.partition("-")
    args.relay_first, args.relay_last = int(first), int(last or first)
    if args.no_relay:
        args.relay_last = args.relay_first - 1
    logging.basicConfig(level=logging.DEBUG if args.verbose else logging.INFO,
                        format="%(asctime)s %(message)s")

    loop = asyncio.get_running_loop()
    directory = Directory(args)
    await loop.create_datagram_endpoint(lambda: directory, local_addr=(args.bind, args.port))
    await directory.start_relays(loop)
    log.info("T5Jool directory on %s:%d, relays %s", args.bind, args.port,
             "off" if args.no_relay else args.relay_ports)

    stop = asyncio.Event()
    for sig in (signal.SIGINT, signal.SIGTERM):
        try:
            loop.add_signal_handler(sig, stop.set)
        except NotImplementedError:
            pass
    while not stop.is_set():
        directory.sweep()
        try:
            await asyncio.wait_for(stop.wait(), 2.0)
        except asyncio.TimeoutError:
            pass


if __name__ == "__main__":
    asyncio.run(main())
