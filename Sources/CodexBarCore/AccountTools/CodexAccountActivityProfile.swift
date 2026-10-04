import Crypto
import Foundation

public enum CodexAccountActivityProfile {
    /// Port of the recovered Linux probe's `login/src/auth_profile.rs` contract.
    /// Rust's `std::env::consts::OS` is `macos`, not `darwin`, on Intel and Apple Silicon.
    /// The final component is the immutable, absolute selected-file path (not its realpath).
    /// Keep `operatingSystem` injectable for cross-platform golden vectors.
    public static func opaqueID(authFile: URL, operatingSystem: String = "macos") throws -> String {
        guard authFile.isFileURL, authFile.path.hasPrefix("/"), !authFile.path.utf8.contains(0) else {
            throw CodexAccountActivityError.invalidRequest
        }
        var hash = SHA256()
        for part in ["codex-auth-profile-v1", operatingSystem, "selected", "file", authFile.path] {
            let bytes = Data(part.utf8)
            var length = UInt64(bytes.count).littleEndian
            withUnsafeBytes(of: &length) { hash.update(data: Data($0)) }
            hash.update(data: bytes)
        }
        return hash.finalize().map { String(format: "%02x", $0) }.joined()
    }
}
