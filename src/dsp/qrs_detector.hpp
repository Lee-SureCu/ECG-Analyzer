#pragma once

#include "ecg/analyzer.hpp"

namespace ecg::dsp {

class QrsDetector {
public:
    explicit QrsDetector(double sample_rate_hz);
    void reset();
    std::optional<SampleIndex> push(SampleIndex sample, double mv);

private:
    struct Biquad {
        double b0, b1, b2, a1, a2;
        double z1 = 0.0;
        double z2 = 0.0;
        double push(double value);
        static Biquad make(double rate, double cutoff, bool high_pass);
    };

    std::optional<SampleIndex> accept_peak(double energy);

    Biquad high_pass_;
    Biquad low_pass_;
    double rate_;
    double baseline_step_;
    SampleIndex refractory_;
    SampleIndex t_wave_window_;
    std::vector<double> energy_window_;
    struct Crest { SampleIndex sample; double amplitude; };
    std::vector<Crest> history_;
    std::size_t samples_seen_ = 0;
    double initial_mv_ = 0.0;
    double baseline_ = 0.0;
    double previous_filtered_ = 0.0;
    double energy_sum_ = 0.0;
    double previous_energy_ = 0.0;
    bool rising_ = false;
    double signal_level_ = 0.001;
    double noise_level_ = 0.0;
    double previous_beat_energy_ = 0.0;
    std::optional<SampleIndex> previous_beat_;
};

}  // namespace ecg::dsp
