import Foundation

@main
enum CleaningChecks {
    private static func require(_ condition: @autoclosure () throws -> Bool, _ message: String) throws {
        try CurveChecks.require(condition(), message)
    }

    static func main() throws {
        let output = URL(fileURLWithPath: CommandLine.arguments[1])
        let store = try StreamProjectStore.create(named: "Cleaning validation", in: output)
        let pico = try CurveChecks.make(store, count: 60_000, rate: 100_000, gapped: true, name: "Pico original")
        let uno = try CurveChecks.make(store, count: 60_000, rate: 100_000, name: "Uno original", board: .unoR4)
        let averaged = try CurveChecks.make(store, count: 6_000, rate: 100_000, factor: .eight, name: "Pico average")
        let policy = CleaningPolicy(drift: false, mains: false, maximumLoss: 0.02)

        func time(_ index: Int) -> Double { Double(index) / 100_000 }
        let partial = try ProjectJob.Input.pin(pico, selection: .init(lower: time(2040), upper: time(4100)))
        try require(partial.recordedReadings == 12, "A selected range across a gap counts only actual frames")
        let gap = StreamSelection(lower: time(2048), upper: time(4096))
        try reject("A range entirely inside a gap cannot be pinned") { _ = try ProjectJob.Input.pin(pico, selection: gap) }
        let legacy = ProjectJob.Input(run: partial.run, selection: partial.selection, source: partial.source,
            profile: partial.profile, annotations: partial.annotations, recordedReadings: 2060, ranges: partial.ranges)
        try legacy.verify(pico)
        var bad = partial
        bad.ranges = []
        try reject("A versioned proof rejects changed coverage") { try bad.verify(pico) }
        print("PASS exact gapped input coverage, all-missing selection rejection, and older pinned job compatibility")


        let hashes = try StudioRangeChecks.rawHashes(pico)
        let rawManifest = try StreamFiles.read(store.runDirectory(pico.run.id).appendingPathComponent("run.json"), limit: 1_048_576)
        let job = try ProjectCleaning.preview(store, run: pico.run.id, policy: policy, simulate: true)
        try require(job.valid && job.cleaning?.quality.gaps.contains(where: { $0.end != nil }) == true &&
                    job.cleaning?.quality.excluded == 2 && job.cleaning?.simulation?.injected == 3 &&
                    (job.cleaning?.simulation?.missing ?? 0) > 0, "Interrupted raw preview preserves coverage and runs synthetic checks")
        print("Preview coverage: \(job.cleaning!.quality.samples) saved, \(job.cleaning!.quality.excluded) excluded, \(job.cleaning!.quality.gaps.count) gap entries")
        let strict = try ProjectCleaning.preview(store, run: pico.run.id,
            policy: .init(drift: false, mains: false, maximumLoss: 0))
        try require(!strict.valid, "A zero loss policy holds a run with ADC faults")
        let other = try ProjectCleaning.preview(store, run: uno.run.id, policy: policy)
        var unclosed = averaged.run
        unclosed.status = .recording
        try store.save(unclosed)
        let grouped = try ProjectCleaning.preview(store, run: averaged.run.id, policy: policy)
        try require(grouped.cleaning?.quality.gaps.contains(where: { $0.end == nil }) == true,
                    "An unclosed run keeps its verified prefix and unknown end")
        try require(other.valid && grouped.valid, "Board and averaging settings support independent batches")

        try reject("Mismatched control") {
            _ = try ProjectCleaning.preview(store, run: uno.run.id, policy: policy, controlID: pico.run.id)
        }
        let cancelled = ProjectJobControl()
        cancelled.cancel()
        try reject("Cancelled job") { _ = try ProjectJobFiles.execute(job, store: store, destination: nil, control: cancelled, progress: { _ in }) }
        try require(try StreamStudio.analyses(pico).isEmpty, "Cancellation publishes no revision")
        try ProjectJobFiles.save(job, in: store)
        let reloaded = try ProjectJobFiles.load(store, reconcile: false)
        try require(reloaded.first?.id == job.id && reloaded.first?.valid == true, "Approved recipe persists through the job store")
        let result = try ProjectJobFiles.execute(job, store: store, destination: nil, control: .init(), progress: { _ in })
        let retry = try ProjectJobFiles.execute(job, store: store, destination: nil, control: .init(), progress: { _ in })
        try require(result == retry, "Retry after publication reuses the same revision")
        let analyses = try StreamStudio.analyses(pico)
        try require(analyses.count == 1 && analyses[0].id == job.id && ProjectCleaning.isResult(analyses[0]) &&
                    analyses[0].rate_exposure_valid == 0, "One additive diagnostic revision")
        let csv = try ProjectCleaning.export(pico, revision: job.id, to: output, name: "Processed check", checkpoint: {})
        let rows = try String(contentsOf: csv, encoding: .utf8).split(separator: "\n")
        try require(rows.count == Int(job.cleaning!.quality.samples) + 1 &&
                    rows.filter { $0.hasSuffix(",excluded") }.count == 2 &&
                    !rows.contains { $0.split(separator: ",")[1] == "2048" },
                    "Processed CSV has original indices, explicit faults and no gap fill")
        try require(try StudioRangeChecks.rawHashes(pico) == hashes, "Processing and export preserve raw hashes")
        try require(try StreamFiles.read(store.runDirectory(pico.run.id).appendingPathComponent("run.json"), limit: 1_048_576) == rawManifest,
                    "Processing and export preserve run metadata")
        guard let overview = try WaveformOverview.build(uno) else {
            throw StreamFailure.storage("The noise review fixture has no overview.")
        }
        let oldNoise = try PostRunAnalysis.noise(uno, overview: overview)
        var olderAnalyzer = oldNoise
        olderAnalyzer.analyzerVersion = 2
        try require(try PostRunAnalysis.load(oldNoise, reader: uno).current, "New noise review is current")
        try require(try !PostRunAnalysis.load(olderAnalyzer, reader: uno).current, "Older FFT output stays readable as history")
        let mask = ReviewInterval(range: .init(segment: uno.run.segments[0].id, first: 1, end: 2), reason: .manual, action: .excluded)
        let updated = try RunAnnotations.save(.init(masks: [mask]), reader: uno, replacing: nil)
        let historical = try PostRunAnalysis.load(oldNoise, reader: uno)
        try require(!historical.current && historical.annotationRevision == nil, "Exclusion edit makes the previous review historical")
        let freshNoise = try PostRunAnalysis.noise(uno, overview: overview)
        try require(freshNoise.annotationRevision == updated.id && (try PostRunAnalysis.load(freshNoise, reader: uno)).current,
                    "Fresh review reflects the current exclusions")
        _ = try RunAnnotations.undo(uno, revision: updated.id)
        try require(try PostRunAnalysis.load(oldNoise, reader: uno).current, "Undo restores the previously matching noise review")
        _ = try RunAnnotations.save(.init(masks: [mask]), reader: uno, replacing: nil)
        print("PASS noise review analyzer and exclusion freshness with historical readback and undo")
        try reject("New annotations invalidate the approved recipe") {
            _ = try ProjectJobFiles.execute(other, store: store, destination: nil, control: .init(), progress: { _ in })
        }
        _ = try ProjectJobFiles.execute(grouped, store: store, destination: nil, control: .init(), progress: { _ in })
        print("PASS cleaning preview, interrupted coverage, faults, grouped data, cancellation, retry, stale revisions, export, and raw integrity")
        try testMCP(store, allowed: pico.run.id, outside: uno.run.id)
    }

