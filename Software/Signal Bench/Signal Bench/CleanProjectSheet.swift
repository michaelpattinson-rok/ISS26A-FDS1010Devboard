import AppKit
import SwiftUI
import UniformTypeIdentifiers

struct CleanProjectSheet: View {
    @Environment(\.dismiss) private var dismiss
    @ObservedObject var bench: StreamingBench
    @ObservedObject var localAI: LocalAISettings
    let store: StreamProjectStore
    let runs: [StreamRun]
    @State private var policy = CleaningPolicy()
    @State private var useModel = false
    @State private var preparing = false
    @State private var rows: [Row] = []
    @State private var message: String?
    @State private var draft: CleaningDraft?
    @State private var importing = false
    @State private var grantImages = false
    @State private var simulate = false
    @State private var control: UUID?

    private struct Row: Identifiable, Sendable {
        let id: UUID
        let name: String
        var job: ProjectJob?
        var error: String?
    }
    nonisolated private struct ModelFinding: Decodable {
        let text: String
    }

    init(bench: StreamingBench, localAI: LocalAISettings, store: StreamProjectStore, runs: [StreamRun]) {
        self.bench = bench
        self.localAI = localAI
        self.store = store
        self.runs = runs
    }

    #if STREAM_TESTING
    init(layoutBench bench: StreamingBench, store: StreamProjectStore, runs: [StreamRun], previews: [ProjectJob]) {
        self.init(bench: bench, localAI: bench.localAI, store: store, runs: runs)
        _policy = State(initialValue: previews.first?.cleaning?.policy ?? .init())
        _rows = State(initialValue: previews.map { Row(id: $0.input.run, name: $0.name, job: $0) })
    }
    #endif

    private var eligible: [ProjectJob] { rows.compactMap(\.job).filter(\.valid) }

