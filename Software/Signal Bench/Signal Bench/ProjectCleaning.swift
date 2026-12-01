import Darwin
import Foundation

nonisolated struct CleaningPolicy: Codable, Equatable, Sendable {
    var drift = true
    var mains = true
    var maximumLoss = 0.02

    var valid: Bool { (0...0.25).contains(maximumLoss) }
}

nonisolated struct CleaningPreview: Codable, Sendable {
    static let version = 1
    var version = Self.version
    let policy: CleaningPolicy
    let config: StudioRangeConfig
    let quality: StudioRangeQuality
    let metrics: [Metric]
    let pulseChanges: Int
    let baseline: CleaningBaseline?
    let simulation: CleaningSimulation?
    let control: CleaningControl?
    let issues: [String]
    let modelFinding: String?

    struct Metric: Codable, Sendable {
        let rate: Double
        let hz: Int
        let original: Double
        let processed: Double
    }

    var eligible: Bool {
        version == Self.version && policy.valid && config.selection.valid && config.settings.valid &&
        !config.settings.maskGlitches && !config.settings.maskNoise &&
        (!config.settings.drift || policy.drift) &&
        (!(config.settings.notch60 || config.settings.notch120) || policy.mains) &&
        quality.rate_exposure_valid == 0 && issues.isEmpty &&
        quality.samples > 0 && unavailable <= policy.maximumLoss
    }
    static func codeMetric(_ value: Double) -> String {
        let precision = FloatingPointFormatStyle<Double>.number.precision(.significantDigits(3))
        let magnitude = abs(value)
        return value.formatted(magnitude > 0 && (magnitude < 0.001 || magnitude >= 1_000_000)
                               ? precision.notation(.scientific) : precision)
    }

    var unavailable: Double {
        quality.samples > 0 ? (Double(quality.excluded) + Double(quality.settling)) / Double(quality.samples) : 1
    }
}

