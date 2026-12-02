import CryptoKit
import Foundation

@main enum UnoCardChecks {
    static func main() throws {
        let output = URL(fileURLWithPath: CommandLine.arguments[1])
        guard let nativeFixture = ProcessInfo.processInfo.environment["UNO_CARD_FIXTURE"] else {
            throw StreamFailure.storage("Run the native Uno card checks first and set UNO_CARD_FIXTURE to the generated SBR file.")
        }
        let file = URL(fileURLWithPath: nativeFixture)
        let card = file.deletingLastPathComponent().deletingLastPathComponent().deletingLastPathComponent()
        let candidates = try PicoCardImport.candidates([card])
        try CurveChecks.require(candidates.count == 2 && candidates.first == file, "Card root discovers both run folders")
        let listing = try PicoCardImport.catalogPreview(file)
        try CurveChecks.require(listing.catalog && listing.saved == 4096 && listing.origin.recordedStart != nil,
                                "Read a save receipt and UTC anchor without scanning the run")
        let preview = try PicoCardImport.preview(file)
        try CurveChecks.require(preview.complete && preview.saved == 4096 && preview.uno?.seconds == 60,
                                "Native firmware framing and early stop")
        try CurveChecks.require(preview.low == 4088 && preview.high == 4 && preview.errors == 4, "Uno ADC quality bits")
        let project = try StreamProjectStore.create(named: "Uno Card Checks", in: output)
        let id = try PicoCardImport.publish(listing, in: project, wiring: .openUnoInput, approximateStart: nil)
        let run = try project.openRun(id)
        try CurveChecks.require(run.status == .complete && run.settings.unoCardRecording == true &&
                                run.settings.board == .unoR4 && run.cardOrigin?.input == .openUnoInput &&
                                run.rate_exposure_valid == 0, "Verified Project manifest and Uno provenance")
        try CurveChecks.require(try PicoCardImport.publish(preview, in: project, wiring: .unknown, approximateStart: nil) == id,
                                "Repeat import deduplicates by identity and hash")
        let reader = try StreamRangeReader(store: project, run: run).prepared()
        let versionFile = file.deletingLastPathComponent().appendingPathComponent("FWVER.TXT")
        let deviceFirmware = try String(contentsOf: versionFile, encoding: .utf8)
        try CurveChecks.require(!deviceFirmware.isEmpty && run.cardOrigin?.recordedStart != nil &&
                                run.cardOrigin?.firmware == deviceFirmware, "Record the device time and firmware")
        let annotations = try RunAnnotations.read(reader)
        try CurveChecks.require(annotations?.flags.count == 1 && (annotations?.flags[0].sample ?? 99999) < 4096,
                                "Restore the sampled Uno flag")
        let journal = try StreamFiles.read(project.runDirectory(id).appendingPathComponent("uno-journal.csv"), limit: 16_384)
        try CurveChecks.require(String(decoding: journal, as: UTF8.self).contains("Heartbeat"), "Retain the heartbeat in the journal")
        let second = try PicoCardImport.catalogPreview(candidates[1])
        _ = try PicoCardImport.publish(second, in: project, wiring: .unknown, approximateStart: nil)
        let duration = try reader.duration()
        try CurveChecks.require(duration == 0.04096, "Imported playback duration")
        var expected = Data(count: 2048)
        expected[2] = 0xff
        expected[3] = 0x3f
        expected[5] = 0x80
        let raw = expected + expected + expected + expected
        var imported = Data()
        try reader.visit(.init(lower: 0, upper: duration)) { imported.append($0.words) }
        try CurveChecks.require(imported == raw, "Imported raw words match the firmware payload")
        let archive = try StreamExporter.export(reader, name: "Uno card test", selection: .init(lower: 0, upper: duration),
                                               format: .zip, includeAnalyses: false)
        try CurveChecks.require(archive.pathExtension == "zip", "Export imported Uno data through the normal workflow")

        let tornFolder = try StreamFiles.directory("Corrupt", in: output, create: true)
        var torn = try Data(contentsOf: file)
        torn[64 + 72 + 2112 + 64] ^= 0x01
        let tornURL = tornFolder.appendingPathComponent(UnoCardImport.firstPart)
        try torn.write(to: tornURL)
        let recovered = try PicoCardImport.preview(tornURL)
        try CurveChecks.require(!recovered.complete && recovered.saved == 1024, "Corrupt payload preserves only the verified prefix")
        do {
            _ = try PicoCardImport.publish(recovered, in: project, wiring: .unknown, approximateStart: nil)
            throw CocoaError(.fileWriteUnknown)
        } catch is StreamFailure {}
        let recoveryProject = try StreamProjectStore.create(named: "Uno Recovery Checks", in: output)
        let recoveredID = try PicoCardImport.publish(recovered, in: recoveryProject, wiring: .unknown, approximateStart: nil)
        let interrupted = try recoveryProject.openRun(recoveredID)
        try CurveChecks.require(interrupted.status == .interrupted && interrupted.hasUnknownCoverage, "Interrupted Project coverage")

        let batchProject = try StreamProjectStore.create(named: "Uno Batch Checks", in: output)
        var stale = listing
        stale.saved += 1
        let batch = try PicoCardImport.publishBatch([stale, second], in: batchProject, wiring: .unknown,
                                                    approximateStart: nil) { _ in }
        try CurveChecks.require(batch.count == 1 && batch.lastID == second.id && batch.issues.count == 1,
                                "A bad catalog entry does not prevent later valid imports")
        try checkJournalFallback(file: file, output: output)
        try boundary(in: project)
        try multipart(in: project, output: output)
        print("Verified firmware to app import, byte parity, early stop, deduplication, corruption recovery, ZIP export and 24-hour multipart coverage.")
    }