    var body: some View {
        VStack(alignment: .leading, spacing: 14) {
            VStack(alignment: .leading, spacing: 3) {
                Text("Clean Project").font(.title2.weight(.semibold))
                Text("\(runs.count) selected recordings").foregroundStyle(.secondary)
            }
            GroupBox("Cleaning policy") {
                VStack(alignment: .leading, spacing: 9) {
                    Toggle("Correct baseline drift", isOn: $policy.drift)
                    Toggle("Reduce measured 60 Hz and 120 Hz pickup", isOn: $policy.mains)
                    Picker("Maximum excluded or settling", selection: $policy.maximumLoss) {
                        Text("0%").tag(0.0)
                        Text("1%").tag(0.01)
                        Text("2%").tag(0.02)
                        Text("5%").tag(0.05)
                        Text("10%").tag(0.10)
                    }
                    Toggle("Test recipe with synthetic pulses", isOn: $simulate)
                    Picker("Control recording", selection: $control) {
                        Text("Linked dark prerun when available").tag(UUID?.none)
                        ForEach(bench.runs.compactMap(\.run).filter { run in
                            !runs.contains(where: { $0.id == run.id }) && run.status != .recording && run.curveSource == nil
                        }, id: \.id) { run in
                            Text(run.name).tag(Optional(run.id))
                        }
                    }
                    HStack {
                        Toggle(localAI.ready ? "Review with \(localAI.model)" : "Review with Local AI", isOn: $useModel)
                            .disabled(!localAI.ready)
                        SettingsLink { Text("Local AI Settings") }
                    }
                }.frame(maxWidth: .infinity, alignment: .leading).padding(4)
            }.disabled(preparing)
            if let draft {
                Label("Agent suggestion for \(runs.first(where: { $0.id == draft.run })?.name ?? "a selected run")", systemImage: "doc.text")
                    .font(.callout)
            }
            if preparing {
                ProgressView("Preparing preview", value: bench.operationProgress ?? 0)
            } else if !rows.isEmpty {
                List(rows) { row in
                    VStack(alignment: .leading, spacing: 4) {
                        Label {
                            Text(row.name).font(.headline)
                        } icon: {
                            Image(systemName: row.job?.valid == true ? "checkmark.circle" : "exclamationmark.circle")
                                .foregroundStyle(row.job?.valid == true ? Color.accentColor : Color.orange)
                        }
                        if let preview = row.job?.cleaning {
                            Text("\(preview.quality.samples.formatted()) saved · \(preview.quality.excluded.formatted()) excluded · \(preview.quality.settling.formatted()) settling")
                            if !preview.quality.gaps.isEmpty {
                                let known = preview.quality.gaps.count { $0.end != nil }
                                Text("\(known) known gaps · \(preview.quality.gaps.count - known) unknown boundaries").foregroundStyle(.secondary)
                            }
                            Text("\(preview.quality.rawMatches) raw and \(preview.quality.processedMatches) processed Pulse Matches")
                            Text(preview.config.settings.filterSummary)
                            ForEach(Array(preview.metrics.enumerated()), id: \.offset) { _, metric in
                                Text("\(metric.hz) Hz at \(metric.rate.formatted()) readings/s · \(CleaningPreview.codeMetric(metric.original)) to \(CleaningPreview.codeMetric(metric.processed)) codes²")
                            }
                            if let baseline = preview.baseline {
                                Text("Baseline variation · \(baseline.original.formatted(.number.precision(.fractionLength(2)))) to \(baseline.processed.formatted(.number.precision(.fractionLength(2)))) codes")
                            }
                            if let control = preview.control {
                                Text("Control · \(control.name) · \(control.readings.formatted()) readings")
                            }
                            if let simulation = preview.simulation {
                                DisclosureGroup("Synthetic check") {
                                    Text("\(simulation.original.count) raw and \(simulation.processed.count) processed matches of \(simulation.injected) injected pulses")
                                    ForEach(simulation.processed, id: \.sample) { pulse in
                                        Text("Sample \(pulse.sample) · \(pulse.height.formatted(.number.precision(.fractionLength(2)))) codes · \(pulse.width) readings · \(pulse.offsetUS.formatted(.number.precision(.fractionLength(2)))) µs offset")
                                    }
                                }
                            }
                            ForEach(preview.issues, id: \.self) { Text($0) }
                            if let finding = preview.modelFinding {
                                DisclosureGroup("Local AI findings") { Text(finding).textSelection(.enabled) }
                            }
                        }
                        if let error = row.error { Text(error) }
                    }.font(.callout).padding(.vertical, 4)
                }.listStyle(.inset)
            } else {
                ContentUnavailableView("Preview the batch", systemImage: "waveform.path",
                                       description: Text("See which runs can be cleaned and which need review."))
            }
            if let message { Text(message).font(.callout).foregroundStyle(.secondary).textSelection(.enabled) }
            HStack {
                Menu("Agent Access") {
                    Toggle("Allow waveform images", isOn: $grantImages)
                    Button("Create 1 Hour Grant…", action: createGrant)
                    Button("Revoke Project Grants", action: revokeGrants)
                    Divider()
                    Button("Import Recipe Draft…") { importing = true }
                }.disabled(preparing)
                Spacer()
                Button(preparing ? "Stop" : "Close") {
                    if preparing { bench.cancelWork() } else { dismiss() }
                }.keyboardShortcut(.cancelAction)
                Button(rows.isEmpty ? "Preview" : "Preview Again", action: preview).disabled(preparing || bench.busy)
                if !eligible.isEmpty {
                    Button(eligible.count == 1 ? "Approve 1 Run" : "Approve \(eligible.count) Runs") {
                        let count = bench.approveJobs(eligible).count
                        if count == eligible.count { dismiss() }
                        else { message = "\(count) jobs queued. Review Jobs before retrying the batch."; rows = [] }
                    }.buttonStyle(.borderedProminent).disabled(preparing || bench.busy)
                }
            }
        }
        .padding(20).frame(minWidth: 520, idealWidth: 650, minHeight: 480, idealHeight: 610)
        .interactiveDismissDisabled(preparing)
        .onChange(of: policy) { rows = [] }
        .onChange(of: useModel) { rows = [] }
        .onChange(of: simulate) { rows = [] }
        .onChange(of: control) { rows = [] }
        .fileImporter(isPresented: $importing, allowedContentTypes: [.json], allowsMultipleSelection: false) { result in
            do {
                guard let url = try result.get().first else { return }
                let scoped = url.startAccessingSecurityScopedResource()
                defer { if scoped { url.stopAccessingSecurityScopedResource() } }
                let value = try StreamFiles.decoder.decode(CleaningDraft.self, from: StreamFiles.read(url, limit: 16_384))
                guard value.valid, value.project == store.identity.id, runs.contains(where: { $0.id == value.run }) else {
                    throw ReviewWorkerError.invalid("Choose a recipe draft for a selected run in this Project.")
                }
                draft = value
                rows = []
            } catch { message = error.localizedDescription }
        }
    }

