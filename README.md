# LiteCast

Muestra en cualquier pantalla lo que juegas en una Nintendo Switch con custom firmware (Atmosphère): Lite, original u OLED.
Desde un móvil también se puede jugar como jugador 2.
La consola sirve una página web en tu red, así que en la TV, el móvil o el ordenador no hay que instalar nada.

> **Estado: primeras pruebas en una consola real.** En una Switch Lite, el juego ya reconoce al móvil como segundo jugador.
> Con la 0.5.2, los dos mandos siguen conectados tras aceptar en la pantalla de elegir mandos. Lo nuevo de la 0.6 (envío por separado,
> reserva ajustable y 60 fps) va mejor, aunque a 60 fps la grabadora de la consola dio 46,8 de media. El código de 8 números de la
> 0.7 está probado solo contra una consola simulada.

## Instalar en la consola

1. Haz una copia de seguridad de la microSD.
2. Descomprime `dist/LiteCast-switch.zip` en la raíz de la microSD. Tiene que **combinarse** con lo que ya hay.
3. Reinicia la consola y espera unos 15 segundos.
4. Abre LiteCast en el menú homebrew (Álbum) para ver el QR y la dirección, o en Ultrahand para ver la dirección.
   Desde los dos se enciende y apaga la transmisión.

**En un Mac no arrastres las carpetas a la microSD:** si Finder pregunta y eliges «Reemplazar», borra tus carpetas
`atmosphere` y `switch` enteras. Usa este comando, que solo añade archivos (cambia `NOMBRE` por el de tu tarjeta):

```bash
unzip -o dist/LiteCast-switch.zip -d "/Volumes/NOMBRE"
```

Si tienes SysDVR, desactívalo: los dos usan el mismo servicio de captura.

Para desinstalar, borra `atmosphere/contents/00FF00004C434153`, `switch/LiteCast.nro` y `switch/.packages/LiteCast`.

### Con Ultrahand

Necesita Ultrahand 2.4.5 o posterior. Abre su menú, pasa a la página **Paquetes** y entra en **LiteCast**.
Es un archivo de texto (`switch/.packages/LiteCast/package.ini`) que dibuja el propio Ultrahand: no carga nada más en la consola.

Lo que apagues ahí o en la app vuelve a encenderse al reiniciar la consola.

### 60 fps (experimental)

En Ultrahand, **LiteCast → Grabar a 60 fps**, y reinicia la consola. Viene apagado. Cambia el ajuste del grabador de la propia consola
en `atmosphere/config/system_settings.ini`, y antes guarda una copia en `config/litecast/system_settings.copia.ini`.

