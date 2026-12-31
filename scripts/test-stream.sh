#!/bin/bash
# Prueba el servidor de la consola (server.c) contra el receptor, usando la consola simulada.
# Los escenarios son independientes y corren a la vez, cada uno en su puerto. Tarda unos 15 s.
set -uo pipefail
cd "$(dirname "$0")/.."
swift build -c release >/dev/null || exit 1
BIN="$PWD/.build/release"
OUT="$(mktemp -d)"
trap 'kill $(jobs -p) 2>/dev/null; rm -rf "$OUT"' EXIT

sim() { "$BIN/litecast-sim" --port "$@" & SIM=$!; sleep 0.7; }
probe() { "$BIN/litecast-probe" 127.0.0.1 "$@"; }
num() { sed -nE "s/.*$2: ([0-9]+).*/\1/p" "$1" | tail -1; }
check() { if [ "$2" -eq 1 ]; then echo "ok    $1"; else echo "FALLO $1"; fi; }

basic() {
    # Dos funciones con el mismo nombre no dan error en el navegador: la segunda pisa a la primera sin avisar.
    n=$(grep -oE '^  function [A-Za-z0-9_]+' console/web/player.html | sort | uniq -d | wc -l); check "la página no repite nombres de función" $((n == 0))
    nc -l 9111 & NC=$!; sleep 0.2
    sim 9101 --web-port 9111 > "$OUT/basic.log"
    probe 6 9101 "$OUT/frame.png" > "$OUT/basic"
    kill $SIM $NC
    grep -q "puerto 9111 no disponible" "$OUT/basic.log"; check "si no puede abrir el puerto corto, sigue con el normal" $((! $?))
    grep -q 1280x720 "$OUT/basic"; check "vídeo a 1280x720" $((! $?))
    n=$(num "$OUT/basic" decodificados); check "unos 30 fps durante 6 s ($n fotogramas)" $((n >= 150))
    check "sin errores de decodificación" $(( $(num "$OUT/basic" errores) == 0 ))
}
no_game() {
    sim 9102 --no-game 4 >/dev/null
    probe 8 9102 > "$OUT/nogame"
    kill $SIM
    check "sin juego: la conexión se mantiene con pings" $(( $(num "$OUT/nogame" pings) >= 2 && $(num "$OUT/nogame" conexiones) == 1 ))
    check "el vídeo empieza al abrir el juego" $(( $(num "$OUT/nogame" decodificados) >= 60 ))
}
home() {
    sim 9112 --no-game 4 --game-for 4 > "$OUT/home.log"
    probe 12 9112 > "$OUT/home"
    kill $SIM
    n=$(num "$OUT/home" "capturas de pantalla")
    check "en HOME se ve la pantalla sin la grabadora ($n capturas en unos 7 s)" $((n >= 80))
    check "todas las capturas llegan enteras" $(( $(num "$OUT/home" malas) == 0 ))
    v=$(num "$OUT/home" decodificados); check "al abrir el juego vuelve el vídeo ($v fotogramas en 4 s)" $((v >= 90))
    check "y vuelve sin imágenes rotas" $(( $(num "$OUT/home" "saltos sin clave") == 0 && $(num "$OUT/home" errores) == 0 ))
    check "todo en la misma conexión" $(( $(num "$OUT/home" conexiones) == 1 ))
    [ "$(grep -c "pantalla: .* capturas" "$OUT/home.log")" -ge 1 ]; check "la consola anota cuántas capturas hizo" $((! $?))
}
asleep() {
    sim 9118 --asleep-from 4 > "$OUT/asleep.log"
    probe 12 9118 > "$OUT/asleep"
    kill $SIM
    grep -q "error de captura 1: 0xffffffff" "$OUT/asleep"; check "al dormir la consola se avisa a quien mira" $((! $?))
    n=$(num "$OUT/asleep" decodificados); check "dormida no manda imagen y al despertar vuelve ($n fotogramas)" $((n >= 180 && n <= 270))
    check "sin imágenes rotas y en la misma conexión" $(( $(num "$OUT/asleep" errores) == 0 && $(num "$OUT/asleep" conexiones) == 1 ))
}
taken() {
    sim 9119 --taken-for 4 > "$OUT/taken.log"
    probe 9 9119 > "$OUT/taken"
    kill $SIM
    grep -q "error de captura 1: 0xfffffffe" "$OUT/taken"; check "si otro programa ocupa la captura se avisa a quien mira" $((! $?))
    n=$(num "$OUT/taken" decodificados); check "y al quedar libre llega la imagen en la misma conexión ($n fotogramas)" $((n >= 90 && $(num "$OUT/taken" conexiones) == 1))
}
glitches() {
    sim 9116 --no-game 600 --screen-glitch > "$OUT/glitches.log"
    probe 6 9116 > "$OUT/glitches"
    kill $SIM
    n=$(num "$OUT/glitches" "capturas de pantalla"); check "si falla alguna captura suelta, la imagen no se para, y luego afloja ($n en 6 s)" $((n >= 45 && n <= 75))
    ! grep -q "error de captura" "$OUT/glitches" && [ "$(grep -c "captura de pantalla: error" "$OUT/glitches.log")" -eq 1 ]
    check "y no se avisa a nadie, solo una vez en el registro" $((! $?))
}
no_screen() {
    sim 9113 --no-game 4 --screen-error > "$OUT/noscreen.log"
    probe 8 9113 > "$OUT/noscreen"
    kill $SIM
    grep -q "error de captura 8: 0x2a2" "$OUT/noscreen" && [ "$(grep -c "captura de pantalla: error" "$OUT/noscreen.log")" -eq 1 ]
    check "si no puede capturar la pantalla, avisa una vez en el registro" $((! $?))
    check "y el juego se ve igualmente" $(( $(num "$OUT/noscreen" decodificados) >= 60 ))
}
several() {
    sim 9103 >/dev/null
    for i in 1 2 3 4; do probe 6 9103 > "$OUT/viewer$i" & V[$i]=$!; done
    sleep 2
    probe 2 9103 > "$OUT/viewer5"
    wait "${V[@]}"
    kill $SIM
    ok=1; for i in 1 2 3 4; do [ "$(num "$OUT/viewer$i" decodificados)" -ge 140 ] && [ "$(num "$OUT/viewer$i" conexiones)" -eq 1 ] || ok=0; done
    check "cuatro dispositivos a la vez, todos con vídeo completo" $ok
    grep -q "consola llena" "$OUT/viewer5"; check "al quinto se le avisa" $((! $?))
}
hostile() {
    sim 9104 --web-port 9114 > "$OUT/hostile.log"
    probe 9 9104 > "$OUT/neighbour" & P=$!
    python3 -I scripts/test-http.py 9104 9114 || echo "FALLO scripts/test-http.py se interrumpió"
    wait $P
    check "un receptor que no lee no tumba a los demás" $(( $(num "$OUT/neighbour" decodificados) >= 220 && $(num "$OUT/neighbour" conexiones) == 1 ))
    probe 3 9104 > "$OUT/after"
    kill $SIM
    check "sigue atendiendo después" $(( $(num "$OUT/after" decodificados) >= 60 ))
}
restart() {
    sim 9105 >/dev/null
    probe 11 9105 > "$OUT/restart" & P=$!
    sleep 3; kill -9 $SIM; wait $SIM 2>/dev/null; sleep 1
    sim 9105 >/dev/null
    wait $P
    kill $SIM
    check "reconecta sola si la consola se reinicia" $(( $(num "$OUT/restart" conexiones) == 2 && $(num "$OUT/restart" decodificados) >= 150 ))
}
player() {
    "$BIN/litecast-sim" --port 9107 --code 87654321 --choose-pads 2 > "$OUT/choose.log" & CHOOSE=$!
    "$BIN/litecast-sim" --port 9117 --code 87654321 --one-player > "$OUT/one.log" & ONE=$!
    sim 9106 --code 87654321 > "$OUT/player.log"
    python3 -I scripts/test-player.py 9106 "$OUT/player.log" 87654321 9107 9117 || echo "FALLO scripts/test-player.py se interrumpió"
    grep -q "perdido: 0x1c24ca" "$OUT/choose.log" && [ "$(grep -c "mando 2 conectado" "$OUT/choose.log")" -eq 3 ]
    check "y la consola simulada lo había quitado de verdad" $((! $?))
    [ "$(grep -c "mando 2 conectado" "$OUT/one.log")" -le 10 ]; check "y la consola no insiste sin parar" $((! $?))
    kill $SIM $CHOOSE $ONE
}

