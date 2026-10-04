#if os(macOS)
import CoreFoundation
import Darwin
import Foundation

/// One disposable stdio child per read. Never connects to a daemon, logs in, or starts a turn.
/// Callers own credential eligibility and identity comparison; this client never reads auth-file contents.
public struct CodexAccountActivityClient: Sendable {
    public struct Limits: Sendable {
        public var queryTimeout: TimeInterval
        public var closeTimeout: TimeInterval
        public var terminateGrace: TimeInterval
        public var outputBytes: Int

        public init(
            queryTimeout: TimeInterval = 45,
            closeTimeout: TimeInterval = 2,
            terminateGrace: TimeInterval = 0.4,
            outputBytes: Int = 4 * 1024 * 1024)
        {
            self.queryTimeout = queryTimeout
            self.closeTimeout = closeTimeout
            self.terminateGrace = terminateGrace
            self.outputBytes = outputBytes
        }
    }

    public let limits: Limits

    public init(limits: Limits = Limits()) {
        self.limits = limits
    }

    public func fetch(
        executable: String,
        authFile: URL,
        temporaryRoot: URL,
        environment: [String: String],
        identityStillMatches: @escaping @Sendable () -> Bool) async throws -> CodexAccountActivity
    {
        try Task.checkCancellation()
        // A selected environment is not permission to let test processes open real credentials or launch a real CLI.
        guard CodexCredentialFileAccess.permits(authFile),
              CodexCredentialFileAccess.permits(temporaryRoot),
              CodexCredentialFileAccess.permits(URL(fileURLWithPath: executable))
        else { throw CodexAccountActivityError.invalidRequest }
        let fixtureScope = CodexCredentialFileAccess.fixtureScope
        let scopedIdentityCheck: @Sendable () -> Bool = {
            CodexCredentialFileAccess.withFixtureScope(fixtureScope) { identityStillMatches() }
        }
        let cancellation = CodexAccountActivityCancellation()
        return try await withTaskCancellationHandler {
            try Task.checkCancellation()
            let result: CodexAccountActivity = try await withCheckedThrowingContinuation { continuation in
                // Blocking POSIX pipe polling/reaping stays off the cooperative executor.
                DispatchQueue.global(qos: .utility).async {
                    do {
                        let session = CodexAccountActivitySession(
                            limits: self.limits,
                            cancellation: cancellation,
                            identityStillMatches: scopedIdentityCheck)
                        try continuation.resume(returning: session.run(
                            executable: executable,
                            authFile: authFile,
                            temporaryRoot: temporaryRoot,
                            environment: environment))
                    } catch {
                        continuation.resume(throwing: error)
                    }
                }
            }
            try Task.checkCancellation()
            guard identityStillMatches() else { throw CodexAccountActivityError.identityChanged }
            return result
        } onCancel: {
            cancellation.cancel()
        }
    }
}

final class CodexAccountActivityCancellation: @unchecked Sendable {
    private let lock = NSLock()
    private var cancelled = false

    func cancel() {
        self.lock.withLock { self.cancelled = true }
    }

    func check() throws {
        if self.lock.withLock({ self.cancelled }) { throw CancellationError() }
    }
}

private final class CodexAccountActivitySession {
    private struct Response<Value: Decodable>: Decodable {
        let result: Value
    }

    private struct InitializeResult: Decodable {
        let codexHome: String
    }

    private struct ServerResult: Decodable {
        struct Profile: Decodable {
            let profileOpaqueId: String
        }

        let authProfile: Profile
    }

    private let limits: CodexAccountActivityClient.Limits
    private let cancellation: CodexAccountActivityCancellation
    private let identityStillMatches: @Sendable () -> Bool
    private let input = RPCChildProcessInput()
    private let stdout = Pipe()
    private let stderr = Pipe()
    private var process: SpawnedProcessGroup?
    private var buffer = Data()
    private var outputBytes = 0
    private var stdoutEnded = false
    private var stderrEnded = false
    private var deadline: UInt64 = 0

    init(
        limits: CodexAccountActivityClient.Limits,
        cancellation: CodexAccountActivityCancellation,
        identityStillMatches: @escaping @Sendable () -> Bool)
    {
        self.limits = limits
        self.cancellation = cancellation
        self.identityStillMatches = identityStillMatches
    }