    static func checkJournalFallback(file: URL, output: URL) throws {
        let parent = file.deletingLastPathComponent()
        let events = try Data(contentsOf: parent.appendingPathComponent("EVENTS.BIN"))
        guard let flag = stride(from: 0, to: events.count, by: 32).first(where: {
            StreamWire.read(UInt32.self, events, at: $0 + 4) == 5
        }) else { throw StreamFailure.storage("The native fixture is missing a flag.") }

        for oversized in [false, true] {
            let folder = try StreamFiles.directory(oversized ? "Oversized Journal" : "Torn Journal", in: output, create: true)
            let runFolder = folder.appendingPathComponent(parent.lastPathComponent)
            try FileManager.default.copyItem(at: parent, to: runFolder)
            let eventURL = runFolder.appendingPathComponent("EVENTS.BIN")
            if oversized {
                let handle = try FileHandle(forWritingTo: eventURL)
                try handle.truncate(atOffset: 16 * 1024 * 1024 + 1)
                try handle.close()
            } else {
                try events.prefix(flag + 33).write(to: eventURL)
                try FileManager.default.removeItem(at: runFolder.appendingPathComponent("FWVER.TXT"))
            }
            let listing = try PicoCardImport.catalogPreview(runFolder.appendingPathComponent(UnoCardImport.firstPart))
            let store = try StreamProjectStore.create(named: "Import Checks", in: folder)
            let runID = try PicoCardImport.publish(listing, in: store, wiring: .unknown, approximateStart: nil)
            let run = try store.openRun(runID)
            let csv = try StreamFiles.read(store.runDirectory(runID).appendingPathComponent("uno-journal.csv"), limit: 16_384)
            let warning = oversized ? "Journal unavailable" : "invalid or incomplete record"
            try CurveChecks.require(run.status == .complete && listing.saved == 4096 &&
                                    String(decoding: csv, as: UTF8.self).contains(warning),
                                    "Verified raw samples survive damaged optional journals")
            if !oversized {
                let reader = try StreamRangeReader(store: store, run: run).prepared()
                let annotations = try RunAnnotations.read(reader)
                try CurveChecks.require(annotations?.flags.count == 1 && run.cardOrigin?.firmware == "1.5",
                                        "Retain verified early events and support older cards")
            }
        }
    }

