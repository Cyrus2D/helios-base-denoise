#ifndef HELIOS_DENOISE_STATE_MODEL_H
#define HELIOS_DENOISE_STATE_MODEL_H

#include <rcsc/player/state_denoiser.h>
#include <string>
#include <vector>

namespace denoise {

class StateModel {
public:
    enum Kind { Player, Ball, Forecast };
    StateModel(const std::string & path, Kind kind);
    std::array<float, 8> operator()(const rcsc::StateModelInput & input) const;

private:
    Kind M_kind;
    std::vector<float> M_owner, M_neighbor1, M_neighbor1_bias, M_neighbor2, M_neighbor2_bias;
    std::vector<float> M_input, M_recurrent, M_input_bias, M_recurrent_bias;
    std::vector<float> M_head, M_head_bias, M_output, M_output_bias;
};

} // namespace denoise
#endif
