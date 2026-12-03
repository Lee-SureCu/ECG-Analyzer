#include "ecg/io.hpp"

#include <array>
#include <cmath>
#include <fstream>
#include <iostream>
#include <limits>
#include <numbers>
#include <stdexcept>

namespace {

void require(bool condition, const char* message) {
    if (!condition) {
        throw std::runtime_error(message);
    }
}

template<typename Function>
void require_error(Function run, const char* message) {
    try {
        run();
    } catch (const std::exception&) {
        return;
    }
    throw std::runtime_error(message);
}

void append(ecg::AnalysisResult& result, const ecg::AnalysisResult& part) {
    result.beats.insert(result.beats.end(), part.beats.begin(), part.beats.end());
    result.quality.insert(result.quality.end(), part.quality.begin(), part.quality.end());
}

std::vector<float> waveform(int rate, double polarity = 1.0) {
    std::vector<float> samples(static_cast<std::size_t>(8 * rate));
    for (std::size_t i = 0; i < samples.size(); ++i) {
        const double t = static_cast<double>(i) / rate;
        const double qrs_time = std::remainder(t - 0.4, 0.8);
        const double qrs = 1.2 * std::exp(-std::pow(qrs_time / 0.018, 2));
        const double t_wave = 0.24 * std::exp(-std::pow((qrs_time - 0.25) / 0.052, 2));
        const double baseline = 0.04 * std::sin(2 * std::numbers::pi * 0.40 * t);
        samples[i] = static_cast<float>(0.3 + polarity * (qrs + t_wave) + baseline);
    }
    return samples;
}

ecg::AnalysisResult analyze(std::span<const float> samples, int rate,
                            std::span<const std::size_t> sizes, ecg::SampleIndex first = 0) {
    ecg::Analyzer analyzer({static_cast<double>(rate), "test"});
    ecg::AnalysisResult result;
    std::size_t processed = 0;
    std::size_t block = 0;
    while (processed < samples.size()) {
        const auto count = std::min(sizes[block % sizes.size()], samples.size() - processed);
        append(result, analyzer.process({first + processed, samples.subspan(processed, count)}));
        processed += count;
        ++block;
    }
    append(result, analyzer.finish());
    require(analyzer.finish().quality.empty(), "finish must be idempotent");
    return result;
}

void test_detection_and_chunks() {
    constexpr std::array block_sizes{std::size_t{1}, std::size_t{43}, std::size_t{1999}, std::size_t{73}};
    for (const int rate : {100, 250, 360, 1000, 2000}) {
        for (const double polarity : {1.0, -1.0}) {
            const auto samples = waveform(rate, polarity);
            const std::array one_block{samples.size()};
            const auto batch = analyze(samples, rate, one_block);
            const auto chunked = analyze(samples, rate, block_sizes);
            require(batch.beats.size() == 10, "expected ten synthetic beats");
            require(batch.beats.size() == chunked.beats.size(), "chunking changed beat count");
            require(batch.quality.size() == chunked.quality.size(), "chunking changed quality interval count");
            for (std::size_t i = 0; i < batch.beats.size(); ++i) {
                const auto& beat = batch.beats[i];
                const auto& other = chunked.beats[i];
                const double expected_time = 0.4 + 0.8 * static_cast<double>(i);
                require(std::abs(static_cast<double>(beat.sample) / rate - expected_time) < 0.025, "incorrect beat localization");
                require(beat.sample == other.sample && beat.rr_seconds == other.rr_seconds &&
                        beat.heart_rate_bpm == other.heart_rate_bpm, "chunking changed a beat");
                if (i == 0) {
                    require(!beat.rr_seconds && !beat.heart_rate_bpm, "first beat has an RR interval");
                } else {
                    require(beat.rr_seconds && std::abs(*beat.rr_seconds - 0.8) <= 2.0 / rate, "incorrect RR interval");
                    require(beat.heart_rate_bpm && std::abs(*beat.heart_rate_bpm - 75.0) < 2.0, "incorrect heart rate");
                }
            }
            for (std::size_t i = 0; i < batch.quality.size(); ++i) {
                const auto& a = batch.quality[i];
                const auto& b = chunked.quality[i];
                require(a.quality == ecg::Quality::usable && a.quality == b.quality &&
                        a.first_sample == b.first_sample && a.end_sample == b.end_sample, "incorrect quality range");
            }
        }
    }
}

void test_discontinuities() {
    constexpr int rate = 250;
    const auto samples = waveform(rate);
    ecg::Analyzer analyzer({rate, "test"});
    ecg::AnalysisResult result;
    append(result, analyzer.process({1000, std::span(samples).first(500)}));
    const std::array missing{std::numeric_limits<float>::quiet_NaN()};
    append(result, analyzer.process({1500, missing}));
    append(result, analyzer.process({1501, missing}));
    require_error([&] { (void)analyzer.process({1501, missing}); }, "overlapping blocks must fail");
    append(result, analyzer.process({1600, std::span(samples).first(500)}));
    const std::vector<float> flat(250);
    append(result, analyzer.process({2100, flat}));
    auto over_limit = flat;
    over_limit[120] = 9.0F;
    append(result, analyzer.process({2350, over_limit}));
    append(result, analyzer.process({2600, std::span(samples).first(500)}));
    append(result, analyzer.finish());
    require_error([&] { (void)analyzer.process({3100, missing}); }, "processing after finish must fail");
    require(result.quality.size() == 10, "unexpected quality interval count");
    require(result.quality[2].first_sample == 1500 && result.quality[2].end_sample == 1502 &&
            result.quality[2].quality == ecg::Quality::missing_sample, "missing run across blocks was not preserved");
    require(result.quality[3].first_sample == 1502 && result.quality[3].end_sample == 1600 &&
            result.quality[3].quality == ecg::Quality::gap, "gap was not preserved");
    require(result.quality[6].quality == ecg::Quality::flatline, "flatline not marked");
    require(result.quality[7].quality == ecg::Quality::excessive_amplitude, "excess amplitude not marked");
    require(result.beats.size() == 6, "each usable segment should contain two beats");
    for (std::size_t i = 0; i < result.beats.size(); ++i) {
        require(result.beats[i].rr_seconds.has_value() == (i % 2 == 1), "RR crossed a discontinuity");
    }
    require_error([] { ecg::Analyzer invalid({99, "test"}); }, "out-of-range sample rate accepted");
}

void test_matching() {
    const std::array detected{ecg::Beat{103, {}, {}}, ecg::Beat{205, {}, {}}, ecg::Beat{400, {}, {}}};
    const std::array<ecg::SampleIndex, 3> reference{100, 204, 300};
    const auto result = ecg::evaluate(detected, reference, 250, 16);
    require(result.true_positives == 2 && result.false_positives == 1 && result.false_negatives == 1, "incorrect matching counts");
    require(result.sensitivity == 2.0 / 3.0 && result.positive_predictivity == 2.0 / 3.0 &&
            result.mean_absolute_error_ms == 8.0, "incorrect evaluation metrics");
    const auto empty = ecg::evaluate({}, {}, 250, 150);
    require(!empty.sensitivity && !empty.positive_predictivity && !empty.mean_absolute_error_ms, "zero denominator should be unavailable");
}

void test_lead_fusion() {
    using ecg::Quality;
    const std::array leads{
        ecg::LeadAnalysis{{250, "II"}, {{{100, {}, {}}, {300, {}, {}}, {460, {}, {}}, {1050, {}, {}}, {1250, {}, {}}},
            {{0, 500, Quality::usable}, {500, 1000, Quality::missing_sample}, {1000, 1600, Quality::usable}}}},
        ecg::LeadAnalysis{{250, "V1"}, {{{107, {}, {}}, {200, {}, {}}, {308, {}, {}}, {390, {}, {}}, {600, {}, {}},
                                          {1060, {}, {}}, {1280, {}, {}}},
            {{0, 750, Quality::usable}, {750, 1000, Quality::missing_sample}, {1000, 1600, Quality::usable}}}},
        ecg::LeadAnalysis{{250, "V5"}, {{{103, {}, {}}, {202, {}, {}}, {313, {}, {}}, {1056, {}, {}}, {1284, {}, {}}},
            {{0, 400, Quality::usable}, {400, 1000, Quality::flatline}, {1000, 1600, Quality::usable}}}}
    };
    const auto fused = ecg::fuse_leads(leads);
    const std::array<ecg::SampleIndex, 7> expected{100, 200, 300, 460, 600, 1050, 1280};
    require(fused.beats.size() == expected.size(), "wrong number of fused beats");
    for (std::size_t i = 0; i < expected.size(); ++i) {
        require(fused.beats[i].sample == expected[i], "wrong fused beat sample");
    }
    require(fused.beats[0].supporting_leads == std::vector<std::size_t>{0, 1, 2}, "consensus lost lead indexes");
    require(fused.beats[1].supporting_leads == std::vector<std::size_t>{1, 2}, "secondary consensus rejected");
    require(fused.beats[4].supporting_leads == std::vector<std::size_t>{1} && fused.beats[4].rr_seconds,
            "fallback did not preserve the RR interval");
    require(fused.beats[5].rr_seconds == std::nullopt && fused.beats[6].rr_seconds == 230.0 / 250,
            "RR was not reset at the joint gap or recomputed after replacement");
    require(fused.quality.size() == 3 && fused.quality[1].quality == Quality::unavailable &&
            fused.quality[1].first_sample == 750 && fused.quality[1].end_sample == 1000, "wrong fused coverage");
    auto misaligned = leads;
    misaligned[0].config.sample_rate_hz = 360;
    require_error([&] { (void)ecg::fuse_leads(misaligned); }, "mixed sample clocks must fail");
}

void write_bytes(const std::filesystem::path& path, std::initializer_list<unsigned char> bytes) {
    std::ofstream file(path, std::ios::binary);
    for (unsigned char byte : bytes) {
        file.put(static_cast<char>(byte));
    }
    require(static_cast<bool>(file), "fixture write failed");
}

void test_readers() {
    const auto fixture = std::filesystem::path("ecg-unit-data");
    std::filesystem::create_directories(fixture);
    std::ofstream(fixture / "indexed.csv") << "\xef\xbb\xbf" "sample,mv\n100,1.5\n101,NA\n104,-0.2\n";
    auto csv = ecg::io::open_csv(fixture / "indexed.csv", {250, "II"});
    const auto first = csv->read(50);
    require(first && first->first_sample == 100 && first->samples_mv.size() == 2 &&
            first->samples_mv[0] == 1.5F && std::isnan(first->samples_mv[1]), "incorrect CSV record");
    const auto second = csv->read(50);
    require(second && second->first_sample == 104 && second->samples_mv == std::vector{-0.2F} &&
            !csv->read(50), "CSV assumed adjacent rows were continuous");

    std::ofstream(fixture / "multilead.csv") << "sample,II,V1,V5\n10,1,2,3\n11,NA,4,5\n14,6,7,8\n";
    const std::array selected{std::string("V5"), std::string("II")};
    auto multi = ecg::io::open_csv_leads(fixture / "multilead.csv", 250, selected);
    const auto multi_first = multi->read(50);
    const auto multi_next = multi->read(50);
    require(multi->configs()[0].lead == "V5" && multi->configs()[1].lead == "II" && multi_first &&
            multi_first->first_sample == 10 && multi_first->samples_mv[0] == std::vector{3.0F, 5.0F} &&
            multi_first->samples_mv[1][0] == 1.0F && std::isnan(multi_first->samples_mv[1][1]),
            "multi-lead CSV lost channel priority or missing amplitudes");
    require(multi_next && multi_next->first_sample == 14 && multi_next->samples_mv[1] == std::vector{6.0F},
            "multi-lead CSV lost a shared sample gap");

    std::ofstream(fixture / "record.hea") << "record 2 250 3\n"
        << "record.dat 212 100 12 0 0 -1771 0 I\n"
        << "record.dat 212 200(100)/mV 12 0 0 300 0 II\n";
    write_bytes(fixture / "record.dat", {0x00, 0x18, 0x2c, 0x55, 0xf1, 0x9c, 0xc0, 0x0f, 0x64});
    auto source = ecg::io::open_wfdb(fixture / "record.hea", 1);
    require(source->config().lead == "II" && source->config().sample_rate_hz == 250, "incorrect WFDB header");
    const auto lead_start = source->read(1);
    const auto lead_end = source->read(10);
    require(lead_start && lead_start->samples_mv == std::vector{1.0F}, "incorrect first WFDB amplitude");
    require(lead_end && lead_end->first_sample == 1 && lead_end->samples_mv == std::vector{-1.0F, 0.0F}, "incorrect WFDB calibration");
    auto other = ecg::io::open_wfdb(fixture / "record.hea", 0);
    const auto other_samples = other->read(3);
    require(other_samples && std::isnan(other_samples->samples_mv[0]) && other_samples->samples_mv[1] == 3.41F &&
            other_samples->samples_mv[2] == -0.64F, "incorrect WFDB signed or missing data");

    std::ofstream(fixture / "single.hea") << "single 1 250 2\nsingle.dat 16 100 16 0 0 -50 0 II\n";
    write_bytes(fixture / "single.dat", {0x32, 0x00, 0x9c, 0xff});
    auto single = ecg::io::open_wfdb(fixture / "single.hea", 0);
    const auto single_samples = single->read(8);
    require(single_samples && single_samples->samples_mv == std::vector{0.5F, -1.0F}, "incorrect WFDB format 16 data");

    write_bytes(fixture / "record.atr", {0, 112, 3, 252, '(', 'N', ')', 0, 23, 4, 1, 248, 57, 20,
        0, 236, 1, 0, 0xd4, 0x11, 0, 152, 17, 56, 0, 0});
    require(ecg::io::read_wfdb_beats(fixture / "record.atr") == std::vector<ecg::SampleIndex>{23, 80, 70180},
            "incorrect WFDB annotation parsing");
}

}  // namespace

int main() {
    try {
        test_detection_and_chunks();
        test_discontinuities();
        test_matching();
        test_lead_fusion();
        test_readers();
    } catch (const std::exception& error) {
        std::cerr << error.what() << '\n';
        return 1;
    }
}
