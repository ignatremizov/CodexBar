// Standalone synthetic work only: no CodexBarCore, providers, credentials, or network.
import Dispatch
import Foundation

@main
enum DispatchPrioritySmoke {
    static func main() async {
        for _ in 0..<3 {
            await Task.detached(priority: .high) {
                await withCheckedContinuation { continuation in
                    DispatchQueue.global(qos: .userInitiated).async {
                        continuation.resume()
                    }
                }
            }.value
        }
        print("dispatch work completed")
    }
}
