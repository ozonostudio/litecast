"""Peticiones HTTP correctas y hostiles contra la consola simulada. Uso: test-http.py PUERTO PUERTO_CORTO"""
import socket
import sys
import time

PORT = int(sys.argv[1])
WEB_PORT = int(sys.argv[2])
HOST = f"127.0.0.1:{PORT}"


def check(name, ok):
    print(("ok    " if ok else "FALLO ") + name, flush=True)


def request(path="/", host=HOST, extra="", port=PORT):
    s = socket.create_connection(("127.0.0.1", port), timeout=4)
    s.sendall(f"GET {path} HTTP/1.1\r\nHost: {host}\r\n{extra}\r\n".encode())
    return s


def read_all(s):
    data = b""
    try:
        while chunk := s.recv(65536):
            data += chunk
    except (ConnectionResetError, TimeoutError):
        pass
    return data


# Conexiones de reserva que no piden nada, como las que abren los navegadores.
idle = [socket.create_connection(("127.0.0.1", PORT)) for _ in range(12)]
time.sleep(0.3)

head, _, body = read_all(request()).partition(b"\r\n\r\n")
page = open("console/web/player.html", "rb").read()
check("sirve la página entera aunque haya conexiones colgadas", head.startswith(b"HTTP/1.1 200") and body == page)
check("404 en rutas desconocidas", read_all(request("/otra")).startswith(b"HTTP/1.1 404"))
check("rechaza nombres de dominio ajenos", read_all(request(host="malo.example:8080")).startswith(b"HTTP/1.1 403"))

tls = socket.create_connection(("127.0.0.1", PORT), timeout=4)
tls.sendall(bytes.fromhex("1603010200010001fc0303") + b"\x11" * 200)
began = time.time()
check("rechaza HTTPS al instante", read_all(tls) == b"" and time.time() - began < 1)

WS = "Upgrade: websocket\r\nConnection: Upgrade\r\nSec-WebSocket-Version: 13\r\nSec-WebSocket-Key: dGhlIHNhbXBsZSBub25jZQ==\r\n"
check("rechaza el WebSocket desde otra web",
      read_all(request("/ws", extra=WS + "Origin: http://malo.example\r\n")).startswith(b"HTTP/1.1 403"))
check("cierra una petición demasiado larga", read_all(request(extra="X: " + "a" * 5000 + "\r\n")) == b"")

ws = request("/ws", extra=WS + f"Origin: http://{HOST}\r\n")
check("saludo WebSocket del RFC 6455", b"s3pPLMBiTxaQ9kYGzzhZRbK+xOo=" in ws.recv(200))
ws.close()

# En el puerto 80 los navegadores mandan la IP sola, sin puerto.
check("sirve la página escribiendo solo la IP", read_all(request(host="127.0.0.1", port=WEB_PORT)).endswith(page))
log = read_all(request("/registro"))
check("enseña el registro por wifi", log.startswith(b"HTTP/1.1 200") and b"escuchando en el puerto" in log)
ws = request("/ws", host="127.0.0.1", extra=WS + "Origin: http://127.0.0.1\r\n", port=WEB_PORT)
check("y el vídeo también conecta así", ws.recv(200).startswith(b"HTTP/1.1 101"))
ws.close()

stuck = socket.socket()
stuck.setsockopt(socket.SOL_SOCKET, socket.SO_RCVBUF, 4096)
stuck.connect(("127.0.0.1", PORT))
stuck.sendall(f"GET /ws HTTP/1.1\r\nHost: {HOST}\r\n{WS}\r\n".encode())
time.sleep(4)  # Se conecta y no lee nunca.

# El envío de las imágenes: repartido siempre, salvo un momento cuando se pide para comparar.
def sending(path):
    return read_all(request(path)).decode(errors="replace")
check("las imágenes se envían repartidas", "envio repartido" in sending("/estado"))
check("se puede enviar de golpe para comparar", "envio seguido" in sending("/estado?seguido"))
time.sleep(3.3)
check("y vuelve solo a repartir", "envio repartido" in sending("/estado"))