- Solo se nota en juegos que ya van a 60. Está sin confirmar en firmware 23.6.0.
- Según quienes lo usan [con SysDVR](https://github.com/exelix11/SysDVR/issues/147), suele necesitar overclock, puede bajar el rendimiento
  de los juegos y acorta los clips del botón de captura a unos 15 segundos.
- Para saber si funciona, pulsa **Datos** en la página, o busca `video:` en el registro.
- Para deshacerlo, apágalo ahí y reinicia. Si la consola no arrancara, pon la copia en su sitio desde el ordenador.

## Ver la imagen

Con el dispositivo en el mismo wifi que la consola. Hasta 4 a la vez.

- **Móvil o tablet:** escanea con la cámara el QR de la app LiteCast de la consola.
- **TV u ordenador:** abre [ozonostudio.github.io/litecast](https://ozonostudio.github.io/litecast/) y escribe el código de
  8 números que muestran la app LiteCast y Ultrahand. Guarda la página en los favoritos: vale siempre, y recuerda el último código.
- **Sin la página:** escribe en el navegador solo la IP que muestra la consola, por ejemplo `192.168.1.50`.
  Si no abre, añade el puerto: `192.168.1.50:8080`.

### El código de 8 números

- **Cada consola de la casa tiene el suyo,** así que también sirve para elegir a cuál conectarse.
- **Lleva dentro la dirección de la consola en tu red.** La página la calcula en tu propio dispositivo y no la envía a ningún
  servidor. La última cifra comprueba las demás, para avisar si te equivocas.
- **No es una contraseña:** dice dónde está la consola, no quién puede verla. Para jugar sigue haciendo falta el de 4 cifras.
- **Solo funciona en el mismo wifi.** Desde fuera de casa no conecta.
- **Cambia si el router da otra IP a la consola.** Se evita reservándole una IP fija en el router.
- No hay código en redes `10.128.x.x` a `10.255.x.x`, raras en casas; ahí se usa la IP.

| Dispositivo | Cómo |
|---|---|
| Android, Mac, Windows, Linux | Cualquier navegador actual |
| iPhone | Safari, iOS 17.1 o posterior. El interruptor de silencio también calla la página |
| iPad | Safari |
| Smart TV Samsung o LG | El navegador que trae la TV |
| Android TV, Google TV, Fire TV | Instala antes un navegador |
| Apple TV, Chromecast | No tienen navegador: duplica la pantalla de un móvil u ordenador (añade retraso) |
| Mac, menor retraso | App nativa `dist/LiteCast.app` |

## Jugar como jugador 2

Vale cualquier dispositivo que esté viendo la página, con un mando conectado a él (por Bluetooth o cable) o, en móviles y
tabletas, con los botones que aparecen en pantalla. Necesita firmware 7.0.0 o posterior.

1. Cierra el juego en la consola. Si usas PhantomCtrl, SysDVR u OQB Remote Play, apágalos.
2. En el móvil, escanea el QR de la app LiteCast y pulsa **Jugar**. Si entraste escribiendo la dirección, te pedirá el
   código de 4 cifras que muestran la app y Ultrahand; cambia cada vez que arranca la transmisión.
3. Cuando ponga «Eres el jugador 2», abre el juego y elige dos jugadores.

- **La consola y el móvil juegan a la vez.** Los controles de la propia consola pasan a ser el jugador 1.
- **Si aparece la pantalla de elegir mandos** (la abren algunos juegos, o «Cambiar modo de sujeción»), pulsa L y R primero en la
  consola y después en el móvil, y acepta. El orden decide quién es el jugador 1.
- **Si se corta el wifi,** se sueltan los botones y el puesto se guarda un minuto.
- **Al dejar de jugar** se quitan los dos mandos virtuales, y el juego puede pedirte que vuelvas a conectar los controles.
- La imagen del móvil llega con algo de retraso, según el wifi: la página guarda solo la reserva que necesita para no cortarse.
  Para juegos rápidos, mira la pantalla de la consola y usa el móvil solo como mando.
- Juega un dispositivo a la vez, y no puede usar HOME ni capturar pantalla.
- En iPhone, añade la página a la pantalla de inicio para verla sin las barras de Safari.

Teclas en la página: `F` pantalla completa, `M` silenciar. Con el mando de la TV, flechas y OK.

## Límites

- 1280×720 a 30 fps, o a 60 si lo activas: es lo que da el grabador de la propia consola.
- Un dispositivo con mal wifi pierde imágenes él solo; los demás no lo notan.
- Solo se ve el juego, y solo si permite grabar vídeo. El menú HOME no se transmite.
- Cualquiera en tu wifi puede ver la imagen, aunque para jugar hace falta el código: no lo uses en redes públicas.
- Usar custom firmware puede acabar en baneo de los servicios online de Nintendo.

## Si algo falla

La consola escribe lo que ocurre en `/config/litecast/log.txt`, en la microSD. El del arranque anterior queda en `log-anterior.txt`.

## Desarrollo

| Carpeta | Contenido |
|---|---|
| `console/` | Módulo de sistema: captura, servidor web y WebSocket. `web/player.html` es el reproductor |
| `console/protocol/protocol.h` | Protocolo entre la consola y los receptores |
| `console/code/` | El código de 8 números |
| `docs/` | La página que pide ese código, para GitHub Pages |
| `console/pads/` | Cuándo se conecta y se recupera cada mando virtual. Las llamadas al sistema están en `source/pads_nx.c` |
| `console/video/` | Cabecera H.264 de baja latencia |
| `console/encoder/` | Codificador propio, en pruebas: aún no lo usa el módulo. `third_party/` son las descripciones del chip que publica NVIDIA |
| `console-test/` | `LiteCast-Prueba.nro`: prueba ese codificador en la consola y guarda un informe en `/config/litecast/prueba` |
| `console-app/` | App del menú homebrew. `qr.c` genera el QR |
| `console-ultrahand/` | Paquete de Ultrahand |
| `mac/` | App nativa, consola simulada (`litecast-sim`) y medidor (`litecast-probe`) |

```bash
./scripts/build-console.sh   # dist/LiteCast-switch.zip (necesita devkitPro con switch-dev)
./scripts/build-test.sh      # dist/prueba/switch/LiteCast-Prueba.nro
./scripts/build-app.sh       # dist/LiteCast.app (necesita Xcode)
swift run -c release litecast-sim   # consola simulada en http://localhost:8080 (--fps 60 para probar a 60)
./scripts/test-stream.sh     # pruebas de red, unos 15 s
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
