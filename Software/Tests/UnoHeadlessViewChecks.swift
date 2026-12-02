import AppKit
import Darwin
import Synchronization
import SwiftUI

@main
struct UnoHeadlessViewChecks {
    @MainActor static func main() {
        let app = NSApplication.shared
        app.setActivationPolicy(.accessory)
        Task { @MainActor in
            do {
                try await run()
                Darwin.exit(EXIT_SUCCESS)
            } catch {
                FileHandle.standardError.write(Data("\(error.localizedDescription)\n".utf8))
                Darwin.exit(EXIT_FAILURE)
            }
        }
        app.run()
    }

    @MainActor private static func run() async throws {
        try await checkHeadlessTransport()
        let output = URL(fileURLWithPath: CommandLine.arguments[1], isDirectory: true)
        let fixture = output.appendingPathComponent(UUID().uuidString, isDirectory: true)
        try FileManager.default.createDirectory(at: fixture, withIntermediateDirectories: false)
        defer { try? FileManager.default.removeItem(at: fixture) }
        let project = try StreamProjectStore.create(named: "Headless layout checks", in: fixture)
        try await checkSavedUnoOverview(in: project, output: output)
        try await checkExactMetalDots(output: output)
        let bench = StreamingBench()
        precondition(bench.board == .unoR4)
        precondition(bench.ports.allSatisfy { bench.boardHints[$0] == nil || bench.boardHints[$0] == .unoR4 })
        bench.selectBoard(.picoW)
        precondition(bench.board == .picoW)
        bench.selectBoard(.unoR4)
        precondition(bench.board == .unoR4)
        print("PASS: a fresh app model selects Uno and can switch to Pico.")
        bench.project = project
        bench.page = .manual
        bench.page = .headless
        precondition(bench.mode == .manual)
        let status = UnoHeadlessStatus("SB1 HEADLESS id=00000001 state=saved result=ok seconds=3600 cid=0000000000000042 bytes=250400000000 used=743000000 saved=360000000 ticket=00000000 mounted=1 stack=3000")
        precondition(status?.multipleRuns == false && status?.freeBytes == 249657000000)
        let latest = UnoHeadlessStatus("SB1 HEADLESS id=2 state=ready result=ok seconds=3600 cid=0000000000000042 bytes=250400000000 used=743000000 saved=360000000 ticket=00000000 mounted=1 stack=3000 multi=1 clock=0 space=1 free=249657000000")
        precondition(latest?.multipleRuns == true && latest?.clockSet == false && latest?.freeBytes == 249657000000)
        let unknown = UnoHeadlessStatus("SB1 HEADLESS id=3 state=ready result=ok seconds=3600 cid=42 bytes=250400000000 used=0 saved=0 ticket=00000000 mounted=1 multi=1 space=0 free=0")
        precondition(unknown != nil && unknown?.freeBytes == nil)
        let formatting = UnoHeadlessStatus("SB1 HEADLESS id=4 state=formatting result=accepted seconds=3600 cid=42 bytes=250400000000 used=743000000 saved=360000000 ticket=0 mounted=1 multi=1 space=1 free=249657000000")
        precondition(formatting?.state == .formatting && formatting?.freeBytes != nil)
        let screens: [(String, Double, Bool, StreamingBench.Page, UnoHeadlessStatus?)] = [
            ("Headless Connected", 1000, false, .headless, latest),
            ("Headless Narrow", 760, true, .headless, latest),
            ("Headless Space Unavailable", 760, false, .headless, unknown),
            ("Headless Formatting", 760, false, .headless, formatting),
            ("Headless Disconnected", 760, true, .headless, nil),
            ("Library Import", 760, false, .library, status),
        ]
        for (name, width, dark, page, state) in screens {
            bench.setHeadlessForLayout(state)
            bench.page = page
            let frame = NSRect(x: 0, y: 0, width: width, height: 650)
            let window = NSWindow(contentRect: frame, styleMask: [.titled], backing: .buffered, defer: false)
            window.isReleasedWhenClosed = false
            window.appearance = NSAppearance(named: dark ? .darkAqua : .aqua)
            let backdrop = Color(nsColor: dark ? NSColor(srgbRed: 0.12, green: 0.12, blue: 0.12, alpha: 1)
                                                   : NSColor(srgbRed: 0.97, green: 0.97, blue: 0.97, alpha: 1))
            try await capture(StreamingWorkspace(bench: bench).frame(width: width, height: 650)
                .background(backdrop).environment(\.colorScheme, dark ? .dark : .light),
                in: window, output: output, name: name)
        }

        let card = output.appendingPathComponent("Virtual Card")
        let runs = (1...3).map { index in
            PicoCardImport.Preview(id: UUID(), url: card.appendingPathComponent("R000000\(index)/U0000000.SBR"),
                origin: .init(device: "fixture", firmware: "1.5.1", digest: "", input: .unknown),
                stream: UInt64(index), saved: index == 2 ? 1024 : 6_000_000, missing: 0, low: 0, high: 0, errors: 0,
                issue: index == 2 ? "Interrupted. Check the saved prefix on import." : nil,
                uno: .init(seconds: 60, partCount: 1), catalog: true)
        }
        let request = PicoCardRequest.sample(runs: runs, issues: [])
        let sheet = NSWindow(contentRect: NSRect(x: 0, y: 0, width: 555, height: 460), styleMask: [.titled],
                             backing: .buffered, defer: false)
        sheet.isReleasedWhenClosed = false
        sheet.appearance = NSAppearance(named: .aqua)
        try await capture(PicoCardImportSheet(request: request) { _, _, _ in }.frame(width: 555, height: 460)
            .background(Color(nsColor: NSColor(srgbRed: 0.97, green: 0.97, blue: 0.97, alpha: 1)))
            .environment(\.colorScheme, .light), in: sheet, output: output, name: "Card Import Selection")
    }