    static func reject(_ message: String, _ action: () throws -> Void) throws {
        do { try action() } catch { return }
        try require(false, message)
    }

    static func testMCP(_ store: StreamProjectStore, allowed: UUID, outside: UUID) throws {
        let time = Date()
        let grant = try CleaningMCPGrant.create(store, runs: [allowed], images: false, now: time)
        var server = try CleaningMCP(grant: grant, clock: { time.addingTimeInterval(1) })
        func send(_ line: String) -> String {
            server.handle(Data(line.utf8)).map { String(decoding: $0, as: UTF8.self) } ?? ""
        }
        try require(send("{").contains("-32700"), "Malformed JSON produces a protocol error")
        try require(send(#"{"jsonrpc":"2.0","id":1,"method":"initialize","params":{"protocolVersion":"2025-11-25"}}"#)
            .contains("signal-bench"), "MCP negotiates stdio protocol")
        _ = send(#"{"jsonrpc":"2.0","method":"notifications/initialized"}"#)
        let tools = send(#"{"jsonrpc":"2.0","id":2,"method":"tools/list"}"#)
        try require(tools.contains("draft_cleaning") && !tools.contains("\"name\":\"waveform_image\""), "MCP hides image calls without permission")
        func call(_ tool: String, _ run: UUID) -> String {
            send("{\"jsonrpc\":\"2.0\",\"id\":3,\"method\":\"tools/call\",\"params\":{\"name\":\"\(tool)\",\"arguments\":{\"run\":\"\(run)\"}}}")
        }
        try require(call("metadata", allowed).contains("Pico original"), "MCP sees a granted run")
        try require(call("metadata", outside).contains("isError"), "MCP rejects an ungranted run")
        try require(call("waveform_image", allowed).contains("isError"), "MCP rejects a forbidden image call")
        try require(call("draft_cleaning", allowed).contains("recordedReadings"), "MCP draft carries a pinned proof")
        try reject("Expired grant") { _ = try CleaningMCP(grant: grant, clock: { time.addingTimeInterval(3601) }) }
        try CleaningMCPGrant.revoke(store)
        try require(call("metadata", allowed).contains("isError"), "Revocation applies to an open connection")
        print("PASS MCP protocol, scope, draft, image permissions, expiry, and revocation")
    }
}
