#ifndef HELIOS_DENOISE_PLAYER_POSITION_MODEL_H
#define HELIOS_DENOISE_PLAYER_POSITION_MODEL_H

#include <rcsc/player/player_position_denoiser.h>

#include <array>
#include <string>

namespace denoise {

class PlayerPositionModel {
public:
    explicit PlayerPositionModel(const std::string & path);
    rcsc::Vector2D operator()(const rcsc::PlayerPositionInput & input) const;

private:
    template <int Out, int In>
    using Matrix = std::array<std::array<float, In>, Out>;
    static constexpr int Hidden = 64, Inputs = 55;
    Matrix<12, 4> M_identity{};
    Matrix<16, 7> M_neighbor_first{};
    std::array<float, 16> M_neighbor_first_bias{};
    Matrix<13, 16> M_neighbor_second{};
    std::array<float, 13> M_neighbor_second_bias{};
    Matrix<3 * Hidden, Inputs> M_input{};
    Matrix<3 * Hidden, Hidden> M_hidden{};
    std::array<float, 3 * Hidden> M_input_bias{}, M_hidden_bias{};
    Matrix<Hidden, Hidden + 3> M_readout{};
    std::array<float, Hidden> M_readout_bias{}, M_range{};
    float M_range_bias = 0;
    std::array<float, Hidden + 3> M_bearing{};
    float M_bearing_bias = 0;
};

} // namespace denoise

#endif
