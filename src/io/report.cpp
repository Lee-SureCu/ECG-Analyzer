#include "ecg/io.hpp"

#include <iomanip>
#include <limits>
#include <locale>
#include <ostream>
#include <stdexcept>
#include <string_view>

namespace ecg::io {
namespace {

void json_string(std::ostream& out, std::string_view value) {
    constexpr std::string_view hex = "0123456789abcdef";
    out << '"';
    for (unsigned char character : value) {
        if (character == '"' || character == '\\') {
            out << '\\' << static_cast<char>(character);
        } else if (character < 0x20) {
            out << "\\u00" << hex[character / 16] << hex[character % 16];
        } else {
            out << static_cast<char>(character);
        }
    }
    out << '"';
}

void json_number(std::ostream& out, std::optional<double> value) {
    if (value) {
        out << *value;
    } else {
        out << "null";
    }
}

std::string_view quality_name(Quality quality) {
    switch (quality) {
        case Quality::usable: return "usable";
        case Quality::flatline: return "flatline";
        case Quality::excessive_amplitude: return "excessive_amplitude";
        case Quality::missing_sample: return "missing_sample";
        case Quality::gap: return "gap";
        case Quality::unavailable: return "unavailable";
    }
    throw std::logic_error("unknown quality state");
}

void write_summary(std::ostream& out, const AnalysisResult& result) {
    SampleIndex total = 0;
    SampleIndex usable = 0;
    for (const auto& interval : result.quality) {
        const auto size = interval.end_sample - interval.first_sample;
        total += size;
        if (interval.quality == Quality::usable) {
            usable += size;
        }
    }
    double heart_rate_sum = 0;
    std::size_t heart_rate_count = 0;
    for (const auto& beat : result.beats) {
        if (beat.heart_rate_bpm) {
            heart_rate_sum += *beat.heart_rate_bpm;
            ++heart_rate_count;
        }
    }

    out << "{\"beat_count\": " << result.beats.size()
        << ", \"timeline_samples\": " << total << ", \"usable_samples\": " << usable
        << ", \"usable_fraction\": ";
    json_number(out, total ? std::optional{static_cast<double>(usable) / static_cast<double>(total)} : std::nullopt);
    out << ", \"mean_heart_rate_bpm\": ";
    json_number(out, heart_rate_count ? std::optional{heart_rate_sum / static_cast<double>(heart_rate_count)} : std::nullopt);
    out << '}';
}

void write_quality_config(std::ostream& out, const AnalyzerConfig& config) {
    out << "{\"flatline_range_mv\": " << config.flatline_range_mv
        << ", \"amplitude_limit_mv\": " << config.amplitude_limit_mv << '}';
}

void write_beats(std::ostream& out, double sample_rate_hz, std::span<const Beat> beats) {
    out << '[';
    const char* separator = "\n";
    for (const auto& beat : beats) {
        out << separator << "    {\"sample\": " << beat.sample << ", \"time_seconds\": "
            << static_cast<double>(beat.sample) / sample_rate_hz << ", \"rr_seconds\": ";
        json_number(out, beat.rr_seconds);
        out << ", \"heart_rate_bpm\": ";
        json_number(out, beat.heart_rate_bpm);
        if (!beat.supporting_leads.empty()) {
            out << ", \"supporting_leads\": [";
            const char* comma = "";
            for (const auto lead : beat.supporting_leads) {
                out << comma << lead;
                comma = ", ";
            }
            out << ']';
        }
        out << '}';
        separator = ",\n";
    }
    out << (beats.empty() ? "" : "\n  ") << ']';
}

void write_quality(std::ostream& out, std::span<const QualityInterval> quality, std::string_view indent) {
    out << '[';
    const char* separator = "\n";
    for (const auto& interval : quality) {
        out << separator << indent << "  {\"first_sample\": " << interval.first_sample
            << ", \"end_sample\": " << interval.end_sample << ", \"status\": ";
        json_string(out, quality_name(interval.quality));
        out << '}';
        separator = ",\n";
    }
    if (!quality.empty()) {
        out << '\n' << indent;
    }
    out << ']';
}

void write_report(std::ostream& output, const AnalyzerConfig& config, const AnalysisResult& result,
                  const std::optional<Evaluation>& evaluation, std::span<const LeadAnalysis> leads) {
    std::ostream out(output.rdbuf());
    out.imbue(std::locale::classic());
    out << std::setprecision(std::numeric_limits<double>::max_digits10);
    out << "{\n  \"schema_version\": " << (leads.empty() ? 1 : 2) << ",\n  \"algorithm_version\": ";
    json_string(out, algorithm_version);
    if (leads.empty()) {
        out << ",\n  \"lead\": ";
        json_string(out, config.lead);
        out << ",\n  \"sample_rate_hz\": " << config.sample_rate_hz << ",\n  \"quality_config\": ";
        write_quality_config(out, config);
    } else {
        out << ",\n  \"sample_rate_hz\": " << config.sample_rate_hz << ",\n  \"fusion\": {\"version\": ";
        json_string(out, fusion_version);
        out << ", \"match_window_ms\": " << fusion_match_window_ms
            << ", \"refractory_ms\": " << fusion_refractory_ms << "},\n  \"leads\": [";
        const char* separator = "\n";
        for (const auto& lead : leads) {
            out << separator << "    {\"name\": ";
            json_string(out, lead.config.lead);
            out << ", \"quality_config\": ";
            write_quality_config(out, lead.config);
            out << ", \"summary\": ";
            write_summary(out, lead.analysis);
            out << ", \"quality\": ";
            write_quality(out, lead.analysis.quality, "    ");
            out << '}';
            separator = ",\n";
        }
        out << "\n  ]";
    }
    out << ",\n  \"summary\": ";
    write_summary(out, result);
    out << ",\n  \"beats\": ";
    write_beats(out, config.sample_rate_hz, result.beats);
    out << ",\n  \"quality\": ";
    write_quality(out, result.quality, "  ");
    if (evaluation) {
        const auto& metrics = *evaluation;
        out << ",\n  \"evaluation\": {\"tolerance_ms\": " << metrics.tolerance_ms
            << ", \"true_positives\": " << metrics.true_positives
            << ", \"false_positives\": " << metrics.false_positives
            << ", \"false_negatives\": " << metrics.false_negatives << ", \"sensitivity\": ";
        json_number(out, metrics.sensitivity);
        out << ", \"positive_predictivity\": ";
        json_number(out, metrics.positive_predictivity);
        out << ", \"mean_absolute_error_ms\": ";
        json_number(out, metrics.mean_absolute_error_ms);
        out << '}';
    }
    out << "\n}\n" << std::flush;
    if (!out) {
        throw std::runtime_error("failed to write JSON report");
    }
}

}  // namespace

void write_json(std::ostream& output, const AnalyzerConfig& config, const AnalysisResult& result,
                const std::optional<Evaluation>& evaluation) {
    write_report(output, config, result, evaluation, {});
}

void write_multilead_json(std::ostream& output, std::span<const LeadAnalysis> leads, const AnalysisResult& result,
                          const std::optional<Evaluation>& evaluation) {
    if (leads.size() < 2) {
        throw std::invalid_argument("multi-lead report requires at least two leads");
    }
    write_report(output, leads.front().config, result, evaluation, leads);
}

}  // namespace ecg::io
