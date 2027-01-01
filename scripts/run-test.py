#!/usr/bin/env python3
"""Habla por wifi con LiteCast-Prueba, que tiene que estar abierta en la consola: enseña la dirección y la clave.
Uso: run-test.py IP CLAVE [opción]
  (sin opción)   manda la última LiteCast-Prueba, la pone en marcha y recoge los resultados en dist/prueba/resultados/
  --sin-enviar   repite la prueba con la versión que ya está abierta
  --sonido       con cualquiera de las dos anteriores: solo la prueba de sonido
  --retraso      igual, pero solo la cuadrícula para medir el retraso
  --sesiones     igual, pero solo cuenta quién ocupa el servicio de captura; apaga y enciende LiteCast una vez
  --instalar     instala el LiteCast de dist/sd en la microSD y lo vuelve a encender
  --registro     trae el registro de LiteCast"""
import hashlib
import pathlib
import re
import socket
import sys
import time

ROOT = pathlib.Path(__file__).resolve().parent.parent
NRO = ROOT / "dist/prueba/switch/LiteCast-Prueba.nro"
SD = ROOT / "dist/sd"
PARTS = {  # El módulo, el primero: es lo que transmite, y si algo se corta después ya está puesto.
    "modulo": "atmosphere/contents/00FF00004C434153/exefs.nsp",
    "app": "switch/LiteCast.nro",
    "ultrahand": "switch/.packages/LiteCast/package.ini",
}
PORT = 28772


class Refused(Exception):
    pass


def connect(ip, key, wait):
    """Conecta y da la clave. Insiste hasta `wait` segundos: la app tarda en volver a abrirse."""
    limit = time.monotonic() + wait
    while True:
        try:
            s = socket.create_connection((ip, PORT), 3)
            s.settimeout(10)
            s.sendall(f"LC {key}\n".encode())
            answer = s.makefile("rb")
            line = answer.readline(100)
            if line == b"OK\n":
                return s, answer
            s.close()
            if line:
                raise Refused(line[2:].decode("utf-8", "replace").strip())
        except OSError:
            pass
        if time.monotonic() > limit:
            raise Refused("la consola no responde. ¿Está abierta LiteCast-Prueba y en el mismo wifi?")
        time.sleep(0.5)


def receive(connection, stream, folder):
    """Devuelve True si la prueba llegó hasta el final."""
    connection.settimeout(40)  # La parte más larga sin avisar dura unos 10 s
    with open(folder / "en-vivo.txt", "w", encoding="utf-8") as live:
        while line := stream.readline(1024):
            if line == b"E\n":
                return True
            if line.startswith(b"T "):
                text = line[2:].decode("utf-8", "replace").rstrip()
                print(text, flush=True)
                live.write(text + "\n")
                live.flush()  # Si la consola se cuelga, la última línea dice dónde.
            elif match := re.fullmatch(rb"F (\d{1,9}) ([\w-][\w.-]{0,60})\n", line):
                left = int(match[1])
                with open(folder / match[2].decode(), "wb") as out:
                    while left:
                        block = stream.read(min(left, 65536))
                        if not block:
                            return False
                        out.write(block)
                        left -= len(block)
            else:
                raise ValueError(f"mensaje inesperado: {line[:60]!r}")
    return False


def send_file(connection, stream, path, name):
    data = path.read_bytes()
    connection.settimeout(60)
    connection.sendall(f"N {len(data)} {hashlib.sha256(data).hexdigest()} {name}\n".encode() + data)
    answer = stream.readline(200)
    if answer != b"L\n":
        raise Refused(f"{name}: " + (answer[2:].decode("utf-8", "replace").strip() or "se cortó"))


def main():
    args = [a for a in sys.argv[1:] if not a.startswith("--")]
    options = {a for a in sys.argv[1:] if a.startswith("--")}
    if (len(args) != 2 or not re.fullmatch(r"[0-9.]{7,15}", args[0]) or not re.fullmatch(r"\d{6}", args[1])
            or options - {"--sin-enviar", "--sonido", "--retraso", "--sesiones", "--instalar", "--registro"}
            or len(options - {"--sonido", "--retraso", "--sesiones"}) > 1):
        sys.exit(__doc__)
    complete = False
    try:
        if "--instalar" in options:
            # La app de la tarjeta puede ser antigua y no saber instalar: abriría el archivo como si fuera ella misma.
            connection, stream = connect(*args, 15)
            send_file(connection, stream, NRO, "prueba")
            connection.close()
            time.sleep(3)
            for name, path in PARTS.items():  # Cada uno por su lado: si se corta, solo se repite ese.
                for left in (2, 1, 0):
                    try:
                        connection, stream = connect(*args, 15)
                        send_file(connection, stream, SD / path, name)
                        connection.close()
                        break
                    except (Refused, OSError) as error:
                        print(f"{path}: {error}", flush=True)
                        if "no arranca" in str(error):  # Ya está en la tarjeta: arrancará al reiniciar la consola.
                            break
                        if not left:
                            raise
                print(f"Instalado: {path}", flush=True)
            return
        connection, stream = connect(*args, 10)
        if not options - {"--sonido", "--retraso", "--sesiones"}:
            send_file(connection, stream, NRO, "prueba")
            connection.close()
            print("Versión nueva enviada; la consola la está abriendo.", flush=True)
            time.sleep(1)
            connection, stream = connect(*args, 40)
        folder = ROOT / "dist/prueba/resultados" / time.strftime("wifi-%m%d-%H%M%S")
        folder.mkdir(parents=True)
        connection.sendall(b"G\n" if "--registro" in options else b"S\n" if "--sonido" in options
                           else b"L\n" if "--retraso" in options
                           else b"C\n" if "--sesiones" in options else b"R\n")
        complete = receive(connection, stream, folder)
    except Refused as error:
        sys.exit(f"No se pudo: {error}")
    except (OSError, ValueError) as error:
        print(f"Se cortó: {error}")
    print(("Completa. " if complete else "La consola no terminó; ") + f"resultados en {folder}")
    sys.exit(0 if complete else 1)


if __name__ == "__main__":
    main()
