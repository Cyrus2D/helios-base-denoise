#ifndef HELIOS_DENOISE_DEBUG_OVERLAY_H
#define HELIOS_DENOISE_DEBUG_OVERLAY_H
#include <string>
namespace rcsc { class PlayerAgent; }
namespace denoise {
// Visualization only. Never modifies model inputs or the decision world model.
struct DebugOverlay {
    std::string mode = "off";
    std::string target = "nearest";
    int observer = 0;
    double velocity_scale = 3.0;
    bool valid() const;
    void draw(rcsc::PlayerAgent & agent) const;
};
}
#endif
