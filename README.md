# LiteCast

Muestra en cualquier pantalla lo que juegas en una Nintendo Switch con custom firmware (Atmosphère): Lite, original u OLED.
Otras personas pueden jugar a la vez desde sus móviles, como mandos de la consola.
La consola sirve una página web en tu red, así que en la TV, el móvil o el ordenador no hay que instalar nada.

> **Estado: en pruebas en una sola consola real (Switch Lite).**
> LiteCast captura la imagen y el sonido por su cuenta, sin la grabadora de la consola: se ve HOME, los menús y los juegos.
> En carreras de Mario Kart 8, con un móvil mirando por wifi: 60 imágenes por segundo, unas 0,33 s de retraso y cuatro
> paradas de menos de un segundo en seis minutos. A quien juega se le guarda menos imagen, para que tenga menos retraso, y puede notar más cortes.
> El juego reconoce al móvil como segundo jugador.
> **Sin probar todavía:** varios jugadores reales a la vez, smart TV y los otros modelos de Switch.

## Instalar en la consola

1. Haz una copia de seguridad de la microSD.
2. Descarga `LiteCast-switch.zip` de la [última versión](https://github.com/ozonostudio/litecast/releases/latest) y descomprímelo
   en la raíz de la microSD. Tiene que **combinarse** con lo que ya hay.
3. Reinicia la consola y espera unos 15 segundos.
4. Abre LiteCast en el menú homebrew (Álbum) para ver el QR y la dirección, o en Ultrahand para ver la dirección.
   Desde los dos se enciende y apaga la transmisión.

**En un Mac no arrastres las carpetas a la microSD:** si Finder pregunta y eliges «Reemplazar», borra tus carpetas
`atmosphere` y `switch` enteras. Usa este comando, que solo añade archivos (cambia `NOMBRE` por el de tu tarjeta):

```bash
unzip -o ~/Downloads/LiteCast-switch.zip -d "/Volumes/NOMBRE"
```

Si tienes SysDVR, desactívalo para que no compitan por la consola.

Para desinstalar, borra `atmosphere/contents/00FF00004C434153`, `switch/LiteCast.nro` y `switch/.packages/LiteCast`.

### Con Ultrahand

Necesita Ultrahand 2.4.5 o posterior. Abre su menú, pasa a la página **Paquetes** y entra en **LiteCast**.
Es un archivo de texto (`switch/.packages/LiteCast/package.ini`) que dibuja el propio Ultrahand: no carga nada más en la consola.

Lo que apagues ahí o en la app vuelve a encenderse al reiniciar la consola.

### Si activaste «Grabar a 60 fps»

LiteCast ya no usa la grabadora de la consola, así que ese ajuste solo gasta. Si lo tienes puesto, Ultrahand enseña
**LiteCast → Quitar los 60 fps de la grabadora**: púlsalo y reinicia la consola.

## Ver la imagen

Con el dispositivo en el mismo wifi que la consola. Hasta 4 a la vez.

- **Móvil o tablet:** escanea con la cámara el QR de la app LiteCast de la consola.
- **TV u ordenador:** abre [ozonostudio.github.io/litecast](https://ozonostudio.github.io/litecast/) y escribe el código de
  8 números que muestran la app LiteCast y Ultrahand. Guarda la página en los favoritos: vale siempre, y recuerda el último código.
- **Sin la página:** escribe en el navegador solo la IP que muestra la consola, por ejemplo `192.168.1.50`.
  Si no abre, añade el puerto: `192.168.1.50:8080`.

### El código de 8 números

Es el único que hay: sirve para ver y para jugar.

- **Cada consola de la casa tiene el suyo,** así que también sirve para elegir a cuál conectarse.
- **Lleva dentro la dirección de la consola en tu red.** La página la calcula en tu propio dispositivo y no la envía a ningún
  servidor. La última cifra comprueba las demás, para avisar si te equivocas.
- **Da permiso para jugar.** Lleva también una clave que inventa la consola. Es corta: evita que alguien de tu wifi entre a jugar por
  descuido, pero no es una contraseña segura. Tras cinco intentos fallidos hay que esperar, cada vez más.
- **Es siempre el mismo,** aunque reinicies. Para cambiarlo, pulsa **Y** en la app LiteCast de la consola.
- **Solo funciona en el mismo wifi.** Desde fuera de casa no conecta.
- **Cambia si el router da otra IP a la consola.** Se evita reservándole una IP fija en el router.
- En redes `172.16.x.x` a `172.31.x.x` y `10.1.x.x` a `10.16.x.x` solo cabe la dirección, sin clave.
- En redes `10.17.x.x` a `10.255.x.x`, raras en casas, el código solo sirve para jugar; para entrar se usa la IP.

| Dispositivo | Cómo |
|---|---|
| Android, Mac, Windows, Linux | Cualquier navegador actual |
| iPhone | Safari, iOS 17.1 o posterior. El interruptor de silencio también calla la página |
| iPad | Safari |
| Smart TV Samsung o LG | El navegador que trae la TV |
| Android TV, Google TV, Fire TV | Instala antes un navegador |
| Apple TV, Chromecast | No tienen navegador: duplica la pantalla de un móvil u ordenador (añade retraso) |
| Mac, menor retraso | App nativa: hay que compilarla con `scripts/build-app.sh` |

## Jugar a distancia

La consola es siempre la principal: el juego corre en ella y sus controles son el jugador 1. Hasta **tres dispositivos** más
pueden conectarse a la vez como jugadores 2, 3 y 4. Vale cualquiera que esté viendo la página, con un mando conectado a él (por
Bluetooth o cable) o, en móviles y tabletas, con los botones que aparecen en pantalla. Necesita firmware 7.0.0 o posterior.

1. Cierra el juego en la consola. Si usas PhantomCtrl, SysDVR u OQB Remote Play, apágalos.
   Remote Play se enciende solo y ocupa la captura de la pantalla, así que LiteCast se queda sin imagen: quítalo (en OQB Updater,
   **Juego remoto → Quitar**) y reinicia la consola.
2. En cada móvil, escanea el QR de la app LiteCast y pulsa **Jugar**. Si entraste con la IP, te pedirá el
   código de 8 números la primera vez; después lo recuerda.
3. Cada uno verá qué jugador es. Cuando estéis todos, abre el juego y elige cuántos jugáis.

- **Solo mando:** si ya ves la consola o la TV, pulsa este botón. El dispositivo deja de recibir imagen y sonido, y solo manda
  los botones: es la forma con menos retraso, y deja más wifi para los demás.
- **Si aparece la pantalla de elegir mandos** (la abren algunos juegos, o «Cambiar modo de sujeción»), pulsa L y R primero en la
  consola y después en cada móvil, y acepta. El orden decide el número de cada jugador.
- El número que ve cada uno cuenta con una sola persona en la consola. Si hay más mandos conectados a ella, en el juego será
  más alto.
- **Para sacar a alguien,** abre la app LiteCast en la consola, pulsa **X** («Jugadores»), elígelo y pulsa **A**. No podrá volver a
  jugar hasta que pulses **X** en esa pantalla, o apagues y enciendas la transmisión. Podrá seguir mirando.
- **Para apagar LiteCast mientras alguien juega,** hazlo desde la app LiteCast. Si lo apagas desde Ultrahand, puede que no vuelva a
  encender hasta que reinicies la consola.
- **Si se corta el wifi,** se sueltan los botones de ese jugador y su puesto se guarda un minuto. Los demás siguen jugando.
- **Al irse el último** se quitan los mandos virtuales, y el juego puede pedirte que vuelvas a conectar los controles.
- La imagen llega siempre con algo de retraso, según el wifi: la página guarda solo la reserva que necesita para no cortarse.
- Nadie a distancia puede usar HOME ni capturar pantalla.
- En iPhone, añade la página a la pantalla de inicio para verla sin las barras de Safari.
- Todo va por el wifi de casa: desde otra red no se puede entrar.

Pulsa **Ver** para mirar la transmisión. Toca el centro de la imagen para mostrar u ocultar la barra inferior con
**Jugar**, **Sonido**, **Pantalla** y **Datos**. La barra se oculta sola tras diez segundos de inactividad.
Al pulsar **Jugar**, si hace falta el código, se envía al escribir el octavo dígito. **Cerrar** vuelve a la vista anterior.

En el teclado, `F` cambia la pantalla completa, `M` silencia y `Esc` vuelve atrás. Con el mando de la TV usa las flechas y OK.

## Límites

- Imagen a 1280×720 y hasta 60 fps, en HOME, los menús y los juegos. La calidad baja sola si la red no da abasto.
- Mientras la consola duerme no se captura ni se envía imagen: la página lo dice, y al despertarla la imagen vuelve sola.
- Al abrir o cerrar un juego, la imagen se para 3 segundos: es a propósito, para no bloquear la consola.
- El sonido es el del juego: en HOME no se oye nada.
- Un dispositivo con mal wifi pierde imágenes él solo; los demás no lo notan.
- Cualquiera en tu wifi puede ver la imagen, aunque para jugar hace falta el código: no lo uses en redes públicas.
- Usar custom firmware puede acabar en baneo de los servicios online de Nintendo.

## Si algo falla

La consola escribe lo que ocurre en `/config/litecast/log.txt`, en la microSD. El del arranque anterior queda en `log-anterior.txt`.
Las últimas líneas se leen también por wifi, en `http://IP/registro`.

## Desarrollo

| Carpeta | Contenido |
|---|---|
| `console/` | Módulo de sistema: captura, servidor web y WebSocket. `web/player.html` es el reproductor |
| `console/protocol/protocol.h` | Protocolo entre la consola y los receptores |
| `console/code/` | El código de 8 números, y cómo se sabe que la consola duerme |
| `docs/` | La página que pide ese código, para GitHub Pages |
| `console/pads/` | Cuándo se conecta y se recupera cada mando virtual. Las llamadas al sistema están en `source/pads_nx.c` |
| `console/video/` | Cabecera H.264 de baja latencia |
| `console/encoder/` | Captura de la pantalla y codificador propios, y control de calidad (`enc_rate.c`). `third_party/` son las descripciones del chip que publica NVIDIA |
| `console-test/` | `LiteCast-Prueba.nro`: banco de pruebas de la captura y el codificador; se actualiza por wifi mientras está abierta y guarda un informe en `/config/litecast/prueba`. También instala LiteCast por wifi |
| `console-app/` | App del menú homebrew. `ui.c` dibuja la pantalla y `qr.c` genera el QR. `third_party/` es la librería de letras stb_truetype |
| `console-ultrahand/` | Paquete de Ultrahand |
| `mac/` | App nativa, consola simulada (`litecast-sim`) y medidor (`litecast-probe`) |

```bash
./scripts/build-console.sh   # dist/LiteCast-switch.zip (necesita devkitPro con switch-dev)
./scripts/build-test.sh      # dist/prueba/switch/LiteCast-Prueba.nro
./scripts/run-test.py IP CLAVE   # con la app abierta en la consola: le manda la versión nueva por wifi y recoge los resultados
./scripts/run-test.py IP CLAVE --instalar   # instala el LiteCast de dist/sd en la consola, sin sacar la microSD
./scripts/run-test.py IP CLAVE --retraso    # dibuja una cuadrícula numerada en la consola, para medir cuánto tarda en llegar
./scripts/pad.py IP CODIGO "a, espera:1, abajo"   # pulsa botones como un jugador a distancia (sin HOME)
./scripts/phone-test.py IP CODIGO   # qué se le traba a cada dispositivo, con tres calidades de imagen
./scripts/watch-delay.py IP 30   # retraso real de cada dispositivo conectado (lo enseña http://IP/estado)
./scripts/build-app.sh       # dist/LiteCast.app (necesita Xcode)
swift run -c release litecast-sim   # consola simulada en http://localhost:8080 (--fps 60 para probar a 60)
./scripts/test-stream.sh     # pruebas de red, menos de un minuto
swift test                   # pruebas unitarias
```

`server.c` es el mismo archivo en la consola y en el simulador: solo cambia `platform.h`, que aísla lo que depende del sistema.

## Créditos

El funcionamiento del servicio `grc:d` y los parámetros H.264 de la consola se conocen gracias a
[SysDVR](https://github.com/exelix11/SysDVR), [libnx](https://github.com/switchbrew/libnx) y [switchbrew](https://switchbrew.org/wiki/GRC_services).

El codificador propio parte de la documentación de [NVIDIA](https://github.com/NVIDIA/open-gpu-doc) y de los ejemplos de
[libdrm](https://gitlab.freedesktop.org/mesa/libdrm), ambos con licencia MIT.

Los mandos virtuales (`console/source/pads_nx.c`) están adaptados de [PhantomCtrl](https://github.com/KazekiKitten/PhantomCrtl), de
KazekiKitten, y de su continuación para Switch Lite. Su licencia es AGPL-3.0, y por eso LiteCast usa la misma.
Que cada mando entre al pulsar un botón mientras la consola los está eligiendo es una idea de
[NX Remote Play](https://github.com/ElectroTamp/NX-Remote-Play), de ElectroTamp; no se ha usado su código.

## Licencia

[AGPL-3.0](LICENSE). Los archivos de `console/encoder/third_party/` conservan la suya (MIT).
LiteCast no tiene relación con Nintendo ni con NVIDIA.
