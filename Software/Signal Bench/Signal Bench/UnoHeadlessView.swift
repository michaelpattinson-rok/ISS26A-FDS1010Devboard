import SwiftUI

struct UnoHeadlessView: View {
    @ObservedObject var bench: StreamingBench
    @State private var hours = "1"
    @State private var minutes = "0"
    @State private var confirmation: UnoHeadlessStatus?

    private var seconds: Int {
        guard let hours = Int(hours), let minutes = Int(minutes),
              (0...24).contains(hours), (0...59).contains(minutes) else { return 0 }
        return hours * 3600 + minutes * 60
    }

    var body: some View {
        ScrollView {
            VStack(alignment: .leading, spacing: 20) {
                Text("Headless").font(.largeTitle.weight(.semibold))
                if bench.headlessAvailable {
                    if let status = bench.headlessStatus {
                        controls(status)
                    } else {
                        if bench.headlessRequest { ProgressView("Reading Uno settings") }
                        else { Button("Read Uno Settings") { bench.refreshHeadless() } }
                    }
                } else {
                    Label(bench.connected && bench.board == .unoR4
                          ? "This Uno needs card recording firmware."
                          : "Connect an Uno R4 Minima to manage card recording.",
                          systemImage: "cable.connector")
                        .foregroundStyle(.secondary)
                }
                if let message = bench.headlessError {
                    Label(message, systemImage: "exclamationmark.circle").foregroundStyle(.secondary)
                }
            }
            .frame(maxWidth: 580, alignment: .leading)
            .padding(24)
            .frame(maxWidth: .infinity, alignment: .leading)
        }
        .task(id: bench.connectionEpoch) {
            while !Task.isCancelled {
                bench.refreshHeadless()
                try? await Task.sleep(for: .seconds(4))
            }
        }
        .onChange(of: bench.headlessStatus?.seconds, initial: true) { _, value in
            guard let value else { return }
            hours = String(value / 3600)
            minutes = String(value % 3600 / 60)
        }
        .onChange(of: bench.connectionEpoch) { confirmation = nil }
        .onChange(of: bench.headlessStatus?.cardID) { _, id in
            if confirmation?.cardID != id { confirmation = nil }
        }
        .confirmationDialog("Format the Uno’s microSD card?",
                            isPresented: Binding(get: { confirmation != nil }, set: { if !$0 { confirmation = nil } }),
                            titleVisibility: .visible,
                            presenting: confirmation) { card in
            Button("Erase and Format", role: .destructive) {
                bench.formatHeadlessCard(card.cardID)
                confirmation = nil
            }
        } message: { card in
            Text("This erases every file on the \(card.cardSummary.lowercased()) ending in \(String(card.cardID, radix: 16).suffix(8)) and creates one FAT32 partition.")
        }
    }

    @ViewBuilder private func controls(_ status: UnoHeadlessStatus) -> some View {
        GroupBox("Standalone recording") {
            VStack(alignment: .leading, spacing: 12) {
                Text("100,000 samples/s · A0 · Raw 14-bit")
                    .foregroundStyle(.secondary)
                ViewThatFits(in: .horizontal) {
                    HStack(alignment: .bottom, spacing: 12) {
                        durationFields
                        saveDuration(status)
                    }
                    VStack(alignment: .leading, spacing: 10) {
                        HStack(spacing: 12) { durationFields }
                        saveDuration(status)
                    }
                }
                if !(60...86_400).contains(seconds) {
                    Text("Enter a duration from 00:01 to 24:00 with minutes from 0 to 59.")
                        .font(.callout).foregroundStyle(.secondary)
                }
                Text(status.multipleRuns
                     ? "Hold the Uno button for five seconds to start or stop. Each recording is saved separately."
                     : "Hold the Uno button for five seconds to start or stop. Starting formats the whole card. Import the previous run first.")
                    .font(.callout).foregroundStyle(.secondary)
            }.padding(.vertical, 6).frame(maxWidth: .infinity, alignment: .leading)
        }
        if status.multipleRuns {
            GroupBox("Uno clock") {
                HStack {
                    Text(status.clockSet ? "Clock set" : "Clock not set")
                    Spacer()
                    Button("Sync Clock from Mac") { bench.syncHeadlessClock() }
                        .disabled(!bench.canManageHeadless)
                }.padding(.vertical, 6)
            }
        }
        GroupBox("MicroSD card") {
            VStack(alignment: .leading, spacing: 12) {
                HStack {
                    Text(status.state.title).fontWeight(.medium)
                    Spacer()
                    Text(status.cardSummary).foregroundStyle(.secondary)
                }
                if status.state == .formatting {
                    HStack(spacing: 8) {
                        ProgressView().controlSize(.small).accessibilityLabel("Formatting card")
                        Text("Keep the card and power connected.").foregroundStyle(.secondary)
                    }
                } else if status.capacity > 0 {
                    if let free = status.freeBytes {
                        let used = status.capacity - free
                        ProgressView(value: Double(used), total: Double(status.capacity))
                            .accessibilityLabel("Card space used")
                            .accessibilityValue(UnoHeadlessStatus.bytes(used))
                        LabeledContent("Free", value: UnoHeadlessStatus.bytes(free))
                        LabeledContent("Used", value: UnoHeadlessStatus.bytes(used))
                    } else {
                        Text(status.mounted ? "Free space unavailable." : "FAT32 required for recording.")
                            .foregroundStyle(.secondary)
                    }
                }
                if status.state != .formatting, status.saved > 0 {
                    LabeledContent("Last run", value: "\(status.saved.formatted()) samples")
                }
                if status.state != .formatting {
                    HStack {
                        Button("Format SD Card…", role: .destructive) { confirmation = status }
                            .disabled(!bench.canManageHeadless || status.cardID == 0)
                        if bench.headlessRequest { ProgressView().controlSize(.small) }
                    }
                }
            }.padding(.vertical, 6).frame(maxWidth: .infinity, alignment: .leading)
        }
    }

    @ViewBuilder private var durationFields: some View {
        numberField("Hours", value: $hours)
        numberField("Minutes", value: $minutes)
    }

    private func saveDuration(_ status: UnoHeadlessStatus) -> some View {
        Button("Save Duration") { bench.setHeadlessDuration(seconds) }
            .disabled(!bench.canManageHeadless || !(60...86_400).contains(seconds) || seconds == status.seconds)
    }

    private func numberField(_ title: String, value: Binding<String>) -> some View {
        VStack(alignment: .leading, spacing: 4) {
            Text(title).font(.caption).foregroundStyle(.secondary)
            TextField(title, text: value)
                .textFieldStyle(.roundedBorder).labelsHidden()
        }.frame(width: 64)
    }
}