    @MainActor private static func checkExactMetalDots(output: URL) async throws {
        guard let metal = WaveformMetal.shared else {
            print("SKIP: Metal unavailable for exact waveform test")
            return
        }
        let count = 1_250_000
        let rate = 250_000.0
        let clock = ContinuousClock()
        precondition(WaveformDots.isExactWindow(5, density: 100))
        precondition(!WaveformDots.isExactWindow(5.01, density: 100))
        precondition(!WaveformDots.isExactWindow(5, density: 99))
        let bounds = StreamSelection(lower: 15, upper: 20)
        let first = UInt64(bounds.lower * rate)
        var frames: [FlagFrame] = []
        for offset in stride(from: 0, to: count, by: 1024) {
            var payload = Data()
            for i in offset..<min(count, offset + 1024) {
                let t = Double(i) / rate
                let pulse = 1200 * exp(-pow((t - 2.5) / 0.025, 2))
                let baseline = 5650 + 180 * sin(30 * t) + Double(i % 31) - 15
                StreamWire.put(UInt16((baseline + pulse).rounded()), into: &payload)
            }
            frames.append(.init(first: first + UInt64(offset), receivedAt: 0, words: payload, board: .unoR4))
        }
        let capture = FrozenFlagWaveform(segment: UUID(), stream: 8, rate: rate, timelineStart: 0,
                                         click: .now, first: first, end: first + UInt64(count), frames: frames,
                                         recordingBoard: .unoR4)
        let raster = WaveformRasterWorker()
        for index in 1...3 {
            let started = clock.now
            let plot = try capture.plot(bounds, dotPercent: 100)
            guard let dots = plot.dots, dots.isExact(in: 5), dots.values.count == count,
                  dots.values.first?.x == 0, let end = dots.values.last?.x, end > 0.999 && end < 1 else {
                throw CocoaError(.fileReadCorruptFile)
            }
            let prepared = clock.now
            let image = try await raster.image(renderer: metal, dots: dots, range: 5350...7100,
                                               width: 1600, height: 450, color: .init(0.13, 0.51, 0.95, 0.28))
            let finished = clock.now
            if index == 1 {
                let png = NSBitmapImageRep(cgImage: image).representation(using: .png, properties: [:])
                try png?.write(to: output.appendingPathComponent("Exact Metal Dots.png"))
            }
            print("Metal \(metal.device.name), frame \(index), \(count) dots: prepare \(prepared - started), draw/readback \(finished - prepared), total \(finished - started)")
        }
        var presented: UUID?
        var displayFailed = false
        func chart(_ dots: WaveformDots) -> some View {
            StreamWaveform(columns: [5350...7100], breaks: [], selection: bounds, height: 225, xAxis: true, board: .unoR4,
                           style: .points, dots: dots,
                           onDotPresentation: { id, _ in presented = id })
                .frame(width: 800)
        }
        let initial = try capture.plot(bounds, dotPercent: 100)
        guard let firstDots = initial.dots else { throw CocoaError(.fileReadCorruptFile) }
        let host = NSHostingView(rootView: chart(firstDots))
        let window = NSWindow(contentRect: NSRect(x: 0, y: 0, width: 800, height: 225), styleMask: [.titled],
                              backing: .buffered, defer: false)
        window.isReleasedWhenClosed = false
        window.contentView = host
        window.orderFrontRegardless()
        defer { window.close() }
        for index in 1...3 {
            let started = clock.now
            guard let dots = try capture.plot(bounds, dotPercent: 100).dots else {
                throw CocoaError(.fileReadCorruptFile)
            }
            host.rootView = chart(dots)
            host.layoutSubtreeIfNeeded()
            window.displayIfNeeded()
            let deadline = started + .seconds(1)
            while presented != dots.id, clock.now < deadline {
                try await Task.sleep(for: .milliseconds(5))
            }
            if presented != dots.id { displayFailed = true; break }
            print("SwiftUI frame \(index): \(clock.now - started) including preparation")
            try await clock.sleep(until: deadline)
        }
        if displayFailed {
            throw StreamFailure.storage("The full Metal raster did not reach the SwiftUI waveform within one second.")
        }
        let zoom = try capture.plot(.init(lower: 17.5, upper: 17.501), dotPercent: 100)
        precondition(zoom.dots?.values.count == 250 && zoom.dots?.isExact(in: 0.001) == true)
    }

