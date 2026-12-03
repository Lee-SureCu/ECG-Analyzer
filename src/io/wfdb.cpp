#include "ecg/io.hpp"
#include "parse.hpp"

#include <algorithm>
#include <cmath>
#include <fstream>
#include <limits>
#include <sstream>
#include <utility>

namespace ecg::io {
namespace {

std::string header_line(std::istream& stream) {
    std::string line;
    while (std::getline(stream, line)) {
        const auto content = detail::trim(line);
        if (!content.empty() && !content.starts_with('#')) {
            return std::string(content);
        }
    }
    throw std::runtime_error("incomplete WFDB header");
}

int read_byte(std::istream& stream, const char* context) {
    const int byte = stream.get();
    if (byte == std::char_traits<char>::eof()) {
        throw std::runtime_error(std::string("truncated WFDB ") + context);
    }
    return byte;
}

int read_word(std::istream& stream, const char* context) {
    const int low = read_byte(stream, context);
    return low | (read_byte(stream, context) << 8);
}

int signed_adc(int bits, int sign) {
    return bits < sign ? bits : bits - 2 * sign;
}

struct Signal {
    std::string file, format, gain, lead;
    int adc_zero = 0;
    std::optional<int> checksum;
};

Signal parse_signal(const std::string& line, std::size_t index) {
    Signal signal;
    std::istringstream fields(line);
    if (!(fields >> signal.file >> signal.format)) {
        throw std::runtime_error("invalid WFDB signal specification");
    }
    std::string resolution, zero, initial, checksum, block_size;
    fields >> signal.gain >> resolution >> zero >> initial >> checksum >> block_size;
    if (!zero.empty()) {
        signal.adc_zero = detail::number<int>(zero, "WFDB ADC zero");
    }
    if (!checksum.empty()) {
        signal.checksum = detail::number<int>(checksum, "WFDB checksum");
    }
    std::string description;
    std::getline(fields, description);
    signal.lead = detail::trim(description);
    if (signal.lead.empty()) {
        signal.lead = "channel_" + std::to_string(index);
    }
    return signal;
}

class WfdbSource final : public InputSource {
public:
    WfdbSource(const std::filesystem::path& header, std::size_t lead) {
        std::ifstream input(header);
        if (!input) {
            throw std::runtime_error("cannot open WFDB header: " + header.string());
        }
        std::istringstream record(header_line(input));
        std::string name, channel_count, rate, frame_count;
        if (!(record >> name >> channel_count >> rate >> frame_count) || name.find('/') != std::string::npos) {
            throw std::runtime_error("expected a single-segment WFDB header with explicit rate and sample count");
        }
        config_.sample_rate_hz = detail::number<double>(rate.substr(0, rate.find('/')), "WFDB sample rate");
        total_frames_ = detail::number<SampleIndex>(frame_count, "WFDB sample count");
        const auto channels = detail::number<std::size_t>(channel_count, "WFDB channel count");
        if (channels == 0 || channels > 64 || lead >= channels || total_frames_ == 0) {
            throw std::runtime_error("invalid WFDB channel, lead index or sample count");
        }

        std::vector<Signal> signals;
        for (std::size_t i = 0; i < channels; ++i) {
            signals.push_back(parse_signal(header_line(input), i));
        }
        const auto& selected = signals[lead];
        if (selected.format != "16" && selected.format != "212") {
            throw std::runtime_error("WFDB supports unmodified 16 and 212 formats");
        }
        if (selected.file == "-") {
            throw std::runtime_error("WFDB requires a signal file on disk");
        }
        packed_ = selected.format == "212";
        for (std::size_t i = 0; i < signals.size(); ++i) {
            if (signals[i].file == selected.file) {
                if (signals[i].format != selected.format) {
                    throw std::runtime_error("inconsistent WFDB format for interleaved signals");
                }
                if (i < lead) {
                    ++file_lead_;
                }
                ++file_channels_;
            }
        }
        calibrate(selected);
        config_.lead = selected.lead;
        expected_checksum_ = selected.checksum;
        stream_.open(header.parent_path() / selected.file, std::ios::binary);
        if (!stream_) {
            throw std::runtime_error("cannot open WFDB signal: " + selected.file);
        }
    }

    const AnalyzerConfig& config() const noexcept override { return config_; }

