#pragma once

#include "ecg/evaluation.hpp"
#include "ecg/multilead.hpp"

#include <filesystem>
#include <iosfwd>

namespace ecg::io {

struct InputBlock {
    SampleIndex first_sample;
    std::vector<float> samples_mv;
};

class InputSource {
public:
    virtual ~InputSource() = default;
    [[nodiscard]] virtual const AnalyzerConfig& config() const noexcept = 0;
    [[nodiscard]] virtual std::optional<InputBlock> read(std::size_t max_samples) = 0;
};

struct MultiLeadBlock {
    SampleIndex first_sample;
    std::vector<std::vector<float>> samples_mv;
};

class MultiLeadInputSource {
public:
    virtual ~MultiLeadInputSource() = default;
    [[nodiscard]] virtual std::span<const AnalyzerConfig> configs() const noexcept = 0;
    [[nodiscard]] virtual std::optional<MultiLeadBlock> read(std::size_t max_samples) = 0;
};

[[nodiscard]] std::unique_ptr<InputSource> open_csv(const std::filesystem::path& path, AnalyzerConfig config);
[[nodiscard]] std::unique_ptr<MultiLeadInputSource> open_csv_leads(const std::filesystem::path& path,
                                                                double rate, std::span<const std::string> leads);
[[nodiscard]] std::unique_ptr<InputSource> open_wfdb(const std::filesystem::path& header, std::size_t lead);
[[nodiscard]] std::vector<SampleIndex> read_wfdb_beats(const std::filesystem::path& annotations);

void write_json(std::ostream& output, const AnalyzerConfig& config, const AnalysisResult& result,
                const std::optional<Evaluation>& evaluation = std::nullopt);
void write_multilead_json(std::ostream& output, std::span<const LeadAnalysis> leads, const AnalysisResult& result,
                          const std::optional<Evaluation>& evaluation = std::nullopt);

}  // namespace ecg::io
