import Foundation

nonisolated struct CleaningControl: Codable, Sendable {
    let input: ProjectJob.Input
    let name: String
    let readings: UInt64
    let noise: Double?
    let scores: [CleaningPreview.Metric]

    static func compare(_ id: UUID, reader: StreamRangeReader) throws -> Self {
        let store = reader.store
        let lease = try ProjectReview.ReadLease(store.runDirectory(id))
        defer { withExtendedLifetime(lease) {} }
        let control = try store.openRun(id)
        let a = reader.run.settings, b = control.settings
        let link = reader.run.linkedPreruns.first { $0.run == id }
        if let link { _ = try CalibratedPrerun.verify(link, in: store) }
        guard control.id != reader.run.id, control.status != .recording, control.curveSource == nil,
              a.board == b.board, a.channel == b.channel, a.gain == b.gain,
              a.nominalRate == b.nominalRate, a.picoAveraging == b.picoAveraging,
              a.adcAveraging == b.adcAveraging, link != nil || (a.wiring == b.wiring && !a.wiring.isEmpty) else {
            throw ReviewWorkerError.invalid("Choose a control with matching board, channel, rate, averaging, gain and wiring.")
        }
        let input = try StreamRangeReader(store: store, run: control).prepared()
        let selection = try ReviewWorker.selection(nil as ReviewRange?, reader: input)
        let proof = try ProjectJob.Input.pin(input, selection: selection)
        guard let overview = try WaveformOverview.read(input) ?? WaveformOverview.build(input, publish: false) else {
            throw ReviewWorkerError.invalid("The control has no saved readings.")
        }
        let scores = try PostRunAnalysis.spectra(input, selection: selection, exclusions: []).flatMap { spectrum in
            [60, 120].map { hz in
                let step = spectrum.sampleRate / Double(spectrum.transformSize)
                let power = spectrum.points.filter { abs($0.hz - Double(hz)) <= step * 1.5 }.reduce(0) { $0 + $1.density * step }
                return CleaningPreview.Metric(rate: spectrum.sampleRate, hz: hz, original: power, processed: power)
            }
        }
        try proof.verify(.init(store: store, run: store.openRun(id)))
        return .init(input: proof, name: control.name, readings: proof.recordedReadings,
                     noise: ProfileAnalyzer.median(overview.minutes.compactMap(\.noise)), scores: scores)
    }
}

nonisolated struct CleaningSimulation: Codable, Sendable {
    let seed: UInt64
    let injected: Int
    let original: [Pulse]
    let processed: [Pulse]
    let unavailable: UInt64
    let missing: Int

    struct Pulse: Codable, Sendable {
        let sample: UInt64
        let height: Double
        let width: Int
        let offsetUS: Double
    }

    static func evaluate(_ run: StreamRun, settings: ReviewSettings, seed: UInt64 = 42) throws -> Self {
        guard var segment = run.segments.first else { throw ReviewWorkerError.stale }
        segment.timelineStart = 0
        let rate = segment.configuredRate(run.settings.nominalRate)
        let count = Int(rate.rounded(.down))
        let gap = (count / 3)..<(count / 3 + max(1, count / 250))
        let peaks = [count / 5, count * 3 / 5, count * 4 / 5]
        let width = min(settings.maxWidth, max(settings.minWidth, Int(rate * 0.0002)))
        let maximum = Int(segment.board.maxCode)
        let height = min(Double(maximum) / 4, max(32, 3 * settings.height))
        var random = seed
        var spans: [ReviewSpan] = []
        for range in [0..<gap.lowerBound, gap.upperBound..<count] {
            try Task.checkCancellation()
            let words: [UInt16] = range.map { index in
                let time = Double(index) / rate
                let hum = 14 * sin(2 * .pi * 60 * time) + 5 * sin(2 * .pi * 120 * time)
                let drift = 10 * sin(2 * .pi * time)
                random = random &* 6364136223846793005 &+ 1
                let noise = Double(Int((random >> 60) & 15) - 8) / 4
                let pulse = peaks.reduce(0.0) { accumulator, peak in
                    accumulator + (abs(index - peak) < width / 2 ? settings.polarity.sign * height : 0)
                }
                if index == count / 2 { return UInt16(maximum) }
                if index == count * 9 / 10 { return segment.picoAveraging == nil ? 0x8000 : 0xC000 }
                return UInt16(min(maximum, max(0, Int((Double(maximum / 2) + hum + drift + noise + pulse).rounded()))))
            }
            spans.append(.init(segment: segment, first: UInt64(range.lowerBound), words: words,
                               means: segment.picoAveraging == nil ? nil : words.map { Double(segment.board.sampleCode($0)) }))
        }
        let input = ReviewInput(run: run, selection: .init(lower: 0, upper: Double(count) / rate), spans: spans, refs: [],
            gaps: [.init(range: .init(segment: segment.id, first: UInt64(gap.lowerBound), end: UInt64(gap.upperBound)),
                         reason: .gap, action: .missing)])
        let result = try StudioReview.analyze(input, settings: settings, manual: [])
        func measured(_ values: [ReviewPulse]) -> [Pulse] {
            peaks.compactMap { peak in
                guard let candidate = values.filter({ $0.decision == "match" && abs(Int($0.peakIndex) - peak) <= width })
                    .min(by: { abs(Int($0.peakIndex) - peak) < abs(Int($1.peakIndex) - peak) }) else { return nil }
                return .init(sample: UInt64(peak), height: candidate.height, width: candidate.width,
                             offsetUS: Double(Int(candidate.peakIndex) - peak) * 1_000_000 / rate)
            }
        }
        return .init(seed: seed, injected: peaks.count, original: measured(result.raw), processed: measured(result.processed),
                     unavailable: result.excluded + result.filterSettling, missing: gap.count)
    }
}