    static func multipart(in project: StreamProjectStore, output: URL) throws {
        let folder = try StreamFiles.directory("Long Uno Card", in: output, create: true)
        let stream: UInt64 = 0xbc11, boot: UInt64 = 0xcaf0
        func envelope(_ ordinal: UInt32) -> Data {
            var data = Data("SBUNOSD1".utf8)
            for value in [stream, boot, 44] { StreamWire.put(value, into: &data) }
            for value in [UInt32(86_400), ordinal, 100_000, 48_000_000, 480, 500_000, 14] {
                StreamWire.put(value, into: &data)
            }
            StreamWire.put(StreamWire.crc(data), into: &data)
            return data
        }
        func packet(_ kind: StreamFrameKind, sequence: UInt32, index: UInt64, count: UInt32 = 0,
                    auxiliary: UInt32 = 0, flags: UInt32 = 0, payload: Data) -> Data {
            StreamWire.encode(.init(kind: kind, sequence: sequence, stream: stream, boot: boot, index: index,
                timeUS: (index + UInt64(count)) * 10 + 1, count: count, auxiliary: auxiliary, flags: flags, payload: payload))
        }
        let first = folder.appendingPathComponent(UnoCardImport.firstPart)
        try envelope(0).write(to: first)
        let file = try FileHandle(forWritingTo: first)
        try file.seekToEnd()
        var header = Data()
        StreamWire.put(UInt32(48_000_000), into: &header)
        StreamWire.put(UInt32(480), into: &header)
        try file.write(contentsOf: packet(.start, sequence: 0, index: 0, auxiliary: 100_000, payload: header))
        let raw = Data([123, 0])
        var batch = Data()
        let records = UInt32(UnoCardImport.framesPerPart)
        for i in 0..<records {
            batch.append(packet(.samples, sequence: i + 1, index: UInt64(i), count: 1, payload: raw))
            if batch.count >= 64_000 {
                try file.write(contentsOf: batch)
                batch.removeAll(keepingCapacity: true)
            }
        }
        try file.write(contentsOf: batch)
        try file.close()
        let empty = try PicoCardImport.preview(first)
        try CurveChecks.require(!empty.complete && empty.saved == UInt64(records), "Missing part leaves a verifiable prefix")

        let last = StreamWire.maxCardSampleBoundary - 2
        var second = envelope(1)
        second.append(packet(.samples, sequence: records + 1, index: last, count: 2, payload: raw + raw))
        var stats = Data()
        StreamWire.put(UInt64(records) + 2, into: &stats)
        stats.append(Data(count: 24))
        second.append(packet(.end, sequence: records + 2, index: last + 2, auxiliary: 1, flags: 1, payload: stats))
        try second.write(to: folder.appendingPathComponent("U0000001.SBR"))
        let report = try PicoCardImport.preview(first)
        try CurveChecks.require(report.uno?.partCount == 2 && report.uno?.seconds == 86_400 &&
                                report.saved == UInt64(records) + 2 && report.missing == last - UInt64(records),
                                "Multipart 24-hour scan explicitly accounts for its synthetic gaps")
        let id = try PicoCardImport.publish(report, in: project, wiring: .unknown, approximateStart: nil)
        let run = try project.openRun(id)
        try CurveChecks.require(run.status == .interrupted && run.segments[0].accountedSamples == last + 2,
                                "Both parts publish as one 64-bit Project run")
        let reader = try StreamRangeReader(store: project, run: run).prepared()
        let tail = StreamSelection(lower: Double(last - 10) / 100_000, upper: 86_400)
        var observed = Data()
        try reader.visit(tail) { observed.append($0.words) }
        try CurveChecks.require(observed == raw + raw, "Read raw words above the UInt32 boundary after import")
        _ = try StreamExporter.export(reader, name: "Uno 24-hour tail", selection: tail, format: .zip, includeAnalyses: false)
        try CurveChecks.require(try PicoCardImport.publish(report, in: project, wiring: .unknown, approximateStart: nil) == id,
                                "Multipart repeat import deduplicates")
    }

