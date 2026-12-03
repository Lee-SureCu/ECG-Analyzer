#include "ecg/analyzer.hpp"
#include "../dsp/qrs_detector.hpp"

#include <algorithm>
#include <cmath>
#include <limits>
#include <stdexcept>
#include <utility>

namespace ecg {
namespace {

AnalyzerConfig checked(AnalyzerConfig config) {
    if (!std::isfinite(config.sample_rate_hz) || config.sample_rate_hz < 100 || config.sample_rate_hz > 2000) {
        throw std::invalid_argument("sample rate must be between 100 and 2000 Hz");
    }
    if (config.lead.empty()) {
        throw std::invalid_argument("lead name must not be empty");
    }
    if (!std::isfinite(config.flatline_range_mv) || config.flatline_range_mv <= 0 ||
        !std::isfinite(config.amplitude_limit_mv) || config.amplitude_limit_mv <= config.flatline_range_mv) {
        throw std::invalid_argument("invalid signal quality thresholds");
    }
    return config;
}

}  // namespace

struct Analyzer::State {
    explicit State(AnalyzerConfig settings)
        : config(std::move(settings)), detector(config.sample_rate_hz),
          window_size(static_cast<std::size_t>(std::lround(config.sample_rate_hz))) {
        window.reserve(window_size);
    }

    void reset_segment() {
        detector.reset();
        previous_beat.reset();
    }

    void flush_window(AnalysisResult& output) {
        if (window.empty()) {
            return;
        }
        const auto [low, high] = std::minmax_element(window.begin(), window.end());
        Quality quality = Quality::usable;
        if (std::max(std::abs(*low), std::abs(*high)) > config.amplitude_limit_mv) {
            quality = Quality::excessive_amplitude;
        } else if (static_cast<double>(*high) - *low < config.flatline_range_mv) {
            quality = Quality::flatline;
        }
        output.quality.push_back({window_start, window_start + window.size(), quality});

        if (quality == Quality::usable) {
            for (std::size_t i = 0; i < window.size(); ++i) {
                const auto sample = detector.push(window_start + i, window[i]);
                if (sample) {
                    Beat beat{*sample, std::nullopt, std::nullopt};
                    if (previous_beat) {
                        beat.rr_seconds = static_cast<double>(*sample - *previous_beat) / config.sample_rate_hz;
                        beat.heart_rate_bpm = 60.0 / *beat.rr_seconds;
                    }
                    output.beats.push_back(beat);
                    previous_beat = sample;
                }
            }
        } else {
            reset_segment();
        }
        window.clear();
    }

    void flush_missing(SampleIndex end, AnalysisResult& output) {
        if (missing_start) {
            output.quality.push_back({*missing_start, end, Quality::missing_sample});
            missing_start.reset();
        }
    }

    AnalyzerConfig config;
    dsp::QrsDetector detector;
    std::size_t window_size;
    std::vector<float> window;
    SampleIndex window_start = 0;
    std::optional<SampleIndex> expected;
    std::optional<SampleIndex> missing_start;
    std::optional<SampleIndex> previous_beat;
    bool finished = false;
};

Analyzer::Analyzer(AnalyzerConfig config) : state_(std::make_unique<State>(checked(std::move(config)))) {}
Analyzer::~Analyzer() = default;

AnalysisResult Analyzer::process(SampleBlock block) {
    auto& state = *state_;
    if (state.finished) {
        throw std::logic_error("processing after finish");
    }
    AnalysisResult output;
    if (block.samples_mv.empty()) {
        return output;
    }
    if (block.samples_mv.size() > std::numeric_limits<SampleIndex>::max() - block.first_sample) {
        throw std::invalid_argument("sample range exceeds the index limit");
    }
    if (state.expected && block.first_sample < *state.expected) {
        throw std::invalid_argument("sample blocks overlap or are out of order");
    }
    if (state.expected && block.first_sample > *state.expected) {
        state.flush_window(output);
        state.flush_missing(*state.expected, output);
        output.quality.push_back({*state.expected, block.first_sample, Quality::gap});
        state.reset_segment();
    }

    auto sample = block.first_sample;
    for (float mv : block.samples_mv) {
        if (std::isfinite(mv)) {
            state.flush_missing(sample, output);
            if (state.window.empty()) {
                state.window_start = sample;
            }
            state.window.push_back(mv);
            if (state.window.size() == state.window_size) {
                state.flush_window(output);
            }
        } else if (!state.missing_start) {
            state.flush_window(output);
            state.reset_segment();
            state.missing_start = sample;
        }
        ++sample;
    }
    state.expected = sample;
    return output;
}

AnalysisResult Analyzer::finish() {
    auto& state = *state_;
    AnalysisResult output;
    if (!state.finished) {
        state.flush_window(output);
        if (state.expected) {
            state.flush_missing(*state.expected, output);
        }
        state.finished = true;
    }
    return output;
}

}  // namespace ecg
