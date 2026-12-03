#include "ecg/evaluation.hpp"

#include <algorithm>
#include <cmath>
#include <stdexcept>

namespace ecg {

Evaluation evaluate(std::span<const Beat> detected, std::span<const SampleIndex> reference,
                    double sample_rate_hz, double tolerance_ms) {
    if (!std::isfinite(sample_rate_hz) || sample_rate_hz <= 0 ||
        !std::isfinite(tolerance_ms) || tolerance_ms < 0) {
        throw std::invalid_argument("invalid matching rate or tolerance");
    }
    if (!std::ranges::is_sorted(detected, {}, &Beat::sample) || !std::ranges::is_sorted(reference)) {
        throw std::invalid_argument("beat samples must be sorted");
    }

    const double tolerance_samples = (sample_rate_hz / 1000.0) * tolerance_ms;
    std::size_t d = 0;
    std::size_t r = 0;
    std::size_t matched = 0;
    double error_samples = 0;
    while (d < detected.size() && r < reference.size()) {
        const SampleIndex observed = detected[d].sample;
        const SampleIndex expected = reference[r];
        const auto delta = static_cast<double>(std::max(observed, expected) - std::min(observed, expected));
        if (delta <= tolerance_samples) {
            ++matched;
            error_samples += delta;
            ++d;
            ++r;
        } else if (observed < expected) {
            ++d;
        } else {
            ++r;
        }
    }

    Evaluation result{tolerance_ms, matched, detected.size() - matched, reference.size() - matched, {}, {}, {}};
    if (!reference.empty()) {
        result.sensitivity = static_cast<double>(matched) / static_cast<double>(reference.size());
    }
    if (!detected.empty()) {
        result.positive_predictivity = static_cast<double>(matched) / static_cast<double>(detected.size());
    }
    if (matched) {
        result.mean_absolute_error_ms = (error_samples / static_cast<double>(matched)) / sample_rate_hz * 1000.0;
    }
    return result;
}

}  // namespace ecg