    static func boundary(in project: StreamProjectStore) throws {
        let maximum = StreamWire.maxCardSampleBoundary
        let start = UInt64(UInt32.max) + 4097
        let sampleFrame = StreamFrame(kind: .samples, sequence: 1, stream: 41, boot: 42, index: start,
            timeUS: (start + 1024) * 10 + 1, count: 1024, auxiliary: 0, flags: 0, payload: Data(count: 2048))
        let bytes = StreamWire.encode(sampleFrame)
        var ordinary = StreamParser(board: .unoR4)
        do {
            _ = try ordinary.append(bytes)
            throw CocoaError(.fileReadUnknown)
        } catch is StreamFailure {}
        var card = StreamParser(board: .unoR4, sampleBoundary: maximum)
        try CurveChecks.require(try card.append(bytes).first?.index == start, "Card parser keeps the full sample position")
        let settings = StreamRunSettings(mode: .main, nominalRate: 100_000, duration: 86_400,
                                         acquisitionBoard: .unoR4, unoCardRecording: true)
        let run = try project.makeRun(name: "24-hour boundaries", description: "Sparse timing fixture", settings: settings)
        let writer = try StreamRunWriter(store: project, run: run, stream: 41, firmware: "1.4")
        var configuration = Data()
        StreamWire.put(UInt32(48_000_000), into: &configuration)
        StreamWire.put(UInt32(480), into: &configuration)
        let startFrame = StreamFrame(kind: .start, sequence: 0, stream: 41, boot: 42, index: 0, timeUS: 1,
                                    count: 0, auxiliary: 100_000, flags: 0, payload: configuration)
        var stats = Data()
        StreamWire.put(UInt64(1024), into: &stats)
        stats.append(Data(count: 24))
        let endFrame = StreamFrame(kind: .end, sequence: 2, stream: 41, boot: 42, index: maximum, timeUS: maximum * 10 + 1,
                                  count: 0, auxiliary: 0, flags: 0, payload: stats)
        var accounting = StreamAccounting(stream: 41, channel: 0, rate: 100_000, board: .unoR4, sampleBoundary: maximum)
        for frame in [startFrame, sampleFrame, endFrame] { try accounting.accept(frame); try writer.append(frame) }
        _ = try writer.finish(accounting: accounting, issue: "Sparse timing fixture")
        let opened = try project.openRun(run.id)
        try CurveChecks.require(opened.segments.first?.accountedSamples == maximum &&
                                opened.segments.first?.knownLoss == maximum - 1024,
                                "Project persists positions above UInt32 and reconciles known coverage")
        let prepared = try StreamRangeReader(store: project, run: opened).prepared()
        let selection = StreamSelection(lower: Double(start) / 100_000, upper: Double(start + 1024) / 100_000)
        var read = 0
        try prepared.visit(selection) { read += $0.words.count }
        try CurveChecks.require(read > 0, "Playback can read data past the former position limit")
        let builtOverview = try WaveformOverview.build(prepared, resume: true)
        let reopenedOverview = try WaveformOverview.read(prepared)
        try CurveChecks.require(builtOverview?.minutes.count == 1440 && reopenedOverview?.minutes.count == 1440 &&
                                reopenedOverview?.minutes.reduce(UInt64(0), { $0 + $1.samples }) == 1024,
                                "A sparse 24-hour waveform overview reopens with the original coverage")
        let valid = UnoHeadlessStatus("SB1 HEADLESS id=00000001 state=ready result=ok seconds=3600 cid=000000000000002a bytes=8000 used=1000 saved=0 ticket=00000000 mounted=1 stack=3000")
        try CurveChecks.require(valid?.cardID == 42 && valid?.state == .ready, "Headless status parsing")
        var live = StreamParser(board: .unoR4)
        let statusPrefix = Data("SB1 HEADLESS id=00000001 state=".utf8)
        let statusTail = Data("ready result=ok\n".utf8)
        try CurveChecks.require(try live.append(statusPrefix).isEmpty, "Wait for the rest of a Headless reply")
        let frames = try live.append(statusTail + StreamWire.encode(startFrame))
        try CurveChecks.require(frames.count == 1 && frames.first?.kind == .start, "Start USB with a Headless reply in flight")
    }
}
