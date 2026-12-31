"""Un receptor lento no debe frenar a los demás, y se pone al día saltando a un fotograma clave.
Uso: test-slow.py PUERTO FPS [CODIGO]   (tarda unos 15 s; con FPS 0, la consola está en HOME y manda capturas de pantalla)"""
import os
import socket
import struct
import sys
import threading
import time

PORT, FPS = int(sys.argv[1]), int(sys.argv[2])
CODE = int(sys.argv[3]) if len(sys.argv) > 3 else 0
VIDEO, AUDIO, CONFIG, PING, SCREEN = 1, 2, 3, 4, 8


def check(name, ok):
    print(("ok    " if ok else "FALLO ") + name, flush=True)


class Viewer:
    """`rate`: bytes por segundo que lee como mucho. `paused`: deja de leer, como un móvil sin cobertura."""

    def __init__(self, buffer=None, rate=None):
        self.packets, self.closed, self.rate, self.paused = [], False, rate, False
        self.s = socket.socket()
        if buffer:
            self.s.setsockopt(socket.SOL_SOCKET, socket.SO_RCVBUF, buffer)
        self.s.connect(("127.0.0.1", PORT))
        self.s.sendall(f"GET /ws HTTP/1.1\r\nHost: 127.0.0.1:{PORT}\r\nUpgrade: websocket\r\nConnection: Upgrade\r\n"
                       "Sec-WebSocket-Version: 13\r\nSec-WebSocket-Key: dGhlIHNhbXBsZSBub25jZQ==\r\n\r\n".encode())
        threading.Thread(target=self.read, daemon=True).start()

    def take(self, n):
        data = b""
        while len(data) < n:
            while self.paused:
                time.sleep(0.005)
            chunk = self.s.recv(min(n - len(data), 16384))
            if not chunk:
                raise EOFError
            data += chunk
            if self.rate:
                time.sleep(len(chunk) / self.rate)
        return data

    def read(self):
        try:
            head = b""
            while not head.endswith(b"\r\n\r\n"):
                head += self.take(1)
            while True:
                size = self.take(2)[1] & 127
                if size > 125:
                    size = int.from_bytes(self.take(2 if size == 126 else 8), "big")
                data = self.take(size)
                kind, _, ts = struct.unpack("<IIQ", data[:16])
                self.packets.append((time.monotonic(), kind, ts, data[16:]))
        except (EOFError, OSError):
            self.closed = True

    def video(self, start=0.0, end=1e18):
        return [p for p in self.packets if p[1] == VIDEO and start <= p[0] < end]


def key(packet):
    return packet[3][4] & 31 == 5


def longest_gap(packets):
    times = [p[0] for p in packets]
    return max((b - a for a, b in zip(times, times[1:])), default=9)


def delay(viewer):
    """Lo que tardó la última imagen desde que la capturó la consola (el mismo reloj que aquí)."""
    arrived, _, ts, _ = viewer.video()[-1]
    return time.clock_gettime(time.CLOCK_UPTIME_RAW) - ts / 1e6 - (time.monotonic() - arrived)


def starts_clean(viewer):
    """Al entrar y tras cada salto, lo primero es un fotograma clave precedido de su cabecera."""
    following = {a[2]: b[2] for a, b in zip(good.video(), good.video()[1:])}  # Al bueno no le falta ninguno.
    previous, order = None, [p for p in list(viewer.packets) if p[1] in (VIDEO, CONFIG)]
    for i, p in enumerate(order):
        if p[1] == VIDEO:
            if previous is None or following.get(previous, p[2]) != p[2]:
                if not key(p) or i == 0 or order[i - 1][1] != CONFIG:
                    return False
            previous = p[2]
    return True


def home():
    def screens(viewer, start, end):
        return [p for p in list(viewer.packets) if p[1] == SCREEN and start <= p[0] < end]

    good = Viewer()
    time.sleep(5.5)  # Tras las primeras 40 van más despacio, para no frenar el juego.
    alone = len(screens(good, time.monotonic() - 2, 1e18)) / 2
    slow, gone = Viewer(65536, 700_000), Viewer(4096)
    start = time.monotonic()
    time.sleep(5)
    end = time.monotonic()
    fps, slow_fps = (len(screens(v, start, end)) / 5 for v in (good, slow))
    check(f"en HOME, uno lento sigue conectado y va a su ritmo ({slow_fps:.1f} por segundo)", not slow.closed and slow_fps > 1)
    check(f"y el bueno apenas lo nota ({fps:.0f} por segundo, {alone:.0f} estando solo)", fps > alone * 0.6)
    gone.paused = True
    start = time.monotonic()
    time.sleep(5)
    fps = len(screens(good, start + 3, start + 5)) / 2
    check(f"al que no lee se le desconecta y todo sigue igual ({fps:.0f} por segundo)", fps > alone * 0.6)
    gone.paused = False
    time.sleep(0.5)
    check("y era él quien sobraba", gone.closed and not slow.closed)


if FPS == 0:
    home()
    sys.exit()

good = Viewer()
time.sleep(1.3)
late = Viewer()
time.sleep(0.4)
check("quien llega después ve imagen enseguida", len(late.video()) > 0 and starts_clean(late))

gone, slow, brief = Viewer(4096), Viewer(65536, 700_000), late
gone.paused = True
start = time.monotonic()
time.sleep(1)
brief.paused = True
time.sleep(0.6)
brief.paused = False
resumed = time.monotonic()
time.sleep(4.4)
end = time.monotonic()

seen = good.video(start, end)
gap = longest_gap(seen) * 1000
check(f"con otros tres con problemas, el bueno no nota pausas (la mayor, {gap:.0f} ms)", gap < 100)
check(f"y le llegan todas las imágenes ({len(seen) / (end - start):.0f} fps)", len(seen) >= (end - start) * FPS * 0.95)
behind = delay(slow)
check(f"el lento salta al directo en vez de acumular retraso ({behind:.1f} s)", not slow.closed and behind < 2)
check("y cada salto empieza en un fotograma clave", len(slow.video()) > 10 and starts_clean(slow))
check("un corte breve no lo desconecta", not brief.closed and brief.video(resumed + 1) and delay(brief) < 0.2)
gone.paused = False
time.sleep(1.5)
check("al que no lee se le desconecta", gone.closed)

# El wifi de la consola calla 0,9 s (la red guarda una parte): a quien solo mira se le guarda todo; quien juega salta para no acumular retraso.
for viewer in slow, brief:
    viewer.s.shutdown(socket.SHUT_RDWR)
time.sleep(0.5)
watcher, player = Viewer(16384), Viewer(16384)
join = struct.pack("<HHIH3h", 1, CODE & 0xFFFF, int.from_bytes(os.urandom(3), "big") | 1, CODE >> 16, 0, 0, 0)
player.s.sendall(bytes([0x82, 0x80 | len(join), 0, 0, 0, 0]) + join)
time.sleep(1.5)
start = time.monotonic()
watcher.paused = player.paused = True
time.sleep(0.9)
watcher.paused = player.paused = False
time.sleep(1.5)
sent = {p[2] for p in good.video(start, start + 1.8)}
lost = [len(sent - {p[2] for p in v.video()}) for v in (watcher, player)]
check(f"tras un corte de 0,9 s, a quien solo mira no le falta ninguna imagen ({lost[0]} de {len(sent)})", sent and lost[0] == 0)
check(f"y quien juega salta al directo, sin las viejas ({lost[1]})", lost[1] > 0 and starts_clean(player) and delay(player) < 0.2)
