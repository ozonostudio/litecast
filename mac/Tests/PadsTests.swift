import CPads
import CProtocol
import XCTest

/// La consola, vista desde pads.c: qué mandos tiene conectados y en qué orden llegaron.
private enum FakeConsole {
    static var order: [Int32] = []
    static var rejects = false        // Quita cada mando en cuanto recibe algo de él
    static var attachError: UInt32 = 0
    static var attempts = 0
    static var realControllers = 0
    static var pressed: [Int32: UInt32] = [:]

    static var hardware = PadHardware(
        attach: { pad, error in
            attempts += 1
            error!.pointee = attachError
            if attachError == 0 { order.append(pad) }
            return attachError == 0
        },
        detach: { pad in order.removeAll { $0 == pad } },
        send: { pad, state, error in
            if rejects { order.removeAll { $0 == pad } }
            error!.pointee = order.contains(pad) ? 0 : 0x1c24ca
            pressed[pad] = order.contains(pad) ? state!.pointee.buttons : nil
            return order.contains(pad)
        })
}

@_cdecl("plat_log") public func ignoreLog(_ format: UnsafePointer<CChar>) {}

final class PadsTests: XCTestCase {
    private let lite: Int32 = 0, phone: Int32 = 1, second: Int32 = 2, third: Int32 = 3
    private var pads = Pads(), now: UInt32 = 1000, error: UInt32 = 0

    private func start() {
        FakeConsole.order = []; FakeConsole.pressed = [:]
        FakeConsole.rejects = false; FakeConsole.attachError = 0; FakeConsole.attempts = 0; FakeConsole.realControllers = 0
        withUnsafePointer(to: &FakeConsole.hardware) { pads_start(&pads, $0) }
    }

    /// Avanza en pasos de 5 ms con los mismos botones pulsados.
    @discardableResult
    private func run(_ ms: Int, lite: UInt32 = 0, phone: UInt32 = 0, choosing: Bool = false, readable: Bool = true) -> LcPadPhase {
        run(ms, lite: lite, phones: [phone, nil, nil], choosing: choosing, readable: readable)[0]
    }

    /// `phones`: los botones de cada móvil, o nil si no juega.
    @discardableResult
    private func run(_ ms: Int, lite: UInt32 = 0, phones: [UInt32?], choosing: Bool = false, readable: Bool = true) -> [LcPadPhase] {
        var results = [PadResult](repeating: PadResult(), count: phones.count)
        for _ in 0..<max(1, ms / 5) {
            now += 5
            let states = ([lite] + phones.map { $0 ?? 0 }).map { LcPad(buttons: $0, lx: 0, ly: 0, rx: 0, ry: 0) }
            var console = PadConsole(choosing: choosing, lite: readable,
                                     controllers: Int32(FakeConsole.realControllers + FakeConsole.order.count))
            pads_update(&pads, states, phones.map { $0 != nil }, &console, now, &results)
            if results[0].phase == LcPadFailed { break }
        }
        error = results[0].error
        return results.map(\.phase)
    }

    func testConsoleIsPlayerOne() {
        start()
        XCTAssertEqual(run(50), LcPadReady)
        XCTAssertEqual(FakeConsole.order, [lite, phone])
    }

    func testEveryPhoneGetsItsOwnController() {
        start()
        XCTAssertEqual(run(50, lite: 1, phones: [2, 4, 8]), [LcPadReady, LcPadReady, LcPadReady])
        XCTAssertEqual(FakeConsole.order, [lite, phone, second, third])
        XCTAssertEqual(FakeConsole.pressed, [lite: 1, phone: 2, second: 4, third: 8])
    }

    func testJoiningAndLeavingDoesNotDisturbTheOthers() {
        start()
        run(6000, phones: [0, nil, nil])
        run(50, phones: [0, 0, nil])
        XCTAssertEqual(run(50, phones: [nil, 0, nil]), [LcPadOff, LcPadReady, LcPadOff])
        XCTAssertEqual(FakeConsole.order, [lite, second])
        run(50, phones: [nil, 0, 0])
        XCTAssertEqual(FakeConsole.order, [lite, second, third])
        XCTAssertEqual(FakeConsole.attempts, 4, "Nadie se vuelve a conectar porque otro entre o salga")
        run(50, phones: [nil, nil, nil])
        XCTAssertEqual(FakeConsole.order, [])
    }

    /// En la pantalla de elegir mandos entra quien pulsa; al aceptar vuelven solo los que entraron.
    func testOnlyThoseWhoPressPlay() {
        start()
        run(6000, phones: [0, 0, 0])
        run(300, phones: [0, 0, 0], choosing: true)
        run(50, lite: 1, phones: [0, 0, 0], choosing: true)
        XCTAssertEqual(run(50, phones: [0, 1, 0], choosing: true), [LcPadWaiting, LcPadReady, LcPadWaiting])
        run(1000, phones: [0, 0, 0], choosing: true)
        FakeConsole.order = []
        run(50, phones: [0, 0, 0])
        XCTAssertEqual(FakeConsole.order, [lite, second])
        run(10, phones: [1, 0, 0])
        XCTAssertEqual(FakeConsole.order, [lite, second, phone])
    }

    func testJoiningWhileChoosingWaitsForAPress() {
        start()
        run(6000, phones: [0, nil, nil])
        run(300, phones: [0, nil, nil], choosing: true)
        XCTAssertEqual(run(300, phones: [0, 0, nil], choosing: true)[1], LcPadWaiting)
        XCTAssertEqual(run(10, phones: [0, 1, nil], choosing: true)[1], LcPadReady)
        XCTAssertEqual(FakeConsole.order, [second])
    }