    std::optional<InputBlock> read(std::size_t max_samples) override {
        if (max_samples == 0) {
            throw std::invalid_argument("block size must be positive");
        }
        if (frame_ == total_frames_) {
            return std::nullopt;
        }
        const auto count = std::min<SampleIndex>(max_samples, total_frames_ - frame_);
        InputBlock result{frame_, {}};
        result.samples_mv.reserve(static_cast<std::size_t>(count));
        for (SampleIndex i = 0; i < count; ++i) {
            for (std::size_t lead = 0; lead < file_channels_; ++lead) {
                const int adc = read_adc();
                if (lead == file_lead_) {
                    checksum_ = static_cast<std::uint16_t>(checksum_ + adc);
                    const bool missing = adc == (packed_ ? -2048 : -32768);
                    result.samples_mv.push_back(missing ? std::numeric_limits<float>::quiet_NaN()
                        : static_cast<float>((static_cast<double>(adc) - baseline_) * mv_per_adc_));
                }
            }
        }
        frame_ += count;
        if (frame_ == total_frames_ && expected_checksum_ &&
            checksum_ != static_cast<std::uint16_t>(*expected_checksum_)) {
            throw std::runtime_error("WFDB signal checksum mismatch");
        }
        return result;
    }

private:
    void calibrate(const Signal& signal) {
        const std::string_view calibration = signal.gain;
        const auto slash = calibration.find('/');
        const auto units = slash == std::string_view::npos ? "mV" : calibration.substr(slash + 1);
        const auto value = calibration.substr(0, slash);
        const auto bracket = value.find('(');
        const double gain = detail::number<double>(value.substr(0, bracket), "WFDB ADC gain");
        if (!std::isfinite(gain) || gain <= 0) {
            throw std::runtime_error("WFDB requires a positive ADC gain");
        }
        baseline_ = signal.adc_zero;
        if (bracket != std::string_view::npos) {
            if (!value.ends_with(')')) {
                throw std::runtime_error("invalid WFDB baseline field");
            }
            baseline_ = detail::number<int>(value.substr(bracket + 1, value.size() - bracket - 2), "WFDB baseline");
        }
        if (units == "V") {
            mv_per_adc_ = 1000.0 / gain;
        } else if (units == "mV") {
            mv_per_adc_ = 1.0 / gain;
        } else if (units == "uV") {
            mv_per_adc_ = 0.001 / gain;
        } else {
            throw std::runtime_error("WFDB ECG units must be V, mV or uV");
        }
        const double largest_adc_delta = 32768.0 + std::abs(static_cast<double>(baseline_));
        if (!std::isfinite(mv_per_adc_) || mv_per_adc_ <= 0 ||
            mv_per_adc_ > std::numeric_limits<float>::max() / largest_adc_delta) {
            throw std::runtime_error("WFDB calibration exceeds the supported amplitude range");
        }
    }

    int read_adc() {
        if (!packed_) {
            return signed_adc(read_word(stream_, "signal"), 32768);
        }
        if (second_sample_) {
            second_sample_ = false;
            return signed_adc(high_nibble_ | read_byte(stream_, "signal"), 2048);
        }
        const auto pair = read_word(stream_, "signal");
        high_nibble_ = (pair >> 4) & 0xf00;
        second_sample_ = true;
        return signed_adc(pair & 0xfff, 2048);
    }

    AnalyzerConfig config_{};
    std::ifstream stream_;
    SampleIndex frame_ = 0;
    SampleIndex total_frames_ = 0;
    std::size_t file_lead_ = 0;
    std::size_t file_channels_ = 0;
    bool packed_ = false;
    bool second_sample_ = false;
    int high_nibble_ = 0;
    int baseline_ = 0;
    double mv_per_adc_ = 0;
    std::uint16_t checksum_ = 0;
    std::optional<int> expected_checksum_;
};

bool is_beat(int code) {
    // PhysioNet WFDB beat codes. Rhythm, waveform boundaries and artifacts are excluded.
    return (code >= 1 && code <= 13) || code == 25 || code == 34 || code == 35 || code == 38 || code == 41;
}

}  // namespace

std::unique_ptr<InputSource> open_wfdb(const std::filesystem::path& header, std::size_t lead) {
    return std::make_unique<WfdbSource>(header, lead);
}

std::vector<SampleIndex> read_wfdb_beats(const std::filesystem::path& annotations) {
    std::ifstream stream(annotations, std::ios::binary);
    if (!stream) {
        throw std::runtime_error("cannot open WFDB annotations: " + annotations.string());
    }
    std::vector<SampleIndex> beats;
    std::int64_t sample = 0;
    for (;;) {
        const int word = read_word(stream, "annotation");
        if (word == 0) {
            return beats;
        }
        const int code = word >> 10;
        const int delta = word & 0x3ff;
        if (code == 59) {
            const auto high = static_cast<std::int64_t>(read_word(stream, "annotation SKIP"));
            const auto low = read_word(stream, "annotation SKIP");
            sample += (high < 32768 ? high : high - 65536) * 65536 + low;
        } else if (code == 63) {
            std::string aux(static_cast<std::size_t>(delta), '\0');
            stream.read(aux.data(), delta);
            if (!stream) {
                throw std::runtime_error("truncated WFDB annotation AUX");
            }
            if (delta % 2) {
                read_byte(stream, "annotation AUX padding");
            }
            if (aux.starts_with("## time resolution:")) {
                throw std::runtime_error("WFDB annotation time-resolution overrides are unsupported");
            }
        } else if (code < 59) {
            sample += delta;
            if (is_beat(code)) {
                if (sample < 0 || (!beats.empty() && static_cast<SampleIndex>(sample) < beats.back())) {
                    throw std::runtime_error("WFDB beat annotations are out of order");
                }
                beats.push_back(static_cast<SampleIndex>(sample));
            }
        }
    }
}

}  // namespace ecg::io
