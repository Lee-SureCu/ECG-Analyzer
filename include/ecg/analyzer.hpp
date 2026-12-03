#pragma once

#include <cstdint>
#include <memory>
#include <optional>
#include <span>
#include <string>
#include <vector>

namespace ecg {

using SampleIndex = std::uint64_t;

inline constexpr char algorithm_version[] = "adaptive-energy-qrs/1";

struct AnalyzerConfig {
    double sample_rate_hz;
    std::string lead;
    double flatline_range_mv = 0.02;
    double amplitude_limit_mv = 8.0;
};

struct SampleBlock {
    SampleIndex first_sample;
    std::span<const float> samples_mv;
};

struct Beat {
    SampleIndex sample;
    std::optional<double> rr_seconds;
    std::optional<double> heart_rate_bpm;
    std::vector<std::size_t> supporting_leads{};
};

enum class Quality { usable, flatline, excessive_amplitude, missing_sample, gap, unavailable };

struct QualityInterval {
    SampleIndex first_sample;
    SampleIndex end_sample;  // Exclusive.
    Quality quality;
};

struct AnalysisResult {
    std::vector<Beat> beats;
    std::vector<QualityInterval> quality;
};

class Analyzer {
public:
    explicit Analyzer(AnalyzerConfig config);
    ~Analyzer();

    Analyzer(const Analyzer&) = delete;
    Analyzer& operator=(const Analyzer&) = delete;

    // Blocks must be ordered and nonoverlapping. The span is borrowed for this call.
    // Nonfinite samples represent missing signal. Empty blocks are ignored.
    [[nodiscard]] AnalysisResult process(SampleBlock block);

    // Flushes buffered samples. Subsequent calls to finish return an empty result.
    [[nodiscard]] AnalysisResult finish();

private:
    struct State;
    std::unique_ptr<State> state_;
};

}  // namespace ecg
