import Foundation

nonisolated struct CleaningDraft: Codable, Sendable {
    var version = 1
    let project: UUID
    let run: UUID
    let settings: ReviewWorkerSettings
    let finding: String?
    let input: ProjectJob.Input

    var valid: Bool {
        version == 1 && input.run == run && input.selection.valid && ProfileDigest.valid(input.source) &&
        settings.maskGlitches != true && settings.maskNoise != true && settings.height == nil &&
        (finding?.utf8.count ?? 0) <= 2_000
    }
}

nonisolated struct CleaningMCPGrant: Codable, Sendable {
    static let directory = "agent-grants"
    var version = 1
    let project: UUID
    let id: UUID
    let expires: Date
    let scope: [UUID: Entry]
    let images: Bool

    struct Entry: Codable, Sendable {
        var range: ReviewRange? = nil
        let proof: ProjectJob.Input
    }

    static func create(_ store: StreamProjectStore, runs: [UUID], ranges: [UUID: ReviewRange] = [:],
                       images: Bool, now: Date = .now) throws -> URL {
        guard !runs.isEmpty, runs.count <= 256, Set(runs).count == runs.count,
              Set(ranges.keys).isSubset(of: Set(runs)) else { throw ReviewWorkerError.limit }
        try store.verify()
        var scope: [UUID: Entry] = [:]
        for id in runs {
            let lease = try ProjectReview.ReadLease(store.runDirectory(id))
            defer { withExtendedLifetime(lease) {} }
            let run = try store.openRun(id)
            guard run.status != .recording, run.curveSource == nil, !run.isManualDraft else { throw ReviewWorkerError.stale }
            let reader = try StreamRangeReader(store: store, run: run).prepared()
            let range = ranges[id]
            let selection = try ReviewWorker.selection(range, reader: reader)
            scope[id] = .init(range: range, proof: try ProjectJob.Input.pin(reader, selection: selection))
        }
        let grant = Self(project: store.identity.id, id: UUID(), expires: now.addingTimeInterval(3600), scope: scope, images: images)
        let folder = try StreamFiles.directory(directory, in: store.folder, create: true)
        let url = folder.appendingPathComponent(grant.id.uuidString + ".json")
        try StreamFiles.publish(grant, at: url)
        return url
    }

    static func revoke(_ store: StreamProjectStore) throws {
        try store.verify()
        let url = store.folder.appendingPathComponent(directory)
        guard try StreamFiles.isPresent(url) else { return }
        let folder = try StreamFiles.directory(directory, in: store.folder, create: false)
        for entry in try FileManager.default.contentsOfDirectory(at: folder, includingPropertiesForKeys: nil)
        where entry.pathExtension == "json" && UUID(uuidString: entry.deletingPathExtension().lastPathComponent) != nil {
            guard let bytes = try? StreamFiles.read(entry, limit: 2_097_152),
                  let grant = try? StreamFiles.decoder.decode(Self.self, from: bytes),
                  grant.project == store.identity.id, entry.lastPathComponent == grant.id.uuidString + ".json" else { continue }
            try FileManager.default.removeItem(at: entry)
        }
        try StreamFiles.sync(folder)
    }

    static func load(_ url: URL, in store: StreamProjectStore, now: Date) throws -> (Self, String) {
        try store.verify()
        let folder = try StreamFiles.directory(directory, in: store.folder, create: false)
        guard folder.standardizedFileURL.path == url.deletingLastPathComponent().standardizedFileURL.path else {
            throw ReviewWorkerError.invalid("Choose a grant created by Signal Bench.")
        }
        let data = try StreamFiles.read(url, limit: 2_097_152)
        let grant = try StreamFiles.decoder.decode(Self.self, from: data)
        guard grant.version == 1, grant.project == store.identity.id, grant.expires > now,
              grant.expires.timeIntervalSince(now) <= 3600,
              url.lastPathComponent == grant.id.uuidString + ".json",
              (1...256).contains(grant.scope.count), grant.scope.allSatisfy({ $0.key == $0.value.proof.run }) else {
            throw ReviewWorkerError.invalid("The Project grant is invalid or has expired.")
        }
        return (grant, StreamFiles.sha(data))
    }
}
