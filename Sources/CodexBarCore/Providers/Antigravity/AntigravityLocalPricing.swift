import Foundation

/// API-equivalent value of measured generation tokens, never an Antigravity bill.
/// Prices come from the existing public catalog; unknown models/token classes stay unknown.
struct AntigravityLocalPricing {
    let catalog: ModelsDevCatalog

    struct Tokens {
        let input: Int
        let cached: Int
        let cacheWrite: Int
        let output: Int
    }

    static func modelFamily(_ raw: String, label: String? = nil) -> String {
        let trimmed = raw.trimmingCharacters(in: .whitespacesAndNewlines)
        var model = trimmed.lowercased()
        guard ["gemini-", "claude-", "gpt-"].contains(where: model.hasPrefix) else {
            return trimmed.isEmpty ? "unknown" : trimmed
        }
        if ["gemini-default", "gemini-pro-default", "gemini-flash-default"].contains(model), let label {
            let candidate = label.lowercased()
                .replacingOccurrences(of: #"\s*\([^)]*\)\s*$"#, with: "", options: .regularExpression)
                .replacingOccurrences(of: " ", with: "-")
            if candidate
                .range(of: #"^gemini-\d+(\.\d+)?-(pro|flash|flash-lite)$"#, options: .regularExpression) != nil
            {
                model = candidate
            }
        }
        if model.hasPrefix("gemini-") {
            model = model.replacingOccurrences(
                of: #"(?:-(?:tiered|low|medium|high|xhigh|max))+$"#, with: "", options: .regularExpression)
        }
        return model.isEmpty ? "unknown" : model
    }

    func cost(model: String, tokens: Tokens, at: Date) -> Double? {
        let provider: String
        if model.hasPrefix("gemini-") {
            provider = "google"
        } else if model.hasPrefix("claude-") {
            provider = "anthropic"
        } else if model.hasPrefix("gpt-") {
            provider = "openai"
        } else {
            return nil
        }
        // Do not assign an invented rate to a placeholder or a merely similar model.
        guard self.catalog.pricing(providerID: provider, modelID: model, exactModelID: true) != nil else { return nil }
        // OpenAI's legacy estimator expects cache-inclusive input, unlike the other providers.
        let pricedInput: Int
        if provider == "openai" {
            guard let total = CheckedSum.integers([tokens.input, tokens.cached, tokens.cacheWrite]) else { return nil }
            pricedInput = total
        } else { pricedInput = tokens.input }
        let cost = CostUsagePricing.providerCostUSD(
            providerID: provider,
            model: model,
            inputTokens: pricedInput,
            cachedInputTokens: tokens.cached,
            cacheWriteInputTokens: tokens.cacheWrite,
            outputTokens: tokens.output,
            pricingDate: at,
            catalog: self.catalog,
            customPricing: .empty)
        return cost.flatMap { $0.isFinite && $0 >= 0 ? $0 : nil }
    }
}
