import Foundation

nonisolated struct CleaningMCP {
    private let store: StreamProjectStore
    private let url: URL
    private let grant: CleaningMCPGrant
    private let hash: String
    private let review: ProjectReview
    private let clock: () -> Date
    private var initialized = false
    private var ready = false

    init(grant url: URL, clock: @escaping () -> Date = { .now }) throws {
        let root = url.deletingLastPathComponent().deletingLastPathComponent()
        let store = try StreamProjectStore(opening: root)
        let (grant, hash) = try CleaningMCPGrant.load(url, in: store, now: clock())
        for entry in grant.scope.values {
            let run = try store.openRun(entry.proof.run)
            try entry.proof.verify(.init(store: store, run: run))
        }
        self.store = store
        self.url = url
        self.grant = grant
        self.hash = hash
        self.clock = clock
        review = try ProjectReview(store: store, approved: grant.scope.keys.sorted { $0.uuidString < $1.uuidString },
                                   ranges: grant.scope.compactMapValues(\.range))
    }

    private var operations: [ReviewRequest.Operation] {
        ReviewRequest.Operation.allCases.filter {
            $0 != .draft_jobs && ($0 != .waveform_image || grant.images)
        }
    }

    private func checkGrant() throws {
        guard try CleaningMCPGrant.load(url, in: store, now: clock()).1 == hash else { throw ReviewWorkerError.stale }
    }

    mutating func handle(_ data: Data) -> Data? {
        func response(_ id: Any, _ key: String, _ result: Any) -> Data? {
            try? JSONSerialization.data(withJSONObject: ["jsonrpc": "2.0", "id": id, key: result])
        }
        func error(_ id: Any, _ code: Int, _ message: String) -> Data? {
            response(id, "error", ["code": code, "message": message])
        }
        guard data.count <= 65_536, let decoded = try? JSONSerialization.jsonObject(with: data) else {
            return error(NSNull(), -32700, "Invalid JSON.")
        }
        guard let request = decoded as? [String: Any], request["jsonrpc"] as? String == "2.0",
              let method = request["method"] as? String else {
            return error(NSNull(), -32600, "Invalid request.")
        }
        let id = request["id"]
        if let id, !(id is String || id is NSNumber || id is NSNull) { return error(NSNull(), -32600, "Invalid request ID.") }
        if method == "notifications/initialized", id == nil, initialized {
            ready = true
            return nil
        }
        guard let id else { return nil }
        let params = request["params"] as? [String: Any] ?? [:]
        if method == "initialize" {
            guard !initialized, let offered = params["protocolVersion"] as? String else { return error(id, -32602, "Missing protocol version.") }
            initialized = true
            let version = ["2024-11-05", "2025-03-26", "2025-06-18", "2025-11-25"].contains(offered) ? offered : "2025-11-25"
            return response(id, "result", ["protocolVersion": version, "capabilities": ["tools": [:]],
                "serverInfo": ["name": "signal-bench", "version": "1.0"]])
        }
        if method == "ping" { return response(id, "result", [:]) }
        guard ready else { return error(id, -32002, "Initialize the connection first.") }
        do {
            try checkGrant()
            switch method {
            case "tools/list":
                let tools = operations.compactMap { operation -> [String: Any]? in
                    guard var tool = LMStudioClient.schema(operation)["function"] as? [String: Any] else { return nil }
                    tool["inputSchema"] = tool.removeValue(forKey: "parameters")
                    return tool
                }
                let draft: [String: Any] = ["name": "draft_cleaning", "description": "Return a read-only recipe draft for a granted whole run. Import its JSON in Clean Project to preview it.",
                    "inputSchema": ["type": "object", "additionalProperties": false, "required": ["run"],
                        "properties": ["run": ["type": "string"], "drift": ["type": "boolean"], "notch60": ["type": "boolean"],
                                       "notch120": ["type": "boolean"], "finding": ["type": "string", "maxLength": 500]]]]
                return response(id, "result", ["tools": tools + [draft]])
            case "tools/call":
                guard let name = params["name"] as? String,
                      params["arguments"] == nil || params["arguments"] is [String: Any] else {
                    return error(id, -32602, "Specify a tool and valid arguments.")
                }
                let result = try call(name, arguments: params["arguments"] as? [String: Any] ?? [:])
                try checkGrant()
                return response(id, "result", ["content": result])
            default:
                return error(id, -32601, "Unknown method.")
            }
        } catch {
            if method == "tools/call" {
                return response(id, "result", ["isError": true, "content": [["type": "text", "text": ProjectReview.message(error)]]])
            }
            return response(id, "error", ["code": -32000, "message": ProjectReview.message(error)])
        }
    }

    private func call(_ name: String, arguments: [String: Any]) throws -> [[String: String]] {
        let value: any Encodable
        var png: Data?
        if name == "draft_cleaning" {
            try ReviewRequest.keys(arguments, allowed: ["run", "drift", "notch60", "notch120", "finding"], required: ["run"])
            struct Request: Decodable {
                let run: UUID
                let drift: Bool?
                let notch60: Bool?
                let notch120: Bool?
                let finding: String?
            }
            let request = try StreamFiles.decoder.decode(Request.self, from: JSONSerialization.data(withJSONObject: arguments))
            guard let scope = grant.scope[request.run], scope.range == nil else {
                throw ReviewWorkerError.invalid("A draft requires a granted whole run.")
            }
            let settings = ReviewWorkerSettings(drift: request.drift, notch60: request.notch60, notch120: request.notch120)
            let draft = CleaningDraft(project: grant.project, run: request.run, settings: settings,
                                      finding: request.finding, input: scope.proof)
            try scope.proof.verify(.init(store: store, run: store.openRun(request.run)))
            guard draft.valid else { throw ReviewWorkerError.limit }
            value = draft
        } else {
            guard let operation = ReviewRequest.Operation(rawValue: name), operations.contains(operation) else {
                throw ReviewWorkerError.invalid("This tool is outside the granted scope.")
            }
            let request = try ReviewRequest.decode(JSONSerialization.data(withJSONObject: arguments), operation: operation)
            value = try review.execute(request) { kind, item in
                if kind == "waveform_image", let image = item as? Data { png = image }
            }
        }
        let data = try StreamFiles.encoder.encode(value)
        guard data.count <= 65_536 else { throw ReviewWorkerError.limit }
        var content = [["type": "text", "text": String(decoding: data, as: UTF8.self)]]
        if let png { content.append(["type": "image", "mimeType": "image/png", "data": png.base64EncodedString()]) }
        return content
    }
}
