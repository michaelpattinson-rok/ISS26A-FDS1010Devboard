import Darwin
import Foundation

@main
enum SignalBenchMCPMain {
    static func main() {
        do {
            let arguments = CommandLine.arguments
            guard arguments.count == 3, arguments[1] == "--grant" else {
                throw ReviewWorkerError.invalid("Usage: signal-bench-mcp --grant PATH")
            }
            var server = try CleaningMCP(grant: URL(fileURLWithPath: arguments[2]).standardizedFileURL)
            var line = Data()
            var tooLarge = false
            var buffer = [UInt8](repeating: 0, count: 4096)
            while true {
                let count = buffer.withUnsafeMutableBytes { Darwin.read(STDIN_FILENO, $0.baseAddress, $0.count) }
                if count == 0 { break }
                if count < 0 {
                    if errno == EINTR { continue }
                    throw StreamFiles.posix()
                }
                for byte in buffer.prefix(count) {
                    if byte == 10 {
                        if let response = server.handle(tooLarge ? Data() : line) {
                            try FileHandle.standardOutput.write(contentsOf: response + Data([10]))
                        }
                        tooLarge = false
                        line.removeAll(keepingCapacity: true)
                    } else if !tooLarge {
                        if line.count == 65_536 { tooLarge = true }
                        else { line.append(byte) }
                    }
                }
            }
        } catch {
            try? FileHandle.standardError.write(contentsOf: Data((error.localizedDescription + "\n").utf8))
            exit(1)
        }
    }
}
