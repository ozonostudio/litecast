#!/bin/bash
# Compila el módulo y la app de la consola, añade el paquete de Ultrahand y deja en dist/sd/
# lo que hay que copiar a la raíz de la microSD.
set -euo pipefail
export DEVKITPRO="${DEVKITPRO:-/opt/devkitpro}"
ROOT="$(cd "$(dirname "$0")/.." && pwd)"
TID=00FF00004C434153

# make no admite rutas con espacios: se compila en una carpeta temporal, y MAKE=make evita
# la ruta completa del make de Xcode, que también puede tenerlos.
WORK="$(mktemp -d)"
trap 'rm -rf "$WORK"' EXIT
cp -R "$ROOT/console" "$ROOT/console-app" "$WORK/"
cp -R "$ROOT/console/protocol" "$ROOT/console/code" "$WORK/console-app/"
(cd "$WORK/console" && make MAKE=make "$@")
(cd "$WORK/console-app" && make MAKE=make "$@")

rm -rf "$ROOT/dist/sd"
MODULE="$ROOT/dist/sd/atmosphere/contents/$TID"
ULTRAHAND="$ROOT/dist/sd/switch/.packages/LiteCast"
mkdir -p "$MODULE/flags" "$ULTRAHAND"
cp "$WORK/console/litecast.nsp" "$MODULE/exefs.nsp"
cp "$ROOT/console/toolbox.json" "$MODULE/toolbox.json"
: > "$MODULE/flags/boot2.flag"
cp "$WORK/console-app/LiteCast.nro" "$ROOT/dist/sd/switch/LiteCast.nro"
cp "$ROOT/console-ultrahand/package.ini" "$ULTRAHAND/package.ini"
(cd "$ROOT/dist/sd" && rm -f ../LiteCast-switch.zip && zip -qrX ../LiteCast-switch.zip atmosphere switch)
echo "Listo: $ROOT/dist/LiteCast-switch.zip"
