// swift-tools-version:5.9
import PackageDescription

let package = Package(
    name: "LiteCast",
    platforms: [.macOS(.v14)],
    targets: [
        // Solo la cabecera del protocolo, compartida por la consola y el receptor.
        .systemLibrary(name: "CProtocol", path: "console/protocol"),
        // El mismo server.c que corre en la consola, compilado para el Mac: lo usa el simulador.
        .target(name: "CConsole", dependencies: ["CProtocol", "CPads"], path: "console",
                exclude: ["protocol", "pads", "video", "web", "Makefile", "litecast.json", "toolbox.json",
                          "source/main.c", "source/platform_nx.c", "source/platform_nx.h", "source/pads_nx.c",
                          "source/capture_nx.c", "source/capture_nx.h", "source/sound_nx.c", "source/sound_nx.h",
                          "encoder", "code"],
                sources: ["source/server.c", "source/websocket.c"], publicHeadersPath: "include",
                cSettings: [.headerSearchPath("protocol")]),
        // Cuándo se conecta y se recupera cada mando virtual: lo mismo en la consola, el simulador y las pruebas.
        .target(name: "CPads", dependencies: ["CProtocol"], path: "console/pads", publicHeadersPath: "."),
        // La cabecera de vídeo de baja latencia, también compartida.
        .target(name: "CVideo", path: "console/video", publicHeadersPath: "."),
        // La parte del codificador propio que no depende del chip.
        .target(name: "CEncoder", path: "console/encoder", exclude: ["enc_hw.c", "screen_hw.c", "sound_hw.c", "third_party/ORIGEN.md"],
                sources: ["enc_setup.c", "enc_rate.c"], publicHeadersPath: "."),
        // El código de 8 números para conectarse.
        .target(name: "CCode", path: "console/code", publicHeadersPath: "."),
        // El QR de la app de la consola, para comprobar que se lee.
        .target(name: "CQr", path: "console-app/source", exclude: ["main.c"], sources: ["qr.c"], publicHeadersPath: "."),
        .target(name: "CSimPlatform", dependencies: ["CCode", "CConsole", "CPads"], path: "mac/CSimPlatform"),
        .target(name: "LiteCastCore", dependencies: ["CProtocol"], path: "mac/LiteCastCore"),
        .executableTarget(name: "LiteCast", dependencies: ["LiteCastCore"], path: "mac/LiteCast"),
        .executableTarget(name: "litecast-sim", dependencies: ["CConsole", "CProtocol", "CSimPlatform", "CVideo"], path: "mac/litecast-sim"),
        .executableTarget(name: "litecast-probe", dependencies: ["LiteCastCore"], path: "mac/litecast-probe"),
        .testTarget(name: "LiteCastTests", dependencies: ["LiteCastCore", "CQr", "CPads", "CVideo", "CEncoder", "CCode"], path: "mac/Tests"),
    ]
)