    private func preview() {
        preparing = true
        message = nil
        rows = []
        let store = store, runs = runs, policy = policy, draft = draft, control = control, simulate = simulate
        let model = useModel && localAI.ready ? localAI.model : nil
        let endpoint = localAI.endpoint, reasoning = localAI.reasoning, images = localAI.allowImages
        bench.performWithProgress("Previewing Project cleaning", failure: { preparing = false }) { progress in
            var result: [Row] = []
            for (index, run) in runs.enumerated() {
                try Task.checkCancellation()
                var row = Row(id: run.id, name: run.name)
                do {
                    let scopedDraft = draft.flatMap { $0.run == run.id ? $0 : nil }
                    if let scopedDraft {
                        try scopedDraft.input.verify(.init(store: store, run: store.openRun(run.id)))
                    }
                    let draftSettings = scopedDraft?.settings
                    var recommendation = draftSettings
                    var finding = draft.flatMap { $0.run == run.id ? $0.finding : nil }
                    if let model, draftSettings == nil, run.curveSource == nil, !run.segments.isEmpty {
                        do {
                            let review = try ProjectReview(store: store, approved: [run.id])
                            let client = try LMStudioClient(endpoint)
                            defer { client.session.invalidateAndCancel() }
                            var proposals: [ReviewProposal] = []
                            var toolCount = 0
                            try await client.reviewProject(review, model: model, reasoning: reasoning,
                                prompt: "Inspect the saved run’s quality and spectrum. Compare drift or mains filters when appropriate. Do not suggest excluding ambiguous pulses or changing pulse thresholds. Summarize the verified evidence.",
                                images: images) { kind, item in
                                    if kind == "tool_result" { toolCount += 1 }
                                    if kind == "proposal", let proposal = item as? ReviewProposal, proposal.run == run.id {
                                        proposals.append(proposal)
                                    }
                                    if kind == "agent_answer", toolCount > 0 {
                                        let answer = try StreamFiles.decoder.decode(ModelFinding.self, from: StreamFiles.encoder.encode(item))
                                        finding = String((model + ": " + answer.text).prefix(2000))
                                    }
                                }
                            recommendation = proposals.last?.request.settings
                        } catch is CancellationError { throw CancellationError() }
                        catch { finding = "Local AI review was unavailable. \(error.localizedDescription.prefix(300))" }
                    }
                    row.job = try ProjectCleaning.preview(store, run: run.id, policy: policy,
                                                           suggestion: recommendation, finding: finding, controlID: control, simulate: simulate)
                } catch is CancellationError { throw CancellationError() }
                catch { row.error = error.localizedDescription }
                result.append(row)
                progress(Double(index + 1) / Double(runs.count))
            }
            return result
        } completion: { result in
            rows = result
            preparing = false
        }
    }

    private func createGrant() {
        let ids = runs.filter { $0.curveSource == nil && $0.status != .recording && $0.segments.contains { $0.savedSamples > 0 } }.map(\.id)
        do {
            let grant = try CleaningMCPGrant.create(store, runs: ids, images: grantImages)
            NSWorkspace.shared.activateFileViewerSelecting([grant])
            message = "Grant expires in one hour. Pass this file to the Signal Bench MCP helper."
        } catch { message = error.localizedDescription }
    }

    private func revokeGrants() {
        do {
            try CleaningMCPGrant.revoke(store)
            message = "Project agent grants revoked."
        } catch { message = error.localizedDescription }
    }
}