nonisolated enum ProjectCleaning {
    static func preview(_ store: StreamProjectStore, run id: UUID, policy: CleaningPolicy,
                        suggestion: ReviewWorkerSettings? = nil, finding: String? = nil,
                        controlID: UUID? = nil, simulate: Bool = false) throws -> ProjectJob {
        guard policy.valid else { throw ReviewWorkerError.invalid("Choose a valid coverage limit.") }
        let folder = try store.runDirectory(id)
        let lease = try ProjectReview.ReadLease(folder)
        defer { withExtendedLifetime(lease) {} }
        let run = try store.openRun(id)
        guard run.status != .recording, run.curveSource == nil, !run.isManualDraft else {
            throw ReviewWorkerError.invalid("Choose a saved original recording.")
        }
        let reader = try StreamRangeReader(store: store, run: run).prepared()
        let selection = try ReviewWorker.selection(nil as ReviewRange?, reader: reader)
        let pin = try ProjectJob.Input.pin(reader, selection: selection)
        var reference = try ReviewWorkerSettings(drift: false).resolved(run)
        reference.padBefore = 0
        reference.padAfter = 0
        var config = try StudioRangeReview.config(reader, selection: selection, settings: reference)
        var candidate = reference
        candidate.drift = policy.drift && suggestion?.drift != false
        let rates = Dictionary(uniqueKeysWithValues: run.segments.map { ($0.id, $0.configuredRate(run.settings.nominalRate)) })
        var changes = 0
        var ambiguous = false
        var baseline = BaselineComparison()
        func evaluate(_ settings: ReviewSettings) throws -> StudioRangeResult {
            config = .init(selection: selection, settings: settings, annotationRevision: config.annotationRevision,
                           exclusions: config.exclusions, profileRevision: config.profileRevision)
            changes = 0
            ambiguous = false
            baseline = .init()
            return try StudioRangeReview.analyze(reader, config: config, pairedSpectra: true, includeRawSpectra: false, referenceSettings: reference,
                change: { value in
                    let before = value.before, after = value.after
                    guard before?.decision == "match" || after?.decision == "match" else { return }
                    if let before, let after, before.decision == after.decision,
                       abs(before.height - after.height) <= max(1, before.height * 0.05),
                       abs(before.width - after.width) <= max(1, before.width / 20) { return }
                    changes += 1
                }, interval: { item in
                    if item.action == .review && (item.reason == .noise || item.reason == .glitch) { ambiguous = true }
                }, pairedSample: { segment, index, old, new in
                    guard let rate = rates[segment] else { return }
                    baseline.add(segment: segment, index: index, rate: rate, original: old, processed: new)
                })
        }
        func bands(_ result: StudioRangeResult) -> [CleaningPreview.Metric] {
            result.pairedSpectra.flatMap { spectrum in
                [60, 120].compactMap { hz -> CleaningPreview.Metric? in
                    guard let peer = spectrum.reference, spectrum.windows >= 2,
                          let before = spectrum.bandPower(peer, around: Double(hz)),
                          let after = spectrum.bandPower(spectrum.processed, around: Double(hz)),
                          before.isFinite, after.isFinite else { return nil }
                    return .init(rate: spectrum.sampleRate, hz: hz, original: before, processed: after)
                }
            }
        }
        var result = try evaluate(candidate)
        if candidate.drift, baseline.report.map({ $0.original > 0 && $0.processed <= $0.original * 0.90 }) != true {
            candidate.drift = false
            result = try evaluate(candidate)
        }
        if policy.mains {
            for hz in [60, 120] where (hz == 60 ? suggestion?.notch60 : suggestion?.notch120) != false {
                guard rates.values.allSatisfy({ $0 > Double(hz * 2) }) else { continue }
                // Test only when the raw spectrum contains a resolved line above adjacent bands.
                let hasPickup = !result.pairedSpectra.isEmpty && result.pairedSpectra.allSatisfy { spectrum in
                    guard let peer = spectrum.reference, spectrum.windows >= 2 else { return false }
                    let spacing = spectrum.sampleRate / Double(spectrum.transformSize)
                    let center = Double(hz)
                    guard center > 4 * spacing, center + 4 * spacing < spectrum.sampleRate / 2,
                          let line = spectrum.bandPower(peer, around: center),
                          let lower = spectrum.bandPower(peer, around: center - 4 * spacing),
                          let upper = spectrum.bandPower(peer, around: center + 4 * spacing) else { return false }
                    return line > 0 && line >= 4 * max(lower, upper)
                }
                guard hasPickup else { continue }
                var trial = candidate
                if hz == 60 { trial.notch60 = true } else { trial.notch120 = true }
                let evaluated = try evaluate(trial)
                let measured = bands(evaluated).filter { $0.hz == hz }
                if !measured.isEmpty && measured.allSatisfy({ $0.processed <= 0.75 * $0.original }) {
                    candidate = trial
                    result = evaluated
                } else {
                    result = try evaluate(candidate)
                }
            }
        }
        var issues: [String] = []
        if changes > 0 { issues.append("Processing changes Pulse Matches.") }
        if ambiguous {
            issues.append("Possible glitches or noise bursts need review.")
        }
        let unavailable = Double(result.quality.excluded + result.quality.settling) / Double(max(1, result.quality.samples))
        if unavailable > policy.maximumLoss { issues.append("Unavailable readings exceed the approved limit.") }
        if result.quality.samples <= result.quality.excluded + result.quality.settling { issues.append("No usable readings remain.") }
        let control = try (controlID ?? run.linkedPreruns.first?.run).map { try CleaningControl.compare($0, reader: reader) }
        let simulation = try simulate ? CleaningSimulation.evaluate(run, settings: candidate) : nil
        try pin.verify(.init(store: store, run: store.openRun(id)))
        let preview = CleaningPreview(policy: policy, config: config, quality: result.quality, metrics: bands(result),
                                      pulseChanges: changes, baseline: baseline.report, simulation: simulation, control: control,
                                      issues: issues, modelFinding: finding)
        return ProjectJob(project: store.identity.id, kind: .cleanRun, input: pin, name: run.name, estimatedBytes: 1_048_576,
                          cleaning: preview)
    }

    static func publish(_ job: ProjectJob, reader: StreamRangeReader, checkpoint: @escaping () throws -> Void,
                        progress: @escaping (Double) -> Void = { _ in }) throws -> URL {
        guard let preview = job.cleaning, preview.version == CleaningPreview.version, preview.eligible,
              preview.config.selection == job.input.selection, preview.config.annotationRevision == job.input.annotations else {
            throw ReviewWorkerError.stale
        }
        let annotation = try RunAnnotations.read(reader)
        guard preview.config.exclusions == (annotation?.masks ?? []) else { throw ReviewWorkerError.stale }
        let parent = try StreamFiles.directory("analyses", in: reader.store.runDirectory(reader.run.id), create: true)
        let target = parent.appendingPathComponent(job.id.uuidString, isDirectory: true)
        if try StreamFiles.isPresent(target) {
            let prior = try StreamFiles.read(StreamAnalysisManifest.self, target.appendingPathComponent("analysis.json"))
            guard prior.id == job.id, prior.run == reader.run.id, prior.analyzer == StudioRangeReview.analyzer,
                  let proof = prior.outputs.first(where: { $0.file == "cleaning.json" && $0.valid }),
                  proof.sha256 == StreamFiles.sha(try StreamFiles.encoder.encode(preview)) else { throw ReviewWorkerError.stale }
            let evidence = try StreamFiles.read(target.appendingPathComponent(proof.file), limit: 16_777_216)
            guard UInt64(evidence.count) == proof.bytes, StreamFiles.sha(evidence) == proof.sha256 else {
                throw ReviewWorkerError.stale
            }
            return target
        }
        var read: UInt64 = 0
        var lastProgress = 0
        _ = try StudioRangeReview.save(reader, config: preview.config, id: job.id, cleaning: preview, checkpoint: checkpoint,
            didRead: { count in
                read += UInt64(count)
                let percent = Int(90 * min(1, Double(read) / Double(job.input.recordedReadings)))
                if percent > lastProgress {
                    lastProgress = percent
                    progress(Double(percent) / 100)
                }
            }) {
            try job.input.verify(.init(store: reader.store, run: reader.store.openRun(reader.run.id)))
            if let proof = preview.control?.input {
                try proof.verify(.init(store: reader.store, run: reader.store.openRun(proof.run)))
            }
        }
        return target
    }

    static func export(_ reader: StreamRangeReader, revision: UUID, to folder: URL, name: String,
                       checkpoint: @escaping () throws -> Void) throws -> URL {
        let lease = try ProjectReview.ReadLease(reader.store.runDirectory(reader.run.id))
        defer { withExtendedLifetime(lease) {} }
        let manifests = try StreamStudio.analyses(reader)
        guard let manifest = manifests.first(where: { $0.id == revision && isResult($0) }) else { throw ReviewWorkerError.stale }
        let config = try StudioRangeReview.load(reader, manifest: manifest)
        let target = folder.appendingPathComponent(try SessionStore.projectName(name) + ".csv")
        let temporary = folder.appendingPathComponent(".processed-" + UUID().uuidString)
        defer { try? FileManager.default.removeItem(at: temporary) }
        let output = try StreamOutput(temporary)
        try output.line("segment,reading_index,time_seconds,processed_adc_code,quality")
        let segments = Dictionary(uniqueKeysWithValues: reader.run.segments.map { ($0.id, $0) })
        _ = try StudioRangeReview.analyze(reader, config: config, includePulses: false,
            expectedSourceHash: manifest.sourceHash, includeRawSpectra: false, source: { _ in try checkpoint() },
            processedSample: { segment, index, value, excluded, settling in
                guard let timing = segments[segment] else { throw ReviewWorkerError.stale }
                let time = timing.timelineStart + Double(index) / timing.configuredRate(reader.run.settings.nominalRate)
                let status = settling ? "filter_settling" : excluded ? "excluded" : "usable"
                try output.line("\(segment.uuidString),\(index),\(time),\(value.map { String($0) } ?? ""),\(status)")
            })
        _ = try output.finish(file: target.lastPathComponent, type: "signalbench.processed-waveform")
        try checkpoint()
        try reader.store.verify()
        guard renamex_np(temporary.path, target.path, UInt32(RENAME_EXCL)) == 0 else { throw StreamFiles.posix() }
        try StreamFiles.sync(folder)
        return target
    }

    static func report(_ reader: StreamRangeReader, manifest: StreamAnalysisManifest) throws -> CleaningPreview {
        guard manifest.run == reader.run.id, isResult(manifest),
              let proof = manifest.outputs.first(where: { $0.file == "cleaning.json" && $0.valid }) else {
            throw ReviewWorkerError.stale
        }
        let run = try reader.store.runDirectory(reader.run.id)
        let parent = try StreamFiles.directory("analyses", in: run, create: false)
        let folder = try StreamFiles.directory(manifest.id.uuidString, in: parent, create: false)
        let bytes = try StreamFiles.read(folder.appendingPathComponent(proof.file), limit: 16_777_216)
        guard UInt64(bytes.count) == proof.bytes, StreamFiles.sha(bytes) == proof.sha256 else { throw ReviewWorkerError.stale }
        let report = try StreamFiles.decoder.decode(CleaningPreview.self, from: bytes)
        guard report.eligible, report.config.selection == manifest.selection,
              report.config.annotationRevision == manifest.annotationRevision,
              report.config.profileRevision == manifest.profileRevision else { throw ReviewWorkerError.stale }
        return report
    }

    static func isResult(_ manifest: StreamAnalysisManifest) -> Bool {
        manifest.analyzer == StudioRangeReview.analyzer &&
        manifest.outputs.contains { $0.file == "cleaning.json" && $0.type == "signalbench.cleaning-preview" }
    }
}


