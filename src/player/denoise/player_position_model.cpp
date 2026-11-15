#include "player_position_model.h"

#include <algorithm>
#include <cmath>
#include <fstream>
#include <locale>
#include <stdexcept>

namespace denoise {
namespace {
float sigmoid(float value)
{
    return 1 / (1 + std::exp(-value));
}

float silu(float value)
{
    return value * sigmoid(value);
}

template <std::size_t N>
float dot(const std::array<float, N> & a, const std::array<float, N> & b)
{
    float value = 0;
    for (std::size_t i = 0; i < N; ++i) value += a[i] * b[i];
    return value;
}

void read(std::istream & input, float & value)
{
    if (!(input >> value) || !std::isfinite(value))
        throw std::runtime_error("invalid or incomplete Step 26 weights");
}

template <typename T, std::size_t N>
void read(std::istream & input, std::array<T, N> & values)
{
    for (auto & value : values) read(input, value);
}
} // namespace

PlayerPositionModel::PlayerPositionModel(const std::string & path)
{
    std::ifstream input(path);
    input.imbue(std::locale::classic());
    std::string format;
    if (!(input >> format) || format != "exp3-player-position-polar-v1")
        throw std::runtime_error("cannot read Step 26 weights from " + path);
    read(input, M_identity);
    read(input, M_neighbor_first);
    read(input, M_neighbor_first_bias);
    read(input, M_neighbor_second);
    read(input, M_neighbor_second_bias);
    read(input, M_input);
    read(input, M_hidden);
    read(input, M_input_bias);
    read(input, M_hidden_bias);
    read(input, M_readout);
    read(input, M_readout_bias);
    read(input, M_range);
    read(input, M_range_bias);
    read(input, M_bearing);
    read(input, M_bearing_bias);
    if (input >> format) throw std::runtime_error("unexpected data after Step 26 weights");
}

rcsc::Vector2D PlayerPositionModel::operator()(const rcsc::PlayerPositionInput & sample) const
{
    std::array<float, Hidden> state{};
    for (int t = 0; t < rcsc::PlayerPositionInput::Window; ++t) {
        std::array<float, Inputs> input{};
        std::copy(sample.features[t].begin(), sample.features[t].end(), input.begin());
        std::copy(M_identity[sample.unum].begin(), M_identity[sample.unum].end(), input.begin() + 51);
        if (t < rcsc::PlayerPositionInput::Window - 1) {
            const auto & context = sample.context[t];
            std::copy_n(context.begin(), 7, input.begin() + 16);
            for (int group = 0; group < 2; ++group) {
                float * encoded = input.data() + 23 + group * 14;
                int count = 0;
                for (int slot = 0; slot < 2; ++slot) {
                    std::array<float, 7> player;
                    std::copy_n(context.begin() + 7 * (1 + group * 2 + slot), 7, player.begin());
                    if (player[5] == 0) continue;
                    ++count;
                    std::array<float, 16> first;
                    for (int i = 0; i < 16; ++i)
                        first[i] = silu(dot(player, M_neighbor_first[i]) + M_neighbor_first_bias[i]);
                    for (int i = 0; i < 13; ++i)
                        encoded[i] += dot(first, M_neighbor_second[i]) + M_neighbor_second_bias[i];
                }
                if (count == 2) for (int i = 0; i < 13; ++i) encoded[i] *= .5f;
                encoded[13] = .5f * count;
            }
        }

        std::array<float, Hidden> next;
        for (int i = 0; i < Hidden; ++i) {
            const int z = i + Hidden, n = z + Hidden;
            const float reset = sigmoid(dot(input, M_input[i]) + M_input_bias[i]
                                        + dot(state, M_hidden[i]) + M_hidden_bias[i]);
            const float update = sigmoid(dot(input, M_input[z]) + M_input_bias[z]
                                         + dot(state, M_hidden[z]) + M_hidden_bias[z]);
            const float candidate = std::tanh(dot(input, M_input[n]) + M_input_bias[n]
                                              + reset * (dot(state, M_hidden[n]) + M_hidden_bias[n]));
            next[i] = candidate + update * (state[i] - candidate);
        }
        state = next;
    }

    const float width = std::max(.01, sample.high - sample.low);
    std::array<float, Hidden + 3> head{};
    std::copy(state.begin(), state.end(), head.begin());
    head[Hidden + 1] = (sample.center - (sample.low + sample.high) / 2) / width;
    head[Hidden + 2] = width / 3;
    std::array<float, Hidden> readout;
    for (int i = 0; i < Hidden; ++i)
        readout[i] = silu(dot(head, M_readout[i]) + M_readout_bias[i]);
    const double range = std::clamp(sample.center + std::tanh(dot(readout, M_range) + M_range_bias) * width,
                                    sample.low, sample.high);
    constexpr double Pi = 3.14159265358979323846;
    constexpr double HalfStep = Pi / 360;
    const double delta = std::remainder(sample.bearing - sample.raw_bearing, 2 * Pi);
    const double angle = sample.bearing + std::clamp(delta + HalfStep * std::tanh(dot(head, M_bearing)
                                                      + M_bearing_bias), -HalfStep, HalfStep) - delta;
    if (!std::isfinite(range) || !std::isfinite(angle)) return rcsc::Vector2D(rcsc::Vector2D::INVALIDATED);
    return rcsc::Vector2D(range * std::cos(angle), range * std::sin(angle));
}

} // namespace denoise
