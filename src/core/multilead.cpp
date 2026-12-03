#include "ecg/multilead.hpp"

#include <algorithm>
#include <cmath>
#include <iterator>
#include <stdexcept>
#include <utility>

namespace ecg {
namespace {

struct Candidate {
    SampleIndex sample;
    std::size_t lead;
};

bool usable_at(const LeadAnalysis& lead, SampleIndex sample) {
    const auto& quality = lead.analysis.quality;
    const auto after = std::ranges::upper_bound(quality, sample, {}, &QualityInterval::first_sample);
    return after != quality.begin() && std::prev(after)->quality == Quality::usable &&
           sample < std::prev(after)->end_sample;
}

std::vector<QualityInterval> coverage(std::vector<QualityInterval> usable, SampleIndex start, SampleIndex end) {
    std::ranges::sort(usable, {}, &QualityInterval::first_sample);
    std::vector<QualityInterval> intervals;
    SampleIndex cursor = start;
    for (const auto& interval : usable) {
        if (interval.end_sample <= cursor) {
            continue;
        }
        if (interval.first_sample > cursor) {
            intervals.push_back({cursor, interval.first_sample, Quality::unavailable});
        }
        if (!intervals.empty() && intervals.back().quality == Quality::usable) {
            intervals.back().end_sample = interval.end_sample;
        } else {
            intervals.push_back(interval);
        }
        cursor = interval.end_sample;
    }
    if (cursor < end) {
        intervals.push_back({cursor, end, Quality::unavailable});
    }
    return intervals;
}

void fuse_segment(std::span<const Candidate> candidates, std::span<const LeadAnalysis> leads,
                  std::vector<Beat>& beats) {
    const auto rate = leads.front().config.sample_rate_hz;
    const auto match = static_cast<SampleIndex>(std::lround(rate * fusion_match_window_ms / 1000.0));
    const auto refractory = static_cast<SampleIndex>(std::lround(rate * fusion_refractory_ms / 1000.0));
    const auto segment_start = beats.size();
    std::vector<bool> counted(leads.size());
    std::vector<std::size_t> support;
    support.reserve(leads.size());

    while (!candidates.empty()) {
        std::fill(counted.begin(), counted.end(), false);
        support.clear();
        const auto first = candidates.front();
        auto preferred = first;
        std::size_t size = 0;
        while (size < candidates.size() && candidates[size].sample - first.sample <= match) {
            const auto& candidate = candidates[size++];
            if (!counted[candidate.lead]) {
                counted[candidate.lead] = true;
                support.push_back(candidate.lead);
                if (candidate.lead < preferred.lead) {
                    preferred = candidate;
                }
            }
        }
        candidates = candidates.subspan(size);
        const auto sample = preferred.sample;
        if (support.size() == 1) {
            const auto primary = std::ranges::find_if(leads, [sample](const auto& lead) { return usable_at(lead, sample); });
            if (static_cast<std::size_t>(primary - leads.begin()) != support.front()) {
                continue;
            }
        }

        std::ranges::sort(support);
        Beat beat{sample, {}, {}, support};
        if (beats.size() > segment_start && sample - beats.back().sample < refractory) {
            if (beat.supporting_leads.size() > beats.back().supporting_leads.size()) {
                beats.back() = std::move(beat);
            }
        } else {
            beats.push_back(std::move(beat));
        }
    }

    // RR is computed after any candidate replacements and starts fresh for each usable span.
    for (std::size_t i = segment_start + 1; i < beats.size(); ++i) {
        const double rr = static_cast<double>(beats[i].sample - beats[i - 1].sample) / rate;
        beats[i].rr_seconds = rr;
        beats[i].heart_rate_bpm = 60.0 / rr;
    }
}

}  // namespace

AnalysisResult fuse_leads(std::span<const LeadAnalysis> leads) {
    if (leads.size() < 2 || leads.front().analysis.quality.empty()) {
        throw std::invalid_argument("fusion requires at least two leads with samples");
    }
    const double rate = leads.front().config.sample_rate_hz;
    if (!std::isfinite(rate) || rate < 100 || rate > 2000) {
        throw std::invalid_argument("invalid sample rate for lead fusion");
    }
    const auto start = leads.front().analysis.quality.front().first_sample;
    const auto end = leads.front().analysis.quality.back().end_sample;
    std::vector<QualityInterval> usable;
    std::vector<Candidate> candidates;
    for (std::size_t lead = 0; lead < leads.size(); ++lead) {
        const auto& input = leads[lead];
        if (input.config.sample_rate_hz != rate || input.analysis.quality.empty() ||
            input.analysis.quality.front().first_sample != start || input.analysis.quality.back().end_sample != end) {
            throw std::invalid_argument("lead analyses must have a common sample clock and timeline");
        }
        auto cursor = start;
        for (const auto& interval : input.analysis.quality) {
            if (interval.first_sample != cursor || interval.end_sample <= interval.first_sample) {
                throw std::invalid_argument("lead quality intervals must cover the timeline in order");
            }
            cursor = interval.end_sample;
            if (interval.quality == Quality::usable) {
                usable.push_back(interval);
            }
        }
        for (const auto& beat : input.analysis.beats) {
            if (!usable_at(input, beat.sample)) {
                throw std::invalid_argument("beat outside usable lead signal");
            }
            candidates.push_back({beat.sample, lead});
        }
    }

    AnalysisResult fused;
    fused.quality = coverage(std::move(usable), start, end);
    std::ranges::sort(candidates, {}, &Candidate::sample);
    auto remaining = std::span<const Candidate>(candidates);
    for (const auto& interval : fused.quality) {
        if (interval.quality == Quality::usable) {
            const auto stop = std::ranges::lower_bound(remaining, interval.end_sample, {}, &Candidate::sample);
            const auto count = static_cast<std::size_t>(stop - remaining.begin());
            fuse_segment(remaining.first(count), leads, fused.beats);
            remaining = remaining.subspan(count);
        }
    }
    return fused;
}

}  // namespace ecg
