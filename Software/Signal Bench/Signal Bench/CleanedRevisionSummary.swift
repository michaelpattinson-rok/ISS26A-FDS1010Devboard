import SwiftUI

struct CleanedRevisionSummary: View {
    let reader: StreamRangeReader
    let manifest: StreamAnalysisManifest
    @State private var report: CleaningPreview?
    @State private var issue: String?

    var body: some View {
        if let report {
            VStack(alignment: .leading, spacing: 5) {
                Text(report.config.settings.filterSummary)
                Text("\(report.quality.samples.formatted()) saved · \(report.quality.excluded.formatted()) excluded · \(report.quality.settling.formatted()) settling")
                if let baseline = report.baseline {
                    Text("Baseline variation: \(CleaningPreview.codeMetric(baseline.original)) to \(CleaningPreview.codeMetric(baseline.processed)) ADC codes")
                }
                ForEach(Array(report.metrics.enumerated()), id: \.offset) { _, metric in
                    Text("\(metric.hz) Hz: \(CleaningPreview.codeMetric(metric.original)) to \(CleaningPreview.codeMetric(metric.processed)) ADC codes²")
                }
                if let control = report.control { Text("Control: \(control.name)") }
                if let simulation = report.simulation {
                    Text("Synthetic check: \(simulation.processed.count) of \(simulation.injected) injected pulses matched")
                }
                if let finding = report.modelFinding {
                    DisclosureGroup("Agent findings") {
                        ScrollView { Text(finding).frame(maxWidth: .infinity, alignment: .leading).textSelection(.enabled) }
                            .frame(maxHeight: 130)
                    }
                }
            }.font(.callout)
        } else if let issue {
            Text(issue).font(.callout).foregroundStyle(.secondary)
        } else {
            ProgressView("Opening cleaned revision").task(id: manifest.id) {
                let reader = reader, manifest = manifest
                do {
                    report = try await Task.detached(priority: .utility) {
                        try ProjectCleaning.report(reader, manifest: manifest)
                    }.value
                } catch { issue = error.localizedDescription }
            }
        }
    }
}
