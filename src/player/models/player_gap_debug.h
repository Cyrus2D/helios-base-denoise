#ifndef HELIOS_MODELS_PLAYER_GAP_DEBUG_H
#define HELIOS_MODELS_PLAYER_GAP_DEBUG_H
#include <string>

namespace rcsc { class PlayerAgent; }
namespace models {
//! Observation-only display, independent of inference and decision state.
struct PlayerGapDebug {
    std::string mode = "off"; //!< off, live, dlog, both
    std::string target = "all"; //!< all, teammate:N, opponent:N
    bool valid() const;
    bool live() const { return mode == "live" || mode == "both"; }
    bool file() const { return mode == "dlog" || mode == "both"; }
    void draw( rcsc::PlayerAgent &, const std::string & model_mode,
               const std::string & count_policy ) const;
};
}
#endif