    @MainActor private static func checkSavedUnoOverview(in project: StreamProjectStore, output: URL) async throws {
        let rate = 250_000
        let settings = StreamRunSettings(mode: .main, nominalRate: rate, duration: 1, acquisitionBoard: .unoR4)
        let run = try project.makeRun(name: "Uno waveform", description: "14 bit waveform above the Pico ADC range.", settings: settings)
        let writer = try StreamRunWriter(store: project, run: run, stream: 4, firmware: "1.6.3")
        var accounting = StreamAccounting(stream: 4, channel: 0, rate: rate, board: .unoR4)
        func send(_ frame: StreamFrame) throws {
            try accounting.accept(frame)
            try writer.append(frame)
        }
        var clock = Data()
        StreamWire.put(StreamWire.adcClock, into: &clock)
        StreamWire.put(StreamWire.adcClock / UInt32(rate), into: &clock)
        try send(.init(kind: .start, sequence: 0, stream: 4, boot: 5, index: 0, timeUS: 1_000_000,
                       count: 0, auxiliary: UInt32(rate), flags: 0, payload: clock))
        let count = 1024
        var payload = Data()
        for i in 0..<count { StreamWire.put(UInt16(5_500 + i % 100), into: &payload) }
        try send(.init(kind: .samples, sequence: 1, stream: 4, boot: 5, index: 0,
                       timeUS: 1_000_000 + UInt64(count) * 1_000_000 / UInt64(rate),
                       count: UInt32(count), auxiliary: 0, flags: 0, payload: payload))
        var ending = Data()
        StreamWire.put(UInt64(count), into: &ending)
        ending.append(Data(count: 24))
        try send(.init(kind: .end, sequence: 2, stream: 4, boot: 5, index: UInt64(count),
                       timeUS: accounting.lastDataTimeUS, count: 0, auxiliary: 0, flags: 0, payload: ending))
        let saved = try writer.finish(accounting: accounting, issue: nil)
        let reopened = try project.openRun(saved.id)
        precondition(reopened.status == .complete && reopened.segments.first?.savedSamples == UInt64(count))
        let reader = try StreamRangeReader(store: project, run: reopened).prepared()
        guard let overview = try WaveformOverview.build(reader) else { throw CocoaError(.fileReadCorruptFile) }
        let bounds = StreamSelection(lower: 0, upper: overview.duration)
        let plot = overview.plot(bounds, columns: 480)
        precondition(plot.stats.minimum == 5_500 && plot.stats.maximum == 5_599)
        let window = NSWindow(contentRect: NSRect(x: 0, y: 0, width: 570, height: 100), styleMask: [.titled],
                              backing: .buffered, defer: false)
        window.isReleasedWhenClosed = false
        try await capture(RunWaveformViewfinder(bounds: bounds, board: reopened.settings.board, plot: plot,
                                               displayed: bounds, requested: nil, move: { _ in })
            .frame(width: 570, height: 100), in: window, output: output, name: "Saved Uno 14 Bit Overview")
    }

