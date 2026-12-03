#include "ecg/io.hpp"

#include <algorithm>
#include <charconv>
#include <iostream>
#include <iterator>
#include <map>
#include <stdexcept>
#include <string_view>

namespace {

constexpr std::string_view usage =
    "Usage:\n"
    "  ecg_cli analyze --csv FILE --sample-rate HZ [--lead NAME | --leads NAME,NAME,...]\n"
    "  ecg_cli analyze --wfdb FILE.hea (--lead INDEX | --leads INDEX,INDEX,...)\n"
    "  ecg_cli evaluate --wfdb FILE.hea (--lead INDEX | --leads INDEX,INDEX,...)\n"
    "                   --annotations FILE.atr\n"
    "                   [--tolerance-ms MS] [--chunk-size N]\n";

using Options = std::map<std::string_view, std::string_view>;

Options parse_options(int argc, char* argv[]) {
    Options options;
    for (int i = 2; i < argc; i += 2) {
        const std::string_view key = argv[i];
        if (!key.starts_with("--") || i + 1 == argc || std::string_view(argv[i + 1]).starts_with("--")) {
            throw std::invalid_argument("expected a value for " + std::string(key));
        }
        if (!options.emplace(key, argv[i + 1]).second) {
            throw std::invalid_argument("duplicate option " + std::string(key));
        }
    }
    return options;
}

std::string_view take(Options& options, std::string_view key, std::optional<std::string_view> fallback = {}) {
    const auto option = options.extract(key);
    if (option) {
        return option.mapped();
    }
    if (fallback) {
        return *fallback;
    }
    throw std::invalid_argument("missing required option " + std::string(key));
}

template<typename T>
T number(std::string_view value, std::string_view key) {
    T parsed{};
    const auto [end, error] = std::from_chars(value.data(), value.data() + value.size(), parsed);
    if (error != std::errc{} || end != value.data() + value.size()) {
        throw std::invalid_argument("invalid value for " + std::string(key));
    }
    return parsed;
}

std::filesystem::path utf8_path(std::string_view value) {
    return std::filesystem::path(std::u8string(value.begin(), value.end()));
}

void append(ecg::AnalysisResult& result, ecg::AnalysisResult chunk) {
    result.beats.insert(result.beats.end(), std::make_move_iterator(chunk.beats.begin()),
                        std::make_move_iterator(chunk.beats.end()));
    result.quality.insert(result.quality.end(), chunk.quality.begin(), chunk.quality.end());
}

std::vector<std::string> lead_list(std::string_view value) {
    std::vector<std::string> leads;
    for (;;) {
        const auto comma = value.find(',');
        auto item = value.substr(0, comma);
        const auto first = item.find_first_not_of(" \t");
        if (first == std::string_view::npos) {
            throw std::invalid_argument("--leads contains an empty item");
        }
        item = item.substr(first, item.find_last_not_of(" \t") - first + 1);
        if (std::ranges::find(leads, item) != leads.end()) {
            throw std::invalid_argument("duplicate item in --leads");
        }
        leads.emplace_back(item);
        if (comma == std::string_view::npos) {
            break;
        }
        value.remove_prefix(comma + 1);
    }
    if (leads.size() < 2) {
        throw std::invalid_argument("--leads requires at least two items");
    }
    return leads;
}

ecg::LeadAnalysis analyze(ecg::io::InputSource& source, std::size_t chunk_size) {
    ecg::LeadAnalysis lead{source.config(), {}};
    ecg::Analyzer analyzer(lead.config);
    while (const auto block = source.read(chunk_size)) {
        append(lead.analysis, analyzer.process({block->first_sample, block->samples_mv}));
    }
    append(lead.analysis, analyzer.finish());
    return lead;
}

std::vector<ecg::LeadAnalysis> analyze(ecg::io::MultiLeadInputSource& source, std::size_t chunk_size) {
    std::vector<std::unique_ptr<ecg::Analyzer>> analyzers;
    std::vector<ecg::LeadAnalysis> leads;
    for (const auto& config : source.configs()) {
        analyzers.push_back(std::make_unique<ecg::Analyzer>(config));
        leads.push_back({config, {}});
    }
    while (const auto block = source.read(chunk_size)) {
        for (std::size_t i = 0; i < leads.size(); ++i) {
            append(leads[i].analysis, analyzers[i]->process({block->first_sample, block->samples_mv[i]}));
        }
    }
    for (std::size_t i = 0; i < leads.size(); ++i) {
        append(leads[i].analysis, analyzers[i]->finish());
    }
    return leads;
}

void run(std::string_view command, Options options) {
    const bool compare = command == "evaluate";
    if (!compare && command != "analyze") {
        throw std::invalid_argument("unknown command " + std::string(command));
    }
    const auto chunk_size = number<std::size_t>(take(options, "--chunk-size", "4096"), "--chunk-size");
    if (chunk_size == 0 || chunk_size > 1'000'000) {
        throw std::invalid_argument("--chunk-size must be between 1 and 1000000 samples");
    }

    std::vector<std::string> selected;
    if (options.contains("--leads")) {
        if (options.contains("--lead")) {
            throw std::invalid_argument("select either --lead or --leads");
        }
        selected = lead_list(take(options, "--leads"));
    }
    std::vector<std::unique_ptr<ecg::io::InputSource>> sources;
    std::unique_ptr<ecg::io::MultiLeadInputSource> multi_csv;
    if (!compare && options.contains("--csv")) {
        const auto csv = utf8_path(take(options, "--csv"));
        const auto rate = number<double>(take(options, "--sample-rate"), "--sample-rate");
        if (selected.empty()) {
            sources.push_back(ecg::io::open_csv(csv, {rate, std::string(take(options, "--lead", "ECG"))}));
        } else {
            multi_csv = ecg::io::open_csv_leads(csv, rate, selected);
        }
    } else {
        const auto header = utf8_path(take(options, "--wfdb"));
        if (selected.empty()) {
            const auto lead = number<std::size_t>(take(options, "--lead"), "--lead");
            sources.push_back(ecg::io::open_wfdb(header, lead));
        } else {
            std::vector<std::size_t> indexes;
            for (const auto& value : selected) {
                const auto lead = number<std::size_t>(value, "--leads");
                if (std::ranges::find(indexes, lead) != indexes.end()) {
                    throw std::invalid_argument("duplicate WFDB index in --leads");
                }
                indexes.push_back(lead);
                sources.push_back(ecg::io::open_wfdb(header, lead));
            }
        }
    }
    std::filesystem::path annotation_path;
    double tolerance_ms = 0;
    if (compare) {
        annotation_path = utf8_path(take(options, "--annotations"));
        tolerance_ms = number<double>(take(options, "--tolerance-ms", "150"), "--tolerance-ms");
    }
    if (!options.empty()) {
        throw std::invalid_argument("unexpected option " + std::string(options.begin()->first));
    }

    std::vector<ecg::LeadAnalysis> leads;
    if (multi_csv) {
        leads = analyze(*multi_csv, chunk_size);
    } else {
        for (auto& source : sources) {
            leads.push_back(analyze(*source, chunk_size));
        }
    }
    if (leads.front().analysis.quality.empty()) {
        throw std::runtime_error("record contains no samples");
    }
    const bool multi = leads.size() > 1;
    const auto fused = multi ? ecg::fuse_leads(leads) : ecg::AnalysisResult{};
    const auto& result = multi ? fused : leads.front().analysis;
    const auto& config = leads.front().config;

    std::optional<ecg::Evaluation> metrics;
    if (compare) {
        const auto reference = ecg::io::read_wfdb_beats(annotation_path);
        if (!reference.empty() && reference.back() >= result.quality.back().end_sample) {
            throw std::runtime_error("reference contains a beat outside the recording");
        }
        metrics = ecg::evaluate(result.beats, reference, config.sample_rate_hz, tolerance_ms);
    }
    if (multi) {
        ecg::io::write_multilead_json(std::cout, leads, result, metrics);
    } else {
        ecg::io::write_json(std::cout, config, result, metrics);
    }
}

int run_cli(int argc, char* argv[]) {
    if (argc < 2 || std::string_view(argv[1]) == "--help" || std::string_view(argv[1]) == "-h") {
        std::cout << usage;
        return argc < 2 ? 2 : 0;
    }
    try {
        run(argv[1], parse_options(argc, argv));
    } catch (const std::exception& error) {
        std::cerr << "ecg_cli: " << error.what() << '\n';
        return 1;
    }
    return 0;
}

}  // namespace

#ifdef _WIN32
int wmain(int argc, wchar_t* argv[]) {
    try {
        std::vector<std::string> arguments;
        arguments.reserve(static_cast<std::size_t>(argc));
        for (int i = 0; i < argc; ++i) {
            const auto utf8 = std::filesystem::path(argv[i]).u8string();
            arguments.emplace_back(utf8.begin(), utf8.end());
        }
        std::vector<char*> pointers;
        pointers.reserve(arguments.size());
        for (auto& argument : arguments) {
            pointers.push_back(argument.data());
        }
        return run_cli(argc, pointers.data());
    } catch (const std::exception& error) {
        std::cerr << "ecg_cli: " << error.what() << '\n';
        return 1;
    }
}
#else
int main(int argc, char* argv[]) {
    return run_cli(argc, argv);
}
#endif