    func testAFailedOneCanTryAgain() {
        start()
        run(100, phones: [0, nil, nil])
        FakeConsole.attachError = 0x1234
        XCTAssertEqual(run(10000, phones: [0, 0, nil]), [LcPadReady, LcPadFailed, LcPadOff])
        FakeConsole.attachError = 0
        XCTAssertEqual(run(1000, phones: [0, 0, nil])[1], LcPadFailed, "No insiste por su cuenta")
        run(10, phones: [0, nil, nil])
        XCTAssertEqual(run(10, phones: [0, 0, nil])[1], LcPadReady)
    }

    /// Lo que pasó en la consola real: se eligen los dos mandos y, al aceptar, el sistema los quita.
    func testBothComeBackAfterAcceptingWithoutPressingAnything() {
        start()
        run(8000)
        XCTAssertEqual(run(500, choosing: true), LcPadWaiting)
        XCTAssertEqual(FakeConsole.order, [])
        run(100, lite: 1, choosing: true)
        XCTAssertEqual(run(100, phone: 1, choosing: true), LcPadReady)
        XCTAssertEqual(FakeConsole.order, [lite, phone])
        run(1000, choosing: true)
        run(60, lite: 1, choosing: true)
        FakeConsole.order = []
        XCTAssertEqual(run(50, lite: 1), LcPadReady)
        XCTAssertEqual(FakeConsole.order, [lite, phone])
        run(50, lite: 2, phone: 4)
        XCTAssertEqual(FakeConsole.pressed, [lite: 2, phone: 4])
    }

    func testOnlyTheLostPadIsReplaced() {
        start()
        run(6000)
        FakeConsole.order = [phone]
        run(50)
        XCTAssertEqual(FakeConsole.order, [phone, lite])
        XCTAssertEqual(FakeConsole.attempts, 3)
    }

    func testHeldButtonDoesNotCountAsPressing() {
        start()
        run(100, phone: 1)
        XCTAssertEqual(run(500, phone: 1, choosing: true), LcPadWaiting)
        run(10, choosing: true)
        XCTAssertEqual(run(10, phone: 1, choosing: true), LcPadReady)
        XCTAssertEqual(FakeConsole.order, [phone])
    }

    /// Un juego de un jugador: el móvil no pulsa nada y no debe estorbar, pero la consola tiene que seguir respondiendo.
    func testWhoDoesNotPressStaysOutUntilTheyDo() {
        start()
        run(100)
        run(500, choosing: true)
        run(100, lite: 1, choosing: true)
        XCTAssertEqual(run(3000), LcPadWaiting)
        XCTAssertEqual(FakeConsole.order, [lite])
        XCTAssertEqual(run(10, phone: 1), LcPadReady)
        XCTAssertEqual(FakeConsole.order, [lite, phone])
    }

    /// Si se cierra la pantalla sin elegir, los controles de la consola vuelven con solo tocarlos.
    func testConsoleRecoversWithoutThePhone() {
        start()
        run(100)
        run(500, choosing: true)
        run(500)
        XCTAssertEqual(FakeConsole.order, [])
        run(10, lite: 1)
        XCTAssertEqual(FakeConsole.order, [lite])
    }

    func testStopsInsistingIfTheConsoleKeepsRemovingIt() {
        start()
        FakeConsole.realControllers = 1
        run(100)
        FakeConsole.rejects = true
        XCTAssertEqual(run(20000), LcPadWaiting)
        XCTAssertLessThan(FakeConsole.attempts, 15)
        FakeConsole.rejects = false
        XCTAssertEqual(run(10, phone: 1), LcPadReady)
    }

    func testReportsAnErrorIfItCannotBeCreated() {
        start()
        FakeConsole.attachError = 0x1234
        XCTAssertEqual(run(10000), LcPadFailed)
        XCTAssertEqual(error, 0x1234)
    }

    func testWithAnotherControllerOnlyThePhoneIsAdded() {
        start()
        FakeConsole.realControllers = 1
        run(3000, lite: 1)
        XCTAssertEqual(FakeConsole.order, [phone])
    }

    /// Lo que decía el registro de la consola real: al entrar el móvil no se copiaron los controles integrados,
    /// y ya no se volvía a mirar. Con el mando de verdad fuera, tienen que funcionar sin tocar el móvil.
    func testConsoleControlsReturnWhenTheOtherControllerLeaves() {
        start()
        FakeConsole.realControllers = 1
        run(3000)
        FakeConsole.realControllers = 0
        run(1000)
        XCTAssertEqual(FakeConsole.order, [phone, lite])
    }

    func testConsoleControlsJoinEvenIfTheyAreReadLate() {
        start()
        run(2000, readable: false)
        XCTAssertEqual(FakeConsole.order, [phone])
        run(50)
        XCTAssertEqual(FakeConsole.order, [phone, lite])
    }

    /// Aceptar con la A de la consola no debe añadir un tercer jugador si juegan un mando de verdad y el móvil.
    func testAcceptingOnTheConsoleDoesNotAddAThirdPlayer() {
        start()
        FakeConsole.realControllers = 1
        run(1000)
        FakeConsole.realControllers = 0
        run(300, choosing: true)
        FakeConsole.realControllers = 1
        run(600, choosing: true)
        run(100, phone: 1, choosing: true)
        run(100, lite: 1, choosing: true)
        run(1000)
        XCTAssertEqual(FakeConsole.order, [phone])
    }
}
