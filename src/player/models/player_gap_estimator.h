#ifndef HELIOS_MODELS_PLAYER_GAP_ESTIMATOR_H
#define HELIOS_MODELS_PLAYER_GAP_ESTIMATOR_H
#include "model_runtime.h"
#include <rcsc/player/player_prediction.h>
#include <array>
#include <deque>

namespace rcsc { class VisualSensor; class BodySensor; }
namespace models {
class PlayerGapEstimator {
public:
    explicit PlayerGapEstimator( const std::string & directory, bool log_features );
    rcsc::PlayerPredictionFrame update( const rcsc::WorldModel &, const rcsc::VisualSensor &, const rcsc::BodySensor & );
    const std::string & bundleId() const { return M_model.bundleId(); }
private:
    struct History {
        long named=-1,velocity=-1,body=-1;
        rcsc::Vector2D anchor{0,0},vel{0,0},mean_move{0,0};
        double body_cos=0,body_sin=0;
        bool mean_known=false;
        std::deque<std::array<float,51>> frames;
    };
    RecurrentModel M_model;
    std::array<History,23> M_history{};
    long M_last=-1;
    long M_first_playon=-1;
    std::array<long,23> M_previous_named{};
    bool M_log_features=false;
    bool M_failed=false;
    rcsc::Vector2D M_last_self{ rcsc::Vector2D::INVALIDATED };
    void reset();
};
}
#endif
