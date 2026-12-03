#pragma once

#include "ecg/analyzer.hpp"

namespace ecg {

inline constexpr char fusion_version[] = "priority-consensus/1";
inline constexpr double fusion_match_window_ms = 80.0;
inline constexpr double fusion_refractory_ms = 200.0;

struct LeadAnalysis {
    AnalyzerConfig config;
    AnalysisResult analysis;
};

// Fuse completed lead analyses on the same sample clock and timeline.
// Input order defines lead priority and the indexes stored in Beat::supporting_leads.
[[nodiscard]] AnalysisResult fuse_leads(std::span<const LeadAnalysis> leads);

}  // namespace ecg
