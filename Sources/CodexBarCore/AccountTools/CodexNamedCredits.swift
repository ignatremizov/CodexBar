import Foundation

/// Bounded, account-free credit metadata stored inside the identity-bound named quota.
/// No redemption IDs, raw responses, event histories, credentials, or monetary conversions.
public struct CodexNamedCredits: Codable, Equatable, Sendable {
    public var usageBalance: Double?
    public var usageAvailable: Bool?
    public var unlimited: Bool?
    public var balanceIsWorkspace: Bool
    public var resetAvailableCount: Int?
    public var resetValidUntil: Date?
    public var checkedAt: Date
    public var balanceLookupFailed: Bool
    public var resetLookupFailed: Bool

    public init(
        usageBalance: Double? = nil,
        usageAvailable: Bool? = nil,
        unlimited: Bool? = nil,
        balanceIsWorkspace: Bool = false,
        resetAvailableCount: Int? = nil,
        resetValidUntil: Date? = nil,
        checkedAt: Date,
        balanceLookupFailed: Bool = false,
        resetLookupFailed: Bool = false)
    {
        self.usageBalance = Self.validBalance(usageBalance)
        self.usageAvailable = usageAvailable
        self.unlimited = unlimited
        self.balanceIsWorkspace = balanceIsWorkspace
        self.resetAvailableCount = resetAvailableCount.flatMap { (0...10000).contains($0) ? $0 : nil }
        self.resetValidUntil = resetValidUntil
        self.checkedAt = checkedAt
        self.balanceLookupFailed = balanceLookupFailed
        self.resetLookupFailed = resetLookupFailed
    }

    public func availableResets(at date: Date) -> Int? {
        // A compact count cannot subtract individual expired credits. Require a fresh check instead.
        if let resetValidUntil, resetValidUntil <= date { return nil }
        return self.resetAvailableCount.flatMap { (0...10000).contains($0) ? $0 : nil }
    }

    static func validBalance(_ value: Double?) -> Double? {
        value.flatMap { $0.isFinite && $0 >= 0 && $0 <= 1e15 ? $0 : nil }
    }

    static func read(
        response: CodexUsageResponse,
        credentials: CodexOAuthCredentials,
        quota: CodexNamedQuota,
        account: CodexNamedAccount,
        transport: any ProviderHTTPTransport) async throws -> Self
    {
        let now = quota.fetchedAt
        let environment = ["CODEX_HOME": account.fileURL.deletingLastPathComponent().path]
        guard response.accountId == nil || response.accountId == credentials.accountId,
              CodexNamedAccountDiscovery.stillMatches(account) else { throw CodexNamedAccountError.changed }
        var result = Self(
            usageBalance: response.credits?.balance,
            usageAvailable: response.credits?.hasCredits,
            unlimited: response.credits?.unlimited,
            checkedAt: now)
        // The ordinary usage response may already include a balance. Extra GETs are
        // useful only once a real session/weekly lane is exhausted, never merely on popup open.
        guard quota.hasExhaustedMainQuota else { return result }
        if result.usageAvailable == true, result.unlimited != true, result.usageBalance == nil,
           let accountID = response.accountId, accountID == credentials.accountId
        {
            do {
                let balance = try await CodexOAuthUsageFetcher.fetchWorkspaceRemainingBalance(
                    accessToken: credentials.accessToken,
                    accountId: accountID,
                    env: environment,
                    timeout: 4,
                    session: transport)
                result.usageBalance = Self.validBalance(balance.balance)
                result.balanceIsWorkspace = result.usageBalance != nil
                result.balanceLookupFailed = result.usageBalance == nil
            } catch {
                if error is CancellationError || Task.isCancelled { throw CancellationError() }
                result.balanceLookupFailed = true
            }
        }
        try Task.checkCancellation()
        guard CodexNamedAccountDiscovery.stillMatches(account) else { throw CodexNamedAccountError.changed }
        do {
            let snapshot = try await CodexOAuthUsageFetcher.fetchRateLimitResetCredits(
                accessToken: credentials.accessToken,
                accountId: credentials.accountId,
                env: environment,
                timeout: 4,
                session: transport)
            guard snapshot.credits.count <= 10000,
                  snapshot.availableCount == 0 || !snapshot.credits.isEmpty
            else { throw CodexOAuthFetchError.invalidResponse }
            let inventory = snapshot.availableInventory(at: now)
            result.resetAvailableCount = inventory.count
            result.resetValidUntil = inventory.nextExpiringCredit?.expiresAt
        } catch {
            if error is CancellationError || Task.isCancelled { throw CancellationError() }
            result.resetLookupFailed = true
        }
        try Task.checkCancellation()
        guard CodexNamedAccountDiscovery.stillMatches(account) else { throw CodexNamedAccountError.changed }
        return result
    }
}
