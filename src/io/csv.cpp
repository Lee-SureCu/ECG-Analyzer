#include "ecg/io.hpp"
#include "parse.hpp"

#include <algorithm>
#include <cmath>
#include <fstream>
#include <limits>
#include <utility>

namespace ecg::io {
namespace {

void split_fields(std::string_view line, std::vector<std::string_view>& fields) {
    fields.clear();
    for (;;) {
        const auto comma = line.find(',');
        fields.push_back(detail::trim(line.substr(0, comma)));
        if (comma == std::string_view::npos) {
            return;
        }
        line.remove_prefix(comma + 1);
    }
}

float amplitude(std::string_view value, const std::string& context) {
    if (value.empty() || value == "NA" || value == "nan" || value == "NaN") {
        return std::numeric_limits<float>::quiet_NaN();
    }
    const float mv = detail::number<float>(value, context + " amplitude");
    if (!std::isfinite(mv)) {
        throw std::runtime_error(context + ": expected a finite amplitude or NA");
    }
    return mv;
}

class CsvSource final : public MultiLeadInputSource {
public:
    CsvSource(const std::filesystem::path& path, std::vector<AnalyzerConfig> configs)
        : stream_(path), configs_(std::move(configs)), row_(configs_.size()) {
        if (!stream_) {
            throw std::runtime_error("cannot open CSV: " + path.string());
        }
        if (!std::getline(stream_, line_)) {
            throw std::runtime_error("CSV is missing its header");
        }
        auto header = detail::trim(line_);
        if (header.starts_with("\xef\xbb\xbf")) {
            header.remove_prefix(3);
        }
        split_fields(header, fields_);
        field_count_ = fields_.size();
        indexed_ = fields_.front() == "sample";
        const std::size_t first_lead = indexed_ ? 1 : 0;
        if (configs_.size() == 1) {
            if (field_count_ != first_lead + 1 || fields_[first_lead] != "mv") {
                throw std::runtime_error("CSV header must be 'mv' or 'sample,mv'");
            }
            columns_.push_back(first_lead);
            return;
        }

        const auto names = std::span(fields_).subspan(first_lead);
        for (const auto& config : configs_) {
            if (config.lead.empty() || std::ranges::count(names, config.lead) != 1) {
                throw std::runtime_error("CSV header must contain exactly one column for lead " + config.lead);
            }
            const auto column = first_lead + static_cast<std::size_t>(std::ranges::find(names, config.lead) - names.begin());
            if (std::ranges::find(columns_, column) != columns_.end()) {
                throw std::invalid_argument("duplicate requested lead " + config.lead);
            }
            columns_.push_back(column);
        }
    }

    std::span<const AnalyzerConfig> configs() const noexcept override { return configs_; }

    std::optional<MultiLeadBlock> read(std::size_t max_samples) override {
        if (max_samples == 0) {
            throw std::invalid_argument("block size must be positive");
        }
        if (!pending_ && !read_row()) {
            return std::nullopt;
        }
        MultiLeadBlock block{row_index_, std::vector<std::vector<float>>(columns_.size())};
        for (auto& samples : block.samples_mv) {
            samples.reserve(max_samples);
        }
        for (;;) {
            for (std::size_t lead = 0; lead < row_.size(); ++lead) {
                block.samples_mv[lead].push_back(row_[lead]);
            }
            pending_ = false;
            const auto size = block.samples_mv.front().size();
            if (size == max_samples || !read_row() || row_index_ != block.first_sample + size) {
                break;
            }
        }
        return block;
    }

private:
    bool read_row() {
        while (std::getline(stream_, line_)) {
            ++line_number_;
            const auto value = detail::trim(line_);
            if (value.empty()) {
                continue;
            }
            const auto context = "CSV row " + std::to_string(line_number_);
            split_fields(value, fields_);
            if (fields_.size() != field_count_) {
                throw std::runtime_error(context + ": column count differs from the header");
            }
            row_index_ = indexed_ ? detail::number<SampleIndex>(fields_.front(), context + " sample index") : next_index_;
            if (row_index_ < next_index_ || row_index_ == std::numeric_limits<SampleIndex>::max()) {
                throw std::runtime_error(context + ": sample indexes must strictly increase and allow an exclusive end");
            }
            for (std::size_t lead = 0; lead < row_.size(); ++lead) {
                row_[lead] = amplitude(fields_[columns_[lead]], context);
            }
            next_index_ = row_index_ + 1;
            pending_ = true;
            return true;
        }
        if (!stream_.eof() || stream_.bad()) {
            throw std::runtime_error("error reading CSV");
        }
        return false;
    }

    std::ifstream stream_;
    std::vector<AnalyzerConfig> configs_;
    std::vector<std::size_t> columns_;
    std::vector<std::string_view> fields_;
    std::string line_;
    std::size_t field_count_ = 0;
    std::size_t line_number_ = 1;
    SampleIndex next_index_ = 0;
    SampleIndex row_index_ = 0;
    std::vector<float> row_;
    bool indexed_ = false;
    bool pending_ = false;
};

class SingleCsvSource final : public InputSource {
public:
    SingleCsvSource(const std::filesystem::path& path, AnalyzerConfig config)
        : source_(path, {std::move(config)}) {}

    const AnalyzerConfig& config() const noexcept override { return source_.configs().front(); }

    std::optional<InputBlock> read(std::size_t max_samples) override {
        if (auto block = source_.read(max_samples)) {
            return InputBlock{block->first_sample, std::move(block->samples_mv.front())};
        }
        return std::nullopt;
    }

private:
    CsvSource source_;
};

}  // namespace

std::unique_ptr<InputSource> open_csv(const std::filesystem::path& path, AnalyzerConfig config) {
    return std::make_unique<SingleCsvSource>(path, std::move(config));
}

std::unique_ptr<MultiLeadInputSource> open_csv_leads(const std::filesystem::path& path, double rate,
                                                   std::span<const std::string> leads) {
    if (leads.size() < 2) {
        throw std::invalid_argument("multi-lead CSV needs at least two selected columns");
    }
    std::vector<AnalyzerConfig> configs;
    for (const auto& lead : leads) {
        configs.push_back({rate, lead});
    }
    return std::make_unique<CsvSource>(path, std::move(configs));
}

}  // namespace ecg::io