slow() {
    sim 9108 --code 87654321 > "$OUT/slow.log"
    python3 -I scripts/test-slow.py 9108 30 87654321 || echo "FALLO scripts/test-slow.py se interrumpió"
    kill $SIM
    check "con un receptor lento baja la calidad" $(( $(grep -c "el wifi se atasca" "$OUT/slow.log") > 0 ))
}
slow_home() {
    sim 9115 --no-game 600 >/dev/null
    python3 -I scripts/test-slow.py 9115 0 || echo "FALLO scripts/test-slow.py se interrumpió"
    kill $SIM
}
slow60() {
    sim 9109 --fps 60 --code 87654321 >/dev/null
    python3 -I scripts/test-slow.py 9109 60 87654321 || echo "FALLO scripts/test-slow.py se interrumpió"
    kill $SIM
}
fast() {
    sim 9110 --fps 60 > "$OUT/fast.log"
    probe 13 9110 > "$OUT/fast"
    kill $SIM
    n=$(num "$OUT/fast" decodificados); check "a 60 fps llegan todas al receptor ($n en 13 s)" $((n >= 720))
    grep -qE "video: (59|60)\.[0-9] fps" "$OUT/fast.log"; check "la consola anota los 60 fps en su registro" $((! $?))
}

# Las que miden tiempos van aparte: con todas a la vez, el Mac no da abasto y fallan sin que haya nada mal.
for group in "basic no_game home asleep taken glitches no_screen several hostile restart player" "slow slow60 slow_home fast"; do
    PIDS=()
    for t in $group; do $t > "$OUT/$t.result" 2>"$OUT/$t.err" & PIDS+=($!); done
    wait "${PIDS[@]}"
done
cat "$OUT"/*.result
[ -n "${KEEP:-}" ] && cp -R "$OUT" "$KEEP"
! grep -q FALLO "$OUT"/*.result
