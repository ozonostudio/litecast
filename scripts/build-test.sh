#!/bin/bash
# Compila la app de prueba del codificador propio y la deja en dist/prueba/, lista para la microSD.
# Va aparte de LiteCast: no forma parte de su paquete.
set -euo pipefail
export DEVKITPRO="${DEVKITPRO:-/opt/devkitpro}"
ROOT="$(cd "$(dirname "$0")/.." && pwd)"
WORK="$(mktemp -d)"
trap 'rm -rf "$WORK"' EXIT
cp -R "$ROOT/console-test/." "$WORK/"
cp -R "$ROOT/console/encoder" "$WORK/encoder"
(cd "$WORK" && make MAKE=make)
mkdir -p "$ROOT/dist/prueba/switch"
cp "$WORK/LiteCast-Prueba.nro" "$ROOT/dist/prueba/switch/"
echo "Listo: $ROOT/dist/prueba/switch/LiteCast-Prueba.nro"
