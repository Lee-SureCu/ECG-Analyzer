#pragma once

#include "ecg/analyzer.hpp"

namespace ecg {

struct Evaluation {
    double tolerance_ms;
    std::size_t true_positives;
    std::size_t false_positives;
    std::size_t false_negatives;
    std::optional<double> sensitivity;
    std::optional<double> positive_predictivity;
    std::optional<double> mean_absolute_error_ms;
};

// Time-ordered one-to-one matching. Both inputs must be sorted by sample index.
[[nodiscard]] Evaluation evaluate(std::span<const Beat> detected, std::span<const SampleIndex> reference,
                                  double sample_rate_hz, double tolerance_ms);

}  // namespace ecg