    func run(
        executable: String,
        authFile: URL,
        temporaryRoot: URL,
        environment: [String: String]) throws -> CodexAccountActivity
    {
        defer { self.closePipes() }
        try self.validate(executable: executable, authFile: authFile, temporaryRoot: temporaryRoot)
        try self.checkIdentity()
        let workspace = try CodexAccountActivityWorkspace(
            root: temporaryRoot,
            environment: environment,
            authFile: authFile)
        let result: Result<CodexAccountActivity, any Error>
        do {
            try self.preparePipes()
            self.deadline = Self.deadline(after: self.limits.queryTimeout)
            try self.checkIdentity()
            do {
                self.process = try SpawnedProcessGroup.launch(
                    binary: executable,
                    arguments: CodexAccountActivityWorkspace.arguments,
                    environment: workspace.environment,
                    stdoutPipe: self.stdout,
                    stderrPipe: self.stderr,
                    stdinPipe: self.input.pipe,
                    workingDirectory: workspace.directory)
            } catch {
                throw CodexAccountActivityError.launchFailed
            }
            result = try .success(self.transaction(
                codexHome: workspace.codexHome,
                profileID: CodexAccountActivityProfile.opaqueID(authFile: authFile)))
        } catch {
            result = .failure(error)
        }

        // Even a valid result is provisional until EOF/termination, drain, reap and directory removal.
        let cleanupError = self.finishChild()
        self.closePipes()
        do {
            try workspace.remove()
        } catch {
            throw CodexAccountActivityError.cleanupFailed
        }
        try self.checkIdentity()
        if cleanupError == .cleanupFailed { throw CodexAccountActivityError.cleanupFailed }
        let activity = try result.get()
        if let cleanupError { throw cleanupError }
        return activity
    }

    private func validate(executable: String, authFile: URL, temporaryRoot: URL) throws {
        let times = [self.limits.queryTimeout, self.limits.closeTimeout, self.limits.terminateGrace]
        guard times.allSatisfy({ $0.isFinite && $0 >= 0 && $0 <= 300 }),
              self.limits.queryTimeout > 0, (1...(16 * 1024 * 1024)).contains(self.limits.outputBytes),
              executable.hasPrefix("/"), !executable.utf8.contains(0),
              authFile.isFileURL, authFile.path.hasPrefix("/"), !authFile.path.utf8.contains(0),
              temporaryRoot.isFileURL, temporaryRoot.path.hasPrefix("/"), !temporaryRoot.path.utf8.contains(0)
        else { throw CodexAccountActivityError.invalidRequest }
    }

    private func preparePipes() throws {
        for handle in [
            self.stdout.fileHandleForReading,
            self.stderr.fileHandleForReading,
            self.input.pipe.fileHandleForWriting,
        ] {
            let descriptor = handle.fileDescriptor
            let flags = fcntl(descriptor, F_GETFL)
            guard flags >= 0, fcntl(descriptor, F_SETFL, flags | O_NONBLOCK) == 0 else {
                throw CodexAccountActivityError.connectionClosed
            }
        }
    }

    private func transaction(codexHome: URL, profileID: String) throws -> CodexAccountActivity {
        try self.send([
            "id": 1,
            "method": "initialize",
            "params": ["clientInfo": ["name": "codexbar_activity", "version": "1.0"]],
        ])
        let initialized = try self.response(id: 1, as: InitializeResult.self)
        let home = initialized.codexHome
        guard home.hasPrefix("/"),
              URL(fileURLWithPath: home).standardizedFileURL.path == codexHome.standardizedFileURL.path
        else { throw CodexAccountActivityError.wrongHome }
        try self.send(["method": "initialized", "params": [:]])
        try self.send(["id": 2, "method": "server/read", "params": [:]])
        let server = try self.response(id: 2, as: ServerResult.self)
        guard server.authProfile.profileOpaqueId == profileID
        else { throw CodexAccountActivityError.wrongProfile }
        try self.send(["id": 3, "method": "account/usage/read"])
        return try self.response(id: 3, as: CodexAccountActivity.self)
    }

    private func send(_ message: [String: Any]) throws {
        try self.checkQuery()
        do {
            var data = try JSONSerialization.data(withJSONObject: message, options: [.sortedKeys])
            data.append(10)
            try self.input.write(data)
        } catch {
            throw CodexAccountActivityError.connectionClosed
        }
    }

    private func response<Value: Decodable>(id: Int, as _: Value.Type) throws -> Value {
        while true {
            try self.checkQuery()
            try self.drain()
            while let newline = self.buffer.firstIndex(of: 10) {
                let line = self.buffer.prefix(upTo: newline)
                self.buffer.removeSubrange(...newline)
                if line.allSatisfy({ [9, 13, 32].contains($0) }) { continue }
                guard let message = (try? JSONSerialization.jsonObject(with: line)) as? [String: Any] else {
                    throw CodexAccountActivityError.malformedResponse
                }
                if message["method"] != nil {
                    if message["id"] != nil { throw CodexAccountActivityError.interactiveRequest }
                    continue
                }
                guard let number = message["id"] as? NSNumber,
                      CFGetTypeID(number) != CFBooleanGetTypeID(), number.doubleValue == Double(id)
                else { continue }
                if message["error"] != nil {
                    let code = (message["error"] as? [String: Any])?["code"] as? Int
                    throw code == -32601 ?
                        CodexAccountActivityError.unsupportedBinary : CodexAccountActivityError.remoteFailure
                }
                guard message["result"] is [String: Any] else {
                    throw CodexAccountActivityError.malformedResponse
                }
                do {
                    // Decode the original bytes: a JSONSerialization round-trip could round large fractional counts.
                    return try JSONDecoder().decode(Response<Value>.self, from: line).result
                } catch {
                    throw id == 3 ?
                        CodexAccountActivityError.invalidActivity : CodexAccountActivityError.malformedResponse
                }
            }
            if self.stdoutEnded { throw CodexAccountActivityError.connectionClosed }
            usleep(10000)
        }
    }

