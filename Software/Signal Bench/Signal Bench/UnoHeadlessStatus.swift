import Foundation

nonisolated struct UnoHeadlessStatus: Equatable, Sendable {
    enum State: String, Sendable {
        case ready, preparing, formatting, settling, recording, saving, saved, fault

        var busy: Bool { [.preparing, .formatting, .settling, .recording, .saving].contains(self) }

        var title: String {
            switch self {
            case .ready: "Ready"
            case .preparing: "Preparing recording"
            case .formatting: "Formatting card"
            case .settling: "Settling"
            case .recording: "Recording to card"
            case .saving: "Saving to card"
            case .saved: "Run saved"
            case .fault: "Card or recording error"
            }
        }
    }

    let request: UInt32
    let state: State
    let seconds: Int
    let cardID: UInt64
    let capacity: UInt64
    let freeBytes: UInt64?
    let saved: UInt64
    let mounted: Bool
    let ticket: UInt32
    let result: String
    let multipleRuns: Bool
    let clockSet: Bool

    var cardSummary: String {
        cardID == 0 ? "No card detected" : Self.bytes(capacity) + " card"
    }

    static func bytes(_ count: UInt64) -> String {
        ByteCountFormatter.string(fromByteCount: Int64(clamping: count), countStyle: .file)
    }

    init?(_ line: String) {
        guard line.hasPrefix("SB1 HEADLESS ") else { return nil }
        let fields = SBRecordAssembler.fields(line.split(whereSeparator: \.isWhitespace).dropFirst(2))
        guard let request = fields["id"].flatMap({ UInt32($0, radix: 16) }),
              let state = fields["state"].flatMap(State.init(rawValue:)),
              let seconds = fields["seconds"].flatMap(Int.init), (60...86_400).contains(seconds),
              let card = fields["cid"].flatMap({ UInt64($0, radix: 16) }),
              let capacity = fields["bytes"].flatMap(UInt64.init),
              let used = fields["used"].flatMap(UInt64.init), used <= capacity,
              let saved = fields["saved"].flatMap(UInt64.init), saved <= StreamWire.maxCardSampleBoundary,
              let mounted = fields["mounted"], mounted == "0" || mounted == "1",
              let ticket = fields["ticket"].flatMap({ UInt32($0, radix: 16) }),
              let result = fields["result"], result.utf8.count <= 24 else { return nil }
        self.request = request
        self.state = state
        self.seconds = seconds
        self.cardID = card
        self.capacity = capacity
        self.saved = saved
        self.mounted = mounted == "1"
        if self.mounted && card != 0 && capacity > 0 {
            if let space = fields["space"] {
                let free = fields["free"].flatMap(UInt64.init)
                freeBytes = space == "1" && free == capacity - used ? free : nil
            } else {
                freeBytes = capacity - used
            }
        } else {
            freeBytes = nil
        }
        self.ticket = ticket
        self.result = result
        multipleRuns = fields["multi"] == "1"
        clockSet = fields["clock"] == "1"
    }
}
