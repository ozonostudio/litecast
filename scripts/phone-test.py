#!/usr/bin/env python3
"""Qué se le traba a cada dispositivo conectado, con varias calidades de imagen. No graba nada: cada uno cuenta sus números.
Uso: phone-test.py IP CODIGO [SEGUNDOS POR CALIDAD]     CODIGO son los 8 números, seguidos. Al terminar vuelve a la normal."""
import base64
import os
import re
import socket
import struct
import sys
import time
import urllib.request

IP, CODE, SECONDS = sys.argv[1], int(sys.argv[2]), int(sys.argv[3]) if len(sys.argv) > 3 else 20
HOST = IP if ":" in IP else IP + ":8080"
NAMES = "imagen sonido reserva fps saltos pausa llegada vuelta botones paradas".split()
LINE = re.compile(r"(\d+): imagen (\d+) ms, sonido (\d+), reserva (\d+), (\d+) fps, saltos (\d+), pausa (\d+), llegada (\d+), "
                  r"vuelta (\d+), botones (\d+), paradas (\d+)")


def limit(kbps):
    """Se conecta un instante sin pedir imagen, para no cargar el wifi que se está midiendo."""
    s = socket.create_connection((HOST.split(":")[0], int(HOST.split(":")[1])), 5)
    s.sendall((f"GET /ws HTTP/1.1\r\nHost: {HOST}\r\nUpgrade: websocket\r\nConnection: Upgrade\r\nSec-WebSocket-Version: 13\r\n"
               f"Sec-WebSocket-Key: {base64.b64encode(os.urandom(16)).decode()}\r\n\r\n").encode())
    for kind, code, value in (4, 0, 0), (7, CODE, kbps):
        payload, mask = struct.pack("<HHIH3h", kind, code & 0xFFFF, value, code >> 16, 0, 0, 0), os.urandom(4)
        s.sendall(bytes([0x82, 0x90]) + mask + bytes(b ^ mask[i % 4] for i, b in enumerate(payload)))
    s.settimeout(0.5)
    data = b""
    try:
        while chunk := s.recv(65536):
            data += chunk
            if len(data) > 1 << 20:
                break
    except OSError:
        pass
    s.close()
    if b"\7\0\0\0" + bytes(12) + b"\2\0\0\0" in data:
        sys.exit("El código no es correcto; cambia cada vez que se reinstala LiteCast.")


def watch(name):
    rows, begin = {}, time.time()
    while time.time() - begin < SECONDS:
        try:
            text = urllib.request.urlopen(f"http://{HOST}/estado", timeout=3).read().decode()
        except OSError:
            text = ""
        for m in LINE.finditer(text):
            rows.setdefault(m[1], []).append(dict(zip(NAMES, map(int, m.groups()[1:]))))
        time.sleep(1)
    if not rows:
        print(f"{name}: nadie cuenta sus números (¿página sin recargar?)")
    for who, r in rows.items():
        r = r[4:] or r  # Lo primero es aún de la calidad anterior
        mid = lambda k: sorted(x[k] for x in r)[len(r) // 2]
        top = lambda k: max(x[k] for x in r)
        print(f"{name} | dispositivo {who}: imagen {mid('imagen')} ms (máx {top('imagen')}), sonido {mid('sonido')} | se ven {mid('fps')} por segundo (mín {min(x['fps'] for x in r)}) | "
              f"segundos con la imagen parada: {sum(x['pausa'] > 70 for x in r)} de {len(r)}, la peor {top('pausa')} ms | "
              f"sin recibir nada: {mid('llegada')} ms (máx {top('llegada')}) | ida y vuelta {mid('vuelta')} (máx {top('vuelta')}) | "
              f"botones: mayor espera {top('botones')} ms | saltos {r[-1]['saltos'] - r[0]['saltos']}", flush=True)


limit(12000)  # Si el código no vale, termina aquí: la consola solo admite cinco intentos malos.
try:
    for kbps in 12000, 6000, 3000:
        limit(kbps)
        watch(f"{kbps // 1000:2d} Mbps")
finally:
    limit(0)
