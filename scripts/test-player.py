"""Los móviles como jugadores 2, 3 y 4 contra la consola simulada.
Uso: test-player.py PUERTO REGISTRO CODIGO PUERTO_ELEGIR PUERTO_SOLO
En PUERTO_ELEGIR, un juego pide elegir mandos a los 2 s, durante 2 s. En PUERTO_SOLO, no acepta más mandos."""
import os
import socket
import struct
import sys
import threading
import time
import urllib.request

PORT, LOG, CODE, CHOOSE_PORT, ONE_PORT = int(sys.argv[1]), sys.argv[2], *map(int, sys.argv[3:6])
JOIN, STATE, LEAVE, MEDIA, ASK_CLOCK, REPORT, QUALITY = range(1, 8)
STARTING, READY, BAD_CODE, TOO_MANY, BUSY, WAITING, FAILED, KICKED = range(8)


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
    if code >> 16:  # El código no cabe en 16 bits: su mitad alta va en el primer eje.
        return struct.pack("<HHIH3h", kind, code & 0xFFFF, buttons, code >> 16, 0, 0, 0)
    return struct.pack("<HHI4h", kind, code, buttons, *axes)


class Phone:
    """Lee sin parar en su propio hilo, como un móvil de verdad: si no, la consola lo da por atascado."""

    def __init__(self, port=PORT, host="127.0.0.1", agent="", source=None):
        self.closed, self.found, self.errors, self.numbers, self.kinds, self.clocks = False, [], [], [], [], []
        self.device = int.from_bytes(os.urandom(4), "big") | 1
        self.s = socket.create_connection((host, port), timeout=4, source_address=source and (source, 0))
        self.s.sendall(f"GET /ws HTTP/1.1\r\nHost: {host}:{port}\r\nUser-Agent: {agent}\r\nUpgrade: websocket\r\nConnection: Upgrade\r\n"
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
                self.kinds.append(body[0])
                if body[:4] == b"\x09\0\0\0":
                    self.clocks.append((int.from_bytes(body[8:16], "little"), int.from_bytes(body[16:20], "little")))
                if body[:4] == b"\7\0\0\0":
                    self.found.append(body[16])
                    self.errors.append(int.from_bytes(body[20:24], "little"))
                    self.numbers.append(body[24])
        except (OSError, IndexError, ValueError):
            pass
        self.closed = True

    def send(self, *args, **kwargs):
        self.s.sendall(frame(message(*args, **kwargs)))

    def join(self, device=None, code=CODE):
        self.send(JOIN, code=code, buttons=device or self.device)

    def close(self):
        self.s.shutdown(socket.SHUT_RDWR)

    def statuses(self, seconds):
        """Lo que la consola ha dicho del mando desde la última vez."""
        time.sleep(seconds)
        found, self.found = self.found, []
        return found


a = Phone()
before = time.clock_gettime_ns(time.CLOCK_UPTIME_RAW) // 1000
a.send(ASK_CLOCK, buttons=4242)
time.sleep(0.2)
check("la consola dice qué hora tiene, con el número de quien pregunta", len(a.clocks) == 1 and a.clocks[0][1] == 4242
      and before <= a.clocks[0][0] <= before + 200000)


def status():
    return urllib.request.urlopen(f"http://127.0.0.1:{PORT}/estado", timeout=3).read().decode()


quiet = status()
a.send(REPORT, code=123, buttons=40 | 9 << 16, axes=(130, 60, 59, 85))
time.sleep(0.1)
check("y enseña el retraso que cuenta cada receptor", quiet.startswith("receptores: 1, calidad 0 kbps, wifi -1, sin imagen nueva 0 ms, en cola ") and quiet.count("\n") == 1
      and "imagen 123 ms, sonido 130, reserva 60, 59 fps, saltos 0, pausa 85, llegada 40, vuelta 9, botones 0, paradas 1" in status())
a.send(QUALITY, code=CODE + 1, buttons=3000)
refused = a.statuses(0.2) == [BAD_CODE] and "tope de calidad" not in log()
a.send(QUALITY, code=CODE, buttons=6000)
time.sleep(0.2)
check("la calidad solo la cambia quien sabe el código", refused and "tope de calidad: 6000 kbps" in log())
a.send(STATE, buttons=1)
a.send(JOIN, code=CODE ^ 1 << 16)  # Solo cambia la mitad alta
check("con un código incorrecto no se juega", a.statuses(0.4) == [BAD_CODE] and "mando" not in log())
a.send(JOIN, code=CODE)
check("con el código correcto se crea el mando", a.statuses(0.9) == [STARTING, READY])

a.send(STATE, buttons=0xFFF40001, axes=(32767, -32768, 100, 0))
time.sleep(0.2)
check("los botones llegan, sin HOME ni captura", "botones=0001 izquierdo=32767,-32768 derecho=100,0" in log())

b, c = Phone(), Phone()
b.join()
c.join()
check("hasta tres a la vez, cada uno con su número", b.statuses(0.6)[-1:] == [READY] and c.statuses(0)[-1:] == [READY]
      and (a.numbers[-1], b.numbers[-1], c.numbers[-1]) == (2, 3, 4))
for p, bits in (a, 2), (b, 4), (c, 8):
    p.send(STATE, buttons=bits)
time.sleep(0.15)
check("cada uno mueve solo su mando", all(f"mando {n}: botones={bits:04x}" in log() for n, bits in ((2, 2), (3, 4), (4, 8)))
      and "mando 2: botones=0004" not in log() and "mando 3: botones=0008" not in log())


def keep(phones, seconds):
    """Los que siguen jugando mandan su estado sin parar, como la página."""
    for _ in range(int(seconds / 0.1)):
        for p in phones:
            p.send(STATE, buttons=1)
        time.sleep(0.1)


d = Phone()
d.join()
check("a un cuarto se le dice que no hay sitio", d.statuses(0.2) == [BUSY])
d.send(STATE, buttons=0x100)
time.sleep(0.1)
check("los botones de quien no juega se ignoran", "botones=0100" not in log())

d.kinds.clear()
d.send(MEDIA, code=0)
time.sleep(0.3)
d.kinds.clear()
keep((a, b, c), 1.5)
check("en «solo mando» no llega imagen ni sonido, pero sigue conectado", set(d.kinds) == {4})
d.send(MEDIA, code=1)
keep((a, b, c), 0.8)
check("y al quitarlo vuelve la imagen, desde un fotograma clave", next((k for k in d.kinds if k in (1, 3)), 0) == 3 and 1 in d.kinds)

b.send(STATE, buttons=0x20)
keep((a, c), 1.4)
check("si un móvil se calla, se sueltan solo sus botones", "mando 3: botones=0000" in log().split("mando 3: botones=0020")[1]
      and "mando 2: botones=0000" not in log().split("mando 3: botones=0020")[1])
d.join()
keep((a, c), 0.3)
check("otro puede tomar el relevo de uno que ya no responde",
      READY in d.statuses(0) and d.numbers[-1] == 3 and b.statuses(0) == [BUSY] and log().count("mando 3 conectado") == 1)

a.send(STATE, buttons=0x40)
time.sleep(0.05)
a.close()
time.sleep(0.4)
check("al desconectarse se sueltan los botones y el mando espera",
      "mando 2: botones=0000" in log().split("mando 2: botones=0040")[1] and "mandos retirados" not in log())
again = Phone()
for byte in frame(message(JOIN, code=CODE, buttons=a.device)):
    again.s.sendall(bytes([byte]))
    time.sleep(0.005)
again.s.sendall(frame(b"hola", opcode=9) + frame(b"\0" * 7) + frame(message(STATE, buttons=16)))
time.sleep(0.05)
again.s.sendall(frame(message(STATE, buttons=32)))
check("al volver recupera su mismo puesto, aunque los datos lleguen a trozos",
      again.statuses(0.5) == [READY] and again.numbers[-1] == 2 and log().count("mando 2 conectado") == 1
      and "mando 2: botones=0010" in log() and "mando 2: botones=0020" in log())
d.send(LEAVE)
time.sleep(0.2)
again.send(STATE, buttons=0x80)
time.sleep(0.1)
check("si uno se va, los demás siguen jugando", "mando 2: botones=0080" in log() and "mandos retirados" not in log())
c.send(LEAVE)
for p in b, c, d:
    p.close()
time.sleep(0.2)
c = again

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
c.send(STATE, buttons=0x200)
time.sleep(0.2)
check("los mensajes mal hechos cierran solo su conexión", all(closed) and "botones=0200" in log())

c.send(LEAVE)
time.sleep(0.3)
check("al irse el último se quitan los mandos", "mandos retirados" in log())



def own_address():
    """La dirección de este Mac en el wifi: hace de otro aparato. No llega a enviarse nada."""
    with socket.socket(socket.AF_INET, socket.SOCK_DGRAM) as s:
        s.connect(("192.0.2.1", 9))
        return s.getsockname()[0]


def ask(path, source=None):
    """Lo que contesta la consola a su propia app; con `source`, como si preguntara otro aparato del wifi."""
    with socket.create_connection(("127.0.0.1", PORT), 3, source_address=source and (source, 0)) as s:
        s.sendall(f"GET /{path} HTTP/1.1\r\nHost: 127.0.0.1:{PORT}\r\n\r\n".encode())
        answer = b"".join(iter(lambda: s.recv(4096), b"")).decode()
    return answer.split("\r\n\r\n", 1)[1].splitlines() if " 200 OK" in answer else answer.split("\r\n")[0]


LAN = own_address()
IPHONE, ANDROID = "Mozilla/5.0 (iPhone; CPU iPhone OS 19_0)", "Mozilla/5.0 (Linux; Android 16; Pixel 9) Mobile"
f, g = Phone(agent=IPHONE), Phone(host=LAN, agent=ANDROID)
f.join()
keep((), 0.5)
g.join()
keep((f, g), 1.2)
listed = ask("jugadores")
check("la app de la consola ve quién juega y con qué aparato",
      listed[0] in ("2 jugando 1 iPhone", "2 jugando 2 iPhone") and listed[1] == "3 jugando 1 Android"
      and listed[2] == "4 libre 0 -" and listed[-1] == "fuera 0")
check("desde otro aparato no se puede ver ni sacar a nadie",
      all("404" in ask(p, LAN) for p in ("jugadores", "sacar?3", "perdonar")) and "404" in ask("sacar?1") and "404" in ask("sacar?5"))
f.statuses(0)
g.statuses(0)
g.send(STATE, buttons=0x400)
time.sleep(0.05)
ask("sacar?3")
keep((f,), 0.4)
check("al sacar a uno se le quita el mando, se le dice y los demás siguen",
      g.statuses(0) == [KICKED] and f.statuses(0) == []
      and "jugador 3 sacado" in log() and ask("jugadores")[1] == "3 libre 0 -" and ask("jugadores")[-1] == "fuera 1")
g.send(JOIN, code=CODE)
other = Phone(host=LAN)
other.join()
c.statuses(0)
c.join(device=g.device)  # Con otra dirección, pero el mismo número
keep((f,), 0.4)
check("y no puede volver, ni abriendo la página otra vez", [p.statuses(0) for p in (g, other, c)] == [[KICKED]] * 3)
ask("perdonar")
g.join()
keep((f,), 0.8)
check("hasta que en la consola le dejan volver", g.statuses(0)[-1:] == [READY] and ask("jugadores")[-1] == "fuera 0"
      and log().split("jugador 3 sacado")[1].count("mando 3 conectado") == 1)
g.close()
keep((f,), 1.2)
gone = ask("jugadores")[1]
ask("sacar?3")
keep((f,), 0.4)
check("a quien se le cortó el wifi se le ve ausente, y también se le puede sacar",
      gone.startswith("3 ausente ") and gone.endswith(" Android") and ask("jugadores")[1] == "3 libre 0 -")
ask("perdonar")
ask("soltar", LAN)
still = ask("jugadores")[0]
f.statuses(0)
ask("soltar")
time.sleep(0.4)
check("antes de apagar el módulo se quitan todos los mandos, y solo si lo pide la consola",
      still.startswith("2 jugando ") and [l.split()[1] for l in ask("jugadores")[:3]] == ["libre"] * 3
      and log().endswith("mandos retirados\n") and ask("jugadores")[-1] == "fuera 0")
f.send(LEAVE)
for p in f, other:
    p.close()
time.sleep(0.2)

for _ in range(5):
    c.send(JOIN, code=CODE + 1)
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

e = Phone(ONE_PORT)
e.join()
seen = []
for i in range(40):
    e.send(STATE)
    seen += e.statuses(0.1)
check("si el juego no acepta más mandos, el móvil lo sabe", seen[-1:] == [WAITING] and e.errors[-1] == 0x1C24CA)
e.send(STATE, buttons=1)
time.sleep(0.05)
for i in range(30):
    e.send(STATE)
    time.sleep(0.1)

check("y puede volver a probar pulsando un botón", e.statuses(0) == [STARTING, WAITING])