    /// Read one chunk per stream per pass so stderr floods cannot starve cancellation or deadlines.
    private func drain() throws {
        if !self.stdoutEnded {
            let data = try self.read(self.stdout.fileHandleForReading, ended: &self.stdoutEnded)
            self.buffer.append(data)
        }
        if !self.stderrEnded {
            _ = try self.read(self.stderr.fileHandleForReading, ended: &self.stderrEnded)
        }
        guard self.outputBytes <= self.limits.outputBytes else { throw CodexAccountActivityError.outputLimit }
    }

    private func read(_ handle: FileHandle, ended: inout Bool) throws -> Data {
        var bytes = [UInt8](repeating: 0, count: 8192)
        let count = Darwin.read(handle.fileDescriptor, &bytes, bytes.count)
        if count == 0 { ended = true; return Data() }
        if count < 0 {
            if errno == EAGAIN || errno == EINTR { return Data() }
            throw CodexAccountActivityError.connectionClosed
        }
        self.outputBytes = min(self.limits.outputBytes + 1, self.outputBytes + count)
        // Once the budget is exhausted, continue draining on shutdown without retaining further output.
        guard self.outputBytes <= self.limits.outputBytes else { return Data() }
        return Data(bytes.prefix(count))
    }

    private func finishChild() -> CodexAccountActivityError? {
        self.input.close()
        guard let process else { return nil }
        let closeDeadline = Self.deadline(after: self.limits.closeTimeout)
        var failure: CodexAccountActivityError?
        while process.isRunning, DispatchTime.now().uptimeNanoseconds < closeDeadline {
            do {
                try self.cancellation.check()
                try self.drain()
                try self.validateClosingOutput()
            } catch {
                failure = error as? CodexAccountActivityError
                break
            }
            usleep(10000)
        }
        let forced = process.isRunning
        // This cleanup seam targets only the owned launch tree/group, with no output-holder discovery.
        let status = process.abortSynchronously(grace: self.limits.terminateGrace)
        let drainDeadline = Self.deadline(after: max(0.1, self.limits.terminateGrace))
        while !self.stdoutEnded || !self.stderrEnded {
            do {
                try self.drain()
                try self.validateClosingOutput()
            } catch {
                failure = failure ?? error as? CodexAccountActivityError ?? .connectionClosed
            }
            if DispatchTime.now().uptimeNanoseconds >= drainDeadline {
                failure = failure ?? .cleanupFailed
                break
            }
            if !self.stdoutEnded || !self.stderrEnded { usleep(1000) }
        }
        if status == nil || process.isRunning { return .cleanupFailed }
        if !self.buffer.allSatisfy({ [9, 10, 13, 32].contains($0) }) {
            failure = failure ?? .malformedResponse
        }
        if !forced, status != 0 { return failure ?? .connectionClosed }
        return failure
    }

    private func validateClosingOutput() throws {
        while let newline = self.buffer.firstIndex(of: 10) {
            let line = self.buffer.prefix(upTo: newline)
            self.buffer.removeSubrange(...newline)
            if line.allSatisfy({ [9, 13, 32].contains($0) }) { continue }
            guard let message = (try? JSONSerialization.jsonObject(with: line)) as? [String: Any] else {
                throw CodexAccountActivityError.malformedResponse
            }
            if message["method"] != nil, message["id"] != nil {
                throw CodexAccountActivityError.interactiveRequest
            }
        }
    }

    private func closePipes() {
        self.input.close()
        for pipe in [self.input.pipe, self.stdout, self.stderr] {
            try? pipe.fileHandleForReading.close()
            try? pipe.fileHandleForWriting.close()
        }
    }

    private func checkIdentity() throws {
        try self.cancellation.check()
        guard self.identityStillMatches() else { throw CodexAccountActivityError.identityChanged }
    }

    private func checkQuery() throws {
        try self.checkIdentity()
        guard DispatchTime.now().uptimeNanoseconds < self.deadline else {
            throw CodexAccountActivityError.timedOut
        }
    }

    private static func deadline(after seconds: TimeInterval) -> UInt64 {
        DispatchTime.now().uptimeNanoseconds + UInt64(seconds * 1_000_000_000)
    }
}
#endif