nonisolated struct CleaningBaseline: Codable, Sendable {
    let original: Double
    let processed: Double
}

nonisolated private struct BaselineComparison {
    private var segment: UUID?
    private var block: UInt64 = 0
    private var last: UInt64?
    private var count = 0
    private var original = 0.0
    private var processed = 0.0
    private var previous: (original: Double, processed: Double)?
    private var differences = 0
    private var originalSquares = 0.0
    private var processedSquares = 0.0

    mutating func add(segment: UUID, index: UInt64, rate: Double, original: Double, processed: Double) {
        let size = UInt64(max(1, (rate / 10).rounded()))
        let block = index / size
        let contiguous = self.segment == segment && last.map { $0 + 1 == index } == true
        if !contiguous || self.block != block {
            if !contiguous { previous = nil }
            self.segment = segment
            self.block = block
            count = 0
            self.original = 0
            self.processed = 0
        }
        last = index
        count += 1
        self.original += original
        self.processed += processed
        if count == Int(size) {
            let average = (self.original / Double(count), self.processed / Double(count))
            if let previous {
                originalSquares += pow(average.0 - previous.original, 2)
                processedSquares += pow(average.1 - previous.processed, 2)
                differences += 1
            }
            previous = average
        }
    }

    var report: CleaningBaseline? {
        guard differences >= 2 else { return nil }
        return .init(original: sqrt(originalSquares / Double(differences)),
                     processed: sqrt(processedSquares / Double(differences)))
    }
}
