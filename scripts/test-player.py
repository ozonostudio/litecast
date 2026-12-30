"""El móvil como jugador 2 contra la consola simulada.
Uso: test-player.py PUERTO REGISTRO CODIGO PUERTO_ELEGIR   (en el último, un juego pide elegir mandos a los 2 s, durante 2 s)"""
import os
import socket
import struct
import sys
import threading
import time

PORT, LOG, CODE, CHOOSE_PORT = int(sys.argv[1]), sys.argv[2], int(sys.argv[3]), int(sys.argv[4])
JOIN, STATE, LEAVE = 1, 2, 3
STARTING, READY, BAD_CODE, TOO_MANY, BUSY, WAITING = range(6)


def check(name, ok):
    print(("ok    " if ok else "FALLO ") + name, flush=True)


def log():
    return open(LOG, encoding="utf-8").read()


def frame(payload, opcode=2, fin=True, masked=True):
    mask = os.urandom(4)
    head = bytes([(0x80 if fin else 0) | opcode])
    size = (0x80 if masked else 0) | (len(payload) if len(payload) < 126 else 126)
    head += bytes([size]) + (struct.pack(">H", len(payload)) if len(payload) > 125 else b"")
    return head + (mask + bytes(b ^ mask[i % 4] for i, b in enumerate(payload)) if masked else payload)


def message(kind, code=0, buttons=0, axes=(0, 0, 0, 0)):
    return struct.pack("<HHI4h", kind, code, buttons, *axes)


class Phone:
    """Lee sin parar en su propio hilo, como un móvil de verdad: si no, la consola lo da por atascado."""

    def __init__(self, port=PORT):
        self.closed, self.found = False, []
        self.s = socket.create_connection(("127.0.0.1", port), timeout=4)
        self.s.sendall(f"GET /ws HTTP/1.1\r\nHost: 127.0.0.1:{port}\r\nUpgrade: websocket\r\nConnection: Upgrade\r\n"
                       "Sec-WebSocket-Version: 13\r\nSec-WebSocket-Key: dGhlIHNhbXBsZSBub25jZQ==\r\n\r\n".encode())
        self.s.settimeout(None)
        self.stream = self.s.makefile("rb")
        while self.stream.readline() != b"\r\n":
            pass
        threading.Thread(target=self.read, daemon=True).start()

    def read(self):
        try:
            while head := self.stream.read(2):
                size = head[1]
                if size > 125:
                    size = int.from_bytes(self.stream.read(2 if size == 126 else 8), "big")
                body = self.stream.read(size)
                if body[:4] == b"\7\0\0\0":
                    self.found.append(body[16])
        except (OSError, IndexError, ValueError):
            pass
        self.closed = True

    def send(self, *args, **kwargs):
        self.s.sendall(frame(message(*args, **kwargs)))

    def close(self):
        self.s.shutdown(socket.SHUT_RDWR)

    def statuses(self, seconds):
        """Lo que la consola ha dicho del mando desde la última vez."""
        time.sleep(seconds)
        found, self.found = self.found, []
        return found


a = Phone()
a.send(STATE, buttons=1)
a.send(JOIN, code=(CODE + 1) % 10000)
check("con un código incorrecto no se juega", a.statuses(0.4) == [BAD_CODE] and "mando" not in log())
a.send(JOIN, code=CODE)
check("con el código correcto se crea el mando", a.statuses(0.9) == [STARTING, READY])

a.send(STATE, buttons=0xFFF40001, axes=(32767, -32768, 100, 0))
time.sleep(0.2)
check("los botones llegan, sin HOME ni captura", "botones=0001 izquierdo=32767,-32768 derecho=100,0" in log())

b = Phone()
a.send(STATE, buttons=2)
b.send(JOIN, code=CODE)
check("solo puede jugar un dispositivo", b.statuses(0.3) == [BUSY])
b.send(STATE, buttons=4)
time.sleep(0.1)
check("los botones de quien no juega se ignoran", "botones=0004" not in log())
time.sleep(1.3)
check("si el móvil se calla, se sueltan los botones", "botones=0000" in log().split("botones=0002")[1])

b.send(JOIN, code=CODE)
check("otro puede tomar el relevo de uno que ya no responde",
      READY in b.statuses(0.5) and a.statuses(0.3) == [BUSY] and log().count("mando 2 conectado") == 1)
b.send(STATE, buttons=8)
time.sleep(0.05)
b.close()
time.sleep(0.4)
check("al desconectarse se sueltan los botones y el mando espera",
      "botones=0000" in log().split("botones=0008")[1] and "mandos retirados" not in log())

c = Phone()
for byte in frame(message(JOIN, code=CODE)):
    c.s.sendall(bytes([byte]))
    time.sleep(0.005)
c.s.sendall(frame(b"hola", opcode=9) + frame(b"\0" * 7) + frame(message(STATE, buttons=16)))
time.sleep(0.05)
c.s.sendall(frame(message(STATE, buttons=32)))
check("al volver sigue con el mismo mando, aunque los datos lleguen a trozos",
      c.statuses(0.5) == [READY] and log().count("mando 2 conectado") == 1 and "botones=0010" in log() and "botones=0020" in log())

bad = [frame(message(JOIN, code=CODE), masked=False), frame(message(JOIN, code=CODE), fin=False), frame(b"\0" * 126),
       os.urandom(1).replace(b"\x82", b"\0") + os.urandom(3000)]
phones = [Phone() for _ in range(2)]
closed = []
for data in bad[:2]:
    p = phones.pop()
    p.s.sendall(data)
    p.statuses(0.4)
    closed.append(p.closed)
for data in bad[2:]:
    p = Phone()
    p.s.sendall(data)
    p.statuses(0.4)
    closed.append(p.closed)
c.send(STATE, buttons=64)
time.sleep(0.2)
check("los mensajes mal hechos cierran solo su conexión", all(closed) and "botones=0040" in log())

c.send(LEAVE)
time.sleep(0.3)
check("al dejar de jugar se quita el mando", "mandos retirados" in log())

for _ in range(5):
    c.send(JOIN, code=(CODE + 1) % 10000)
c.send(JOIN, code=CODE)
check("tras cinco códigos incorrectos hay que esperar", c.statuses(0.5) == [BAD_CODE] * 5 + [TOO_MANY])

d = Phone(CHOOSE_PORT)
d.send(JOIN, code=CODE)
seen = []
for i in range(28):
    d.send(STATE, buttons=1)  # Un botón mantenido desde antes no cuenta como pulsarlo.
    seen += d.statuses(0.1)
check("si la consola pide elegir mandos, el móvil espera a pulsar", seen == [STARTING, READY, WAITING])
d.send(STATE)
time.sleep(0.05)
d.send(STATE, buttons=1)
check("y entra al pulsar un botón", d.statuses(0.5) == [READY])
for i in range(20):
    d.send(STATE, buttons=2)
    time.sleep(0.1)
check("al aceptar, el mando que quitó la consola vuelve solo", d.statuses(0) == [])