    @MainActor private static func checkHeadlessTransport() async throws {
        var master: Int32 = -1
        var slave: Int32 = -1
        guard openpty(&master, &slave, nil, nil, nil) == 0 else { throw CocoaError(.fileReadUnknown) }
        defer { close(slave); close(master) }
        guard let port = ttyname(slave), fcntl(master, F_SETFL, O_NONBLOCK) == 0 else {
            throw CocoaError(.fileReadUnknown)
        }
        let events = Mutex([StreamRecorderEvent]())
        let recorder = StreamRecorder { event in events.withLock { $0.append(event) } }
        defer { recorder.disconnect() }

        var buffer = Data()
        func wait(_ predicate: () -> Bool) async throws {
            let deadline = ContinuousClock.now + .seconds(3)
            while !predicate() {
                guard ContinuousClock.now < deadline else {
                    throw StreamFailure.protocolError("Timed out in the Uno serial fixture.")
                }
                try await Task.sleep(for: .milliseconds(10))
            }
        }
        func read(_ delimiter: UInt8) async throws -> String {
            try await wait {
                var bytes = [UInt8](repeating: 0, count: 1024)
                let count = Darwin.read(master, &bytes, bytes.count)
                if count > 0 { buffer.append(contentsOf: bytes.prefix(count)) }
                return buffer.contains(delimiter)
            }
            guard let end = buffer.firstIndex(of: delimiter) else { throw CocoaError(.fileReadCorruptFile) }
            let text = String(decoding: buffer.prefix(upTo: end), as: UTF8.self)
            buffer.removeSubrange(...end)
            return text
        }
        func send(_ text: String) throws {
            let bytes = Data(text.utf8)
            let sent = bytes.withUnsafeBytes { Darwin.write(master, $0.baseAddress, $0.count) }
            guard sent == bytes.count else { throw CocoaError(.fileWriteUnknown) }
        }
        func command(_ expected: String) async throws -> String {
            let line = try await read(10)
            let words = line.split(separator: " ", maxSplits: 3)
            guard words.count == 4, words[0] == "SB1", words[1] == "HEADLESS", words[3] == expected else {
                throw StreamFailure.protocolError("Unexpected fixture command for \(expected).")
            }
            return String(words[2])
        }
        func response(_ id: String, seconds: Int = 3600, card: String = "42",
                      ticket: String = "0", state: String = "ready", result: String = "ok") -> String {
            "SB1 HEADLESS id=\(id) state=\(state) result=\(result) seconds=\(seconds) cid=\(card) bytes=1000 used=500 saved=0 ticket=\(ticket) mounted=1 multi=1 space=1 free=500\n"
        }
        func sawStatus(_ id: String, seconds: Int = 3600) -> Bool {
            events.withLock { $0.contains {
                if case .headlessStatus(let status) = $0 {
                    return status.request == UInt32(id, radix: 16) && status.seconds == seconds
                }
                return false
            } }
        }
        recorder.connect(to: String(cString: port), board: .unoR4)
        _ = try await read(63)
        try send("SB1 HELLO version=1 target=uno_r4_minima fixture=0 firmware=1.6.5 stream=1 boot_id=1 adc=raw14 pack14=1 headless=1 rates=100000 diag_channels=0,1\nSB1 STATUS pending=-\n")
        let initial = try await command("STATUS")
        try send(response(initial))
        try await wait { sawStatus(initial) }

        recorder.refreshHeadless()
        let poll = try await command("STATUS")
        recorder.setHeadlessDuration(120)
        let update = try await command("DURATION 120")
        try send(response(poll) + response(update, seconds: 120))
        try await wait { sawStatus(update, seconds: 120) }
        precondition(!sawStatus(poll))

        recorder.formatHeadlessCard(0x42)
        let mismatch = try await command("ARM 42")
        try send(response(mismatch, card: "73", ticket: "b3"))
        try await wait { events.withLock { $0.contains {
            if case .headlessError(let message) = $0 { return message.contains("did not confirm the selected card") }
            return false
        } } }
        recorder.formatHeadlessCard(0x73)
        let confirmed = try await command("ARM 73")
        try send(response(confirmed, card: "73", ticket: "8a"))
        let format = try await command("FORMAT 8a")
        try send(response(format, card: "73", state: "formatting", result: "accepted"))
        try await wait { sawStatus(format) }
        print("PASS: background status requests do not drop edits; late replies are ignored and format requires the same card.")
    }

    @MainActor private static func capture<V: View>(_ view: V, in window: NSWindow, output: URL, name: String) async throws {
        let host = NSHostingView(rootView: view)
        window.contentView = host
        host.layoutSubtreeIfNeeded()
        try await Task.sleep(for: .milliseconds(250))
        guard let image = host.bitmapImageRepForCachingDisplay(in: host.bounds) else { throw CocoaError(.fileWriteUnknown) }
        host.cacheDisplay(in: host.bounds, to: image)
        guard let png = image.representation(using: .png, properties: [:]) else { throw CocoaError(.fileWriteUnknown) }
        try png.write(to: output.appendingPathComponent(name + ".png"))
        print("Hosted \(name) at \(Int(host.bounds.width)) points")
        window.close()
    }
}
