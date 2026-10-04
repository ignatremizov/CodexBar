#if os(macOS)
import Darwin
import Foundation

struct CodexAccountActivityWorkspace {
    let directory: URL
    let codexHome: URL
    let environment: [String: String]

    static let arguments: [String] = {
        var arguments = ["-s", "read-only", "-a", "never"]
        for setting in [
            "forced_login_method=\"chatgpt\"",
            "cli_auth_credentials_store=\"file\"",
            "analytics.enabled=false",
            "feedback.enabled=false",
            "history.persistence=\"none\"",
            "features.plugins=false",
            "features.hooks=false",
            "features.apps=false",
            "features.memories=false",
            "features.code_mode_host=false",
            "features.skip_host_skill_discovery=true",
            "skills.bundled.enabled=false",
        ] {
            arguments += ["-c", setting]
        }
        return arguments + ["app-server", "--stdio"]
    }()

    init(root: URL, environment: [String: String], authFile: URL) throws {
        // mkdtemp creates an exclusive 0700 directory; only our generated child is ever removed.
        // The injected root must already exist. Never discover or fall back to the user's home/temp roots.
        var template = Array(root.appendingPathComponent("codexbar-activity-XXXXXX").path.utf8CString)
        let created = template.withUnsafeMutableBufferPointer { buffer in
            buffer.baseAddress.flatMap { mkdtemp($0) }.map { String(cString: $0) }
        }
        guard let created else { throw CodexAccountActivityError.privateDirectory }
        let directory = URL(fileURLWithPath: created, isDirectory: true).resolvingSymlinksInPath()
        var childEnvironment: [String: String] = [:]
        for key in [
            "PATH",
            "LANG",
            "LC_ALL",
            "TZ",
            "HTTPS_PROXY",
            "HTTP_PROXY",
            "ALL_PROXY",
            "NO_PROXY",
            "https_proxy",
            "http_proxy",
            "all_proxy",
            "no_proxy",
            "SSL_CERT_FILE",
            "SSL_CERT_DIR",
        ] {
            if let value = environment[key], !value.utf8.contains(0) { childEnvironment[key] = value }
        }
        do {
            for key in [
                "HOME",
                "CODEX_HOME",
                "XDG_CONFIG_HOME",
                "XDG_DATA_HOME",
                "XDG_STATE_HOME",
                "XDG_CACHE_HOME",
                "XDG_RUNTIME_DIR",
                "TMPDIR",
            ] {
                let child = directory.appendingPathComponent(key.lowercased(), isDirectory: true)
                try FileManager.default.createDirectory(
                    at: child,
                    withIntermediateDirectories: false,
                    attributes: [.posixPermissions: 0o700])
                childEnvironment[key] = child.path
            }
        } catch {
            try? FileManager.default.removeItem(at: directory)
            throw CodexAccountActivityError.privateDirectory
        }
        childEnvironment["CODEX_AUTH_FILE"] = authFile.path
        childEnvironment["CODEX_INTERNAL_APP_SERVER_REMOTE_CONTROL_DISABLED"] = "1"
        self.directory = directory
        self.codexHome = directory.appendingPathComponent("codex_home", isDirectory: true)
        self.environment = childEnvironment
    }

    func remove() throws {
        try FileManager.default.removeItem(at: self.directory)
    }
}
#endif
