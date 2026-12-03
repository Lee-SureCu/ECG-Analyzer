#include "qrs_detector.hpp"

#include <algorithm>
#include <cmath>
#include <numbers>

namespace ecg::dsp {
namespace {

std::size_t samples_for(double rate, double seconds) {
    return static_cast<std::size_t>(std::lround(rate * seconds));
}

}  // namespace

QrsDetector::Biquad QrsDetector::Biquad::make(double rate, double cutoff, bool high_pass) {
    const double omega = 2.0 * std::numbers::pi * cutoff / rate;
    const double cosine = std::cos(omega);
    const double alpha = std::sin(omega) / std::numbers::sqrt2;
    const double a0 = 1.0 + alpha;
    const double edge = (high_pass ? 1.0 + cosine : 1.0 - cosine) / (2.0 * a0);
    return {edge, (high_pass ? -2.0 : 2.0) * edge, edge,
            -2.0 * cosine / a0, (1.0 - alpha) / a0};
}

double QrsDetector::Biquad::push(double value) {
    const double output = b0 * value + z1;
    z1 = b1 * value - a1 * output + z2;
    z2 = b2 * value - a2 * output;
    return output;
}

QrsDetector::QrsDetector(double rate)
    : high_pass_(Biquad::make(rate, 5.0, true)), low_pass_(Biquad::make(rate, 18.0, false)),
      rate_(rate), baseline_step_(1.0 - std::exp(-1.0 / (rate * 0.6))),
      refractory_(samples_for(rate, 0.20)), t_wave_window_(samples_for(rate, 0.36)),
      energy_window_(samples_for(rate, 0.09)), history_(samples_for(rate, 0.16)) {}

void QrsDetector::reset() {
    high_pass_.z1 = high_pass_.z2 = low_pass_.z1 = low_pass_.z2 = 0.0;
    samples_seen_ = 0;
    previous_filtered_ = energy_sum_ = previous_energy_ = noise_level_ = 0.0;
    signal_level_ = 0.001;
    previous_beat_energy_ = 0.0;
    rising_ = false;
    previous_beat_.reset();
}

std::optional<SampleIndex> QrsDetector::push(SampleIndex sample, double mv) {
    if (samples_seen_ == 0) {
        baseline_ = initial_mv_ = mv;
    }
    baseline_ += baseline_step_ * (mv - baseline_);
    history_[samples_seen_ % history_.size()] = {sample, std::abs(mv - baseline_)};

    const double filtered = low_pass_.push(high_pass_.push(mv - initial_mv_));
    const double slope = (filtered - previous_filtered_) * rate_ / 100.0;
    previous_filtered_ = filtered;
    double& previous_power = energy_window_[samples_seen_ % energy_window_.size()];
    energy_sum_ += slope * slope;
    if (samples_seen_ >= energy_window_.size()) {
        energy_sum_ -= previous_power;
    }
    previous_power = slope * slope;
    ++samples_seen_;

    const double energy = std::max(0.0, energy_sum_) / static_cast<double>(energy_window_.size());
    std::optional<SampleIndex> beat;
    if (energy < previous_energy_ && rising_) {
        beat = accept_peak(previous_energy_);
    }
    if (energy != previous_energy_) {
        rising_ = energy > previous_energy_;
    }
    previous_energy_ = energy;
    return beat;
}

std::optional<SampleIndex> QrsDetector::accept_peak(double energy) {
    const double threshold = std::max(0.00012, noise_level_ + 0.25 * (signal_level_ - noise_level_));
    if (energy < threshold) {
        noise_level_ += 0.125 * (energy - noise_level_);
        return std::nullopt;
    }

    // The integrated energy peak arrives after the QRS. Locate its crest in raw samples.
    const auto valid_size = std::min(samples_seen_, history_.size());
    const auto crest = std::max_element(history_.begin(), history_.begin() + valid_size,
        [](const Crest& a, const Crest& b) {
            return a.amplitude < b.amplitude || (a.amplitude == b.amplitude && a.sample > b.sample);
        });
    if (previous_beat_) {
        if (crest->sample <= *previous_beat_ || crest->sample - *previous_beat_ < refractory_) {
            return std::nullopt;
        }
        if (crest->sample - *previous_beat_ < t_wave_window_ && energy < 0.45 * previous_beat_energy_) {
            return std::nullopt;
        }
    }

    signal_level_ += 0.125 * (energy - signal_level_);
    previous_beat_energy_ = energy;
    previous_beat_ = crest->sample;
    return previous_beat_;
}

}  // namespace ecg::dsp
