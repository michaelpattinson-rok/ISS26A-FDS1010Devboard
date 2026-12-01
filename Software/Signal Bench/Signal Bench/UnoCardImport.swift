import CryptoKit
import Darwin
import Foundation

nonisolated enum UnoCardImport {
    static let journalName = "uno-journal.csv"
    static let firstPart = "U0000000.SBR"
    static let envelopeBytes = 64
    static let framesPerPart = 500_000
    static let samplesPerFrame = 1024
    static let partLimit = 1 << 30
    static let rate = 100_000

    struct Source: Equatable, Sendable {
        let seconds: UInt32
        let partCount: Int
    }

    private struct Envelope: Equatable {
        let stream: UInt64
        let boot: UInt64
        let device: UInt64
        let seconds: UInt32
        let ordinal: Int
        var target: UInt64 { UInt64(seconds) * UInt64(rate) }

        init(_ bytes: Data) throws {
            func read<T: FixedWidthInteger>(_ type: T.Type, _ offset: Int) -> T {
                StreamWire.read(type, bytes, at: offset)
            }
            guard bytes.count == envelopeBytes, bytes.prefix(8).elementsEqual("SBUNOSD1".utf8),
                  read(UInt32.self, 40) == rate, read(UInt32.self, 44) == 48_000_000,
                  read(UInt32.self, 48) == 480, read(UInt32.self, 52) == framesPerPart,
                  read(UInt32.self, 56) == 14, read(UInt32.self, 60) == StreamWire.crc(Data(bytes.prefix(60))) else {
                throw StreamFailure.storage("The Uno recording header is invalid.")
            }
            stream = read(UInt64.self, 8)
            boot = read(UInt64.self, 16)
            device = read(UInt64.self, 24)
            seconds = read(UInt32.self, 32)
            ordinal = Int(read(UInt32.self, 36))
            guard stream != 0, boot != 0, (60...86_400).contains(seconds), ordinal < 17 else {
                throw StreamFailure.storage("The Uno recording identity or duration is invalid.")
            }
        }

        func matches(_ first: Self, ordinal index: Int) -> Bool {
            ordinal == index && stream == first.stream && boot == first.boot && device == first.device && seconds == first.seconds
        }
    }

    private final class Part {
        let input: FileHandle
        private var buffer = Data()
        private var offset = 0

        init(_ url: URL) throws {
            let fd = Darwin.open(url.path, O_RDONLY | O_NOFOLLOW | O_NONBLOCK | O_CLOEXEC)
            guard fd >= 0 else { throw StreamFiles.posix() }
            input = FileHandle(fileDescriptor: fd, closeOnDealloc: true)
            var info = stat()
            guard fstat(fd, &info) == 0, info.st_mode & mode_t(S_IFMT) == mode_t(S_IFREG),
                  (Int64(envelopeBytes)...Int64(partLimit)).contains(info.st_size) else {
                throw StreamFailure.storage("The Uno recording part is not a regular file of the expected size.")
            }
        }

        func exact(_ count: Int) throws -> Data {
            while buffer.count - offset < count {
                guard let next = try input.read(upToCount: 65_536), !next.isEmpty else { break }
                buffer = buffer.subdata(in: offset..<buffer.count)
                buffer.append(next)
                offset = 0
            }
            let end = min(buffer.count, offset + count)
            let result = buffer.subdata(in: offset..<end)
            offset = end
            return result
        }
    }

    static func isRunFolder(_ url: URL) -> Bool {
        let name = url.lastPathComponent
        return name.count == 8 && name.first == "R" && name.dropFirst().allSatisfy { $0.isASCII && $0.isNumber }
    }

    private struct Metadata {
        var tick: UInt64
        var utcUS: UInt64
        func date(at sampleStart: UInt64? = nil) -> Date? {
            guard utcUS != 0 else { return nil }
            let current = sampleStart ?? tick
            guard current >= tick, current - tick <= 60_000_000 else { return nil }
            return Date(timeIntervalSince1970: Double(utcUS + (current - tick)) / 1_000_000)
        }
    }

    private static func metadata(in directory: URL, stream: UInt64) -> Metadata? {
        let file = directory.appendingPathComponent("RUNMETA.BIN")
        guard let data = try? StreamFiles.read(file, limit: 40), data.count == 40,
              data.prefix(8).elementsEqual("SBUMETA1".utf8),
              StreamWire.read(UInt64.self, data, at: 8) == stream,
              StreamWire.read(UInt32.self, data, at: 36) == StreamWire.crc(Data(data.prefix(36))) else { return nil }
        let utc = StreamWire.read(UInt64.self, data, at: 24)
        let source = StreamWire.read(UInt32.self, data, at: 32)
        guard (source == 0 && utc == 0) || ((source == 1 || source == 2) && (946_684_800_000_000...4_102_444_799_999_999).contains(utc))
        else { return nil }
        return .init(tick: StreamWire.read(UInt64.self, data, at: 16), utcUS: utc)
    }

    private static func firmware(in folder: URL) -> String {
        let source = folder.appendingPathComponent("FWVER.TXT")
        guard let bytes = try? StreamFiles.read(source, limit: 16), let version = String(data: bytes, encoding: .ascii) else {
            return "1.5"
        }
        let parts = version.split(separator: ".", omittingEmptySubsequences: false)
        guard parts.count == 3, parts.allSatisfy({ !$0.isEmpty && $0.utf8.allSatisfy { (48...57).contains($0) } }) else {
            return "1.5"
        }
        return version
    }

    private static func identity(_ bytes: Data) -> UUID {
        let b = Array(bytes[8..<24])
        return UUID(uuid: (b[0],b[1],b[2],b[3],b[4],b[5],b[6],b[7],b[8],b[9],b[10],b[11],b[12],b[13],b[14],b[15]))
    }

    static func catalog(_ url: URL) throws -> PicoCardImport.Preview {
        let folder = url.deletingLastPathComponent()
        try StreamFiles.directory(folder)
        let bytes = try Part(url).exact(envelopeBytes)
        let header = try Envelope(bytes)
        guard header.ordinal == 0 else { throw StreamFailure.storage("The first Uno recording part is missing.") }
        let origin = PicoCardImport.Origin(device: String(format: "%016llx", header.device), firmware: firmware(in: folder),
                                           digest: "", input: .unknown, recordedStart: metadata(in: folder, stream: header.stream)?.date())
        var entry = PicoCardImport.Preview(id: identity(bytes), url: url, origin: origin, stream: header.stream,
                                           saved: 0, missing: 0, low: 0, high: 0, errors: 0,
                                           issue: "No save receipt. Select to check the recorded prefix.",
                                           uno: .init(seconds: header.seconds, partCount: 0), catalog: true)
        if let result = try? StreamFiles.read(folder.appendingPathComponent("RESULT.BIN"), limit: 16), result.count == 16,
           StreamWire.read(UInt32.self, result, at: 12) == StreamWire.crc(Data(result.prefix(12))) {
            let saved = StreamWire.read(UInt64.self, result, at: 0)
            let status = StreamWire.read(UInt32.self, result, at: 8)
            if saved > 0 && saved <= header.target && status <= 1 {
                entry.saved = saved
                entry.issue = status == 0 ? nil : "Interrupted. Check the saved prefix on import."
            }
        }
        return entry
    }

    static let journalHeader = "Seconds from sample start,UTC,Event,Sample,Value"

    private enum JournalEvent: UInt32 {
        case prepare = 1, start, heartbeat, page, flag, stop, finish, storage, menu, omitted

        var title: String {
            switch self {
            case .prepare: "Prepare"
            case .start: "Start"
            case .heartbeat: "Heartbeat"
            case .page: "Live page"
            case .flag: "Flag"
            case .stop: "Stop requested"
            case .finish: "Finish"
            case .storage: "Storage warning"
            case .menu: "Menu action"
            case .omitted: "Events omitted"
            }
        }
    }

    static func importJournal(_ entry: PicoCardImport.Preview, store: StreamProjectStore,
                              run: StreamRun, startTick: UInt64?) throws {
        let folder = entry.url.deletingLastPathComponent()
        let source = folder.appendingPathComponent("EVENTS.BIN")
        guard isRunFolder(folder), let segment = run.segments.first else { return }
        let target = try store.runDirectory(run.id).appendingPathComponent(journalName)
        let input: Data
        do {
            guard try StreamFiles.isPresent(source) else { return }
            input = try StreamFiles.read(source, limit: 16 * 1024 * 1024)
        } catch {
            try Task.checkCancellation()
            let warning = journalHeader + "\n,,Journal unavailable. The raw recording was verified,,\n"
            try StreamFiles.publish(Data(warning.utf8), at: target)
            return
        }
        let clock = metadata(in: folder, stream: entry.stream)
        let conditions = ["Checking", "Good", "Clipping", "Coverage warning", "60 Hz pickup"]
        var rows = [journalHeader]
        var flags: [RunEventFlag] = []
        var corrupt = input.count % 512 != 0
        let streamKey = UInt32(truncatingIfNeeded: entry.stream ^ (entry.stream >> 32))
        sectorLoop: for sector in stride(from: 0, to: input.count, by: 512) {
            try Task.checkCancellation()
            // A partial last sector can still begin with complete CRC-checked records.
            let limit = sector + min(512, input.count - sector) / 32 * 32
            for index in stride(from: sector, to: limit, by: 32) {
                let record = input.subdata(in: index..<(index + 32))
                if record.allSatisfy({ $0 == 0 }) {
                    if index == sector { break sectorLoop }
                    break
                }
                guard StreamWire.read(UInt32.self, record, at: 0) == streamKey,
                      StreamWire.read(UInt32.self, record, at: 28) == StreamWire.crc(Data(record.prefix(28))),
                      let type = JournalEvent(rawValue: StreamWire.read(UInt32.self, record, at: 4)) else {
                    corrupt = true
                    break sectorLoop
                }
                let tick = StreamWire.read(UInt64.self, record, at: 8)
                let sample = StreamWire.read(UInt64.self, record, at: 16)
                let value = StreamWire.read(UInt32.self, record, at: 24)
                let elapsed = startTick.flatMap { start in tick == 0 ? nil : String(format: "%.6f", (Double(tick) - Double(start)) / 1_000_000) } ?? ""
                let date: String
                if let clock, clock.utcUS != 0, tick != 0, abs(Double(tick) - Double(clock.tick)) < 100_000_000_000 {
                    date = Date(timeIntervalSince1970: (Double(clock.utcUS) + Double(tick) - Double(clock.tick)) / 1_000_000)
                        .ISO8601Format(.iso8601(timeZone: .gmt, includingFractionalSeconds: true))
                } else { date = "" }
                let detail = type == .heartbeat && value < conditions.count ? conditions[Int(value)] : String(value)
                rows.append("\(elapsed),\(date),\(type.title),\(sample == UInt64.max ? "" : String(sample)),\(detail)")
                if type == .flag && sample < entry.saved && flags.count < 10_000 {
                    flags.append(.init(segment: segment.id, sample: sample, description: "Uno flag"))
                }
            }
        }
        if corrupt { rows.append(",,Journal stopped at an invalid or incomplete record,,") }
        try StreamFiles.publish(Data((rows.joined(separator: "\n") + "\n").utf8), at: target)
        if !flags.isEmpty {
            let reader = StreamRangeReader(store: store, run: run)
            var annotations = RunAnnotationRevision()
            annotations.flags = flags
            _ = try RunAnnotations.save(annotations, reader: reader, replacing: nil)
        }
    }

    static func scan(_ url: URL, receive: (StreamFrame) throws -> Void) throws -> (PicoCardImport.Preview, StreamAccounting) {
        let folder = url.deletingLastPathComponent()
        try StreamFiles.directory(folder)
        let first = try Part(url)
        let firstBytes = try first.exact(envelopeBytes)
        let header = try Envelope(firstBytes)
        guard header.ordinal == 0 else { throw StreamFailure.storage("The first Uno recording part is missing.") }
        let id = identity(firstBytes)
        let nested = isRunFolder(folder)
        let clock = nested ? metadata(in: folder, stream: header.stream) : nil
        let origin = PicoCardImport.Origin(device: String(format: "%016llx", header.device),
                                           firmware: nested ? firmware(in: folder) : "1.4", digest: "", input: .unknown)
        var report = PicoCardImport.Preview(id: id, url: url, origin: origin, stream: header.stream,
                                            saved: 0, missing: 0, low: 0, high: 0, errors: 0)
        var digest = SHA256()
        var parser = StreamParser(board: .unoR4, sampleBoundary: header.target)
        var accounting = StreamAccounting(stream: header.stream, channel: 0, rate: rate, board: .unoR4,
                                          sampleBoundary: header.target)
        var parts = 0
        let perPart = UInt64(framesPerPart * samplesPerFrame)
        let expectedParts = Int((header.target + perPart - 1) / perPart)
        for ordinal in 0..<expectedParts {
            try Task.checkCancellation()
            let part: Part
            let envelope: Data
            if ordinal == 0 {
                part = first
                envelope = firstBytes
            } else {
                let path = folder.appendingPathComponent(String(format: "U%07d.SBR", ordinal))
                do {
                    part = try Part(path)
                    envelope = try part.exact(envelopeBytes)
                    guard try Envelope(envelope).matches(header, ordinal: ordinal) else {
                        throw StreamFailure.storage("Recording parts do not share an identity.")
                    }
                } catch {
                    report.issue = "A recording part is missing or damaged. The verified prefix is available."
                    break
                }
            }
            parts += 1
            digest.update(data: envelope)
            var frames = 0
            while accounting.end == nil {
                try Task.checkCancellation()
                let raw = try part.exact(StreamWire.headerSize)
                if frames == framesPerPart && raw.isEmpty { break }
                guard raw.count == StreamWire.headerSize, raw.prefix(4).elementsEqual("SBS1".utf8) else {
                    report.issue = "No verified ending. The verified prefix is available."
                    break
                }
                let length = Int(StreamWire.read(UInt32.self, raw, at: 8))
                guard length <= samplesPerFrame * 2 else {
                    report.issue = "The recording contains an invalid frame length."
                    break
                }
                let payload = try part.exact(length)
                guard payload.count == length else {
                    report.issue = "The last frame is incomplete."
                    break
                }
                let frame: StreamFrame
                do {
                    guard let next = try parser.append(raw + payload).first,
                          next.boot == header.boot, next.flags == 0 || next.kind == .end,
                          next.index <= header.target, UInt64(next.count) <= header.target - next.index,
                          next.kind == .samples || next.kind == .end || next.kind == .start && ordinal == 0,
                          next.kind != .samples || frames < framesPerPart else {
                        throw StreamFailure.storage("The Uno card frame is out of sequence.")
                    }
                    try accounting.accept(next)
                    frame = next
                } catch {
                    report.issue = "A frame failed validation. The verified prefix is available."
                    break
                }
                try receive(frame)
                digest.update(data: raw)
                digest.update(data: payload)
                if frame.kind == .samples {
                    frames += 1
                    payload.withUnsafeBytes { bytes in
                        for offset in stride(from: 0, to: bytes.count, by: 2) {
                            let word = UInt16(littleEndian: bytes.loadUnaligned(fromByteOffset: offset, as: UInt16.self))
                            if word & 0x8000 != 0 { report.errors += 1 }
                            else if word == 0 { report.low += 1 }
                            else if word == 0x3fff { report.high += 1 }
                        }
                    }
                }
            }
            if let end = accounting.end {
                if end.auxiliary != 0 || end.flags != 0 || accounting.knownLoss > 0 {
                    report.issue = "The Uno reported an interrupted recording."
                } else if try !part.exact(1).isEmpty {
                    report.issue = "Unexpected bytes follow the final recording frame."
                }
                break
            }
            if report.issue != nil { break }
        }
        report.saved = accounting.received
        report.missing = accounting.knownLoss
        guard report.saved > 0 else { throw StreamFailure.storage("This recording contains no verified readings.") }
        if accounting.end == nil && report.issue == nil {
            report.issue = "No verified ending. The verified prefix is available."
        }
        report.origin.recordedStart = clock?.date(at: accounting.startTimeUS)
        report.origin.digest = digest.finalize().map { String(format: "%02x", $0) }.joined()
        report.uno = .init(seconds: header.seconds, partCount: parts)
        return (report, accounting)
    }
}
