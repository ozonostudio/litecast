#!/usr/bin/env python3
"""Maneja la consola desde el ordenador, como un jugador a distancia más.
Uso: pad.py IP CODIGO "a, espera:1, abajo, derecha:0.5" [--video ARCHIVO.h264]
CODIGO es el de 4 cifras para jugar, el que enseñan la app y Ultrahand. Cada botón se pulsa 0,1 s, o lo que se diga detrás
de los dos puntos; con + se pulsan varios a la vez (l+r). HOME y captura no existen: LiteCast no se los deja a nadie de fuera.
--video guarda lo que transmite la consola durante la secuencia, para ver qué pasó."""
import base64
import os
import socket
import struct
import sys
import threading
import time

BITS = {name: 1 << bit for bit, name in enumerate(
    "a b x y stickl stickr l r zl zr mas menos izquierda arriba derecha abajo".split())}
JOIN, STATE, LEAVE = 1, 2, 3
STATUS = ["preparando", "listo", "código incorrecto", "demasiados códigos incorrectos: espera un minuto",
          "no queda sitio", "la consola está eligiendo mandos", "no se pudo crear el mando"]


def parse(text):
    steps = []
    for step in filter(None, (s.strip().lower() for s in text.split(","))):
        name, _, seconds = step.partition(":")
        if name != "espera" and any(b not in BITS for b in name.split("+")):
            sys.exit(f"No sé qué es «{name}». Botones: {', '.join(BITS)} y espera")
        bits = 0 if name == "espera" else sum(BITS[b] for b in set(name.split("+")))
        steps.append((bits, float(seconds or (1 if name == "espera" else 0.1))))
    return steps


class Console:
    def __init__(self, ip, video):
        host, _, port = ip.partition(":")
        self.status, self.changed, self.video = None, threading.Condition(), open(video, "wb") if video else None
        self.socket = socket.create_connection((host, int(port or 8080)), 5)
        self.socket.setsockopt(socket.IPPROTO_TCP, socket.TCP_NODELAY, 1)
        self.socket.sendall((f"GET /ws HTTP/1.1\r\nHost: {host}:{port or 8080}\r\nUpgrade: websocket\r\nConnection: Upgrade\r\n"
                             f"Sec-WebSocket-Key: {base64.b64encode(os.urandom(16)).decode()}\r\n"
                             "Sec-WebSocket-Version: 13\r\n\r\n").encode())
        self.stream = self.socket.makefile("rb")
        while self.stream.readline() not in (b"\r\n", b""):
            pass
        threading.Thread(target=self.read, daemon=True).start()

    def read(self):
        try:
            while head := self.stream.read(2):
                size = head[1]
                if size > 125:
                    size = int.from_bytes(self.stream.read(2 if size == 126 else 8), "big")
                body = self.stream.read(size)
                kind = int.from_bytes(body[:4], "little")
                if kind in (1, 3) and self.video:
                    self.video.write(body[16:])
                if kind == 7:
                    self.set(int.from_bytes(body[16:20], "little"))
        except (OSError, IndexError, ValueError):
            pass
        self.set(-1)

    def set(self, status):
        with self.changed:
            self.status = status
            self.changed.notify_all()

    def send(self, kind, code=0, buttons=0):  # El código no cabe en 16 bits: su mitad alta va en el primer eje.
        payload, mask = struct.pack("<HHIH3h", kind, code & 0xFFFF, buttons, code >> 16, 0, 0, 0), os.urandom(4)
        self.socket.sendall(bytes([0x82, 0x80 | len(payload)]) + mask + bytes(b ^ mask[i % 4] for i, b in enumerate(payload)))

    def hold(self, bits, seconds):
        """El estado se repite: sin noticias durante un segundo, la consola suelta todos los botones."""
        end = time.monotonic() + seconds
        while (left := end - time.monotonic()) > 0:
            self.send(STATE, buttons=bits)
            time.sleep(min(left, 0.05))


def main():
    args = sys.argv[1:]
    video = None
    if "--video" in args:
        at = args.index("--video")
        video = args[at + 1]
        del args[at:at + 2]
    if len(args) != 3 or not args[1].isdigit():
        sys.exit(__doc__)
    steps = parse(args[2])
    console = Console(args[0], video)
    console.send(JOIN, int(args[1]), int.from_bytes(os.urandom(4), "little") | 1)
    with console.changed:
        console.changed.wait_for(lambda: console.status not in (None, 0), 8)
    if console.status not in (1, 5):
        sys.exit("No se pudo entrar: " + (STATUS[console.status] if console.status in range(len(STATUS)) else "sin respuesta"))
    print("Mando:", STATUS[console.status])
    for bits, seconds in steps:
        console.hold(bits, seconds)
        console.hold(0, 0.1)
    print("Al terminar:", STATUS[console.status] if console.status in range(len(STATUS)) else "se cortó")
    console.send(LEAVE)
    time.sleep(0.2)
    console.socket.close()


main()
