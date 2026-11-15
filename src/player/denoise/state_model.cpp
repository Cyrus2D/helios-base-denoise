#include "state_model.h"

#include <algorithm>
#include <cmath>
#include <fstream>
#include <locale>
#include <stdexcept>

namespace denoise {
namespace {
float dot(const float * a, const float * b, int size)
{
    float value = 0;
    for (int i = 0; i < size; ++i) value += a[i] * b[i];
    return value;
}

float sigmoid(float x) { return 1 / (1 + std::exp(-x)); }
float silu(float x) { return x * sigmoid(x); }

void read(std::istream & in, std::vector<float> & out, int size)
{
    out.resize(size);
    for (auto & value : out)
        if (!(in >> value) || !std::isfinite(value)) throw std::runtime_error("invalid Exp4 model weights");
}
}

StateModel::StateModel(const std::string & path, Kind kind) : M_kind(kind)
{
    std::ifstream in(path);
    in.imbue(std::locale::classic());
    const char * format[] = {"exp4-player-v1", "exp4-ball-v1", "exp4-forecast-v1"};
    std::string header;
    if (!(in >> header) || header != format[kind]) throw std::runtime_error("invalid Exp4 weights: " + path);
    const int width = kind == Player ? 54 : 58;
    const int head = kind == Ball ? 67 : 64;
    const int out = kind == Player ? 3 : kind == Ball ? 8 : 16;
    if (kind != Player) read(in, M_owner, 23 * 4);
    read(in, M_neighbor1, 16 * 10); read(in, M_neighbor1_bias, 16);
    read(in, M_neighbor2, 12 * 16); read(in, M_neighbor2_bias, 12);
    read(in, M_input, 192 * width); read(in, M_recurrent, 192 * 64);
    read(in, M_input_bias, 192); read(in, M_recurrent_bias, 192);
    read(in, M_head, 48 * head); read(in, M_head_bias, 48);
    read(in, M_output, out * 48); read(in, M_output_bias, out);
    if (in >> header) throw std::runtime_error("unexpected data after Exp4 model weights");
}

std::array<float, 8> StateModel::operator()(const rcsc::StateModelInput & sample) const
{
    const int width = M_kind == Player ? 54 : 58;
    std::array<float, 67> hidden{};
    for (int t = 0; t < rcsc::StateModelInput::Window; ++t) {
        std::array<float, 58> input{};
        std::copy(sample.features[t].begin(), sample.features[t].end(), input.begin());
        const auto & context = sample.context[t];
        for (int group = 0; group < 2; ++group) {
            float * pool = input.data() + 28 + group * 13;
            int count = 0;
            for (int slot = 0; slot < 2; ++slot) {
                const float * neighbor = context.data() + (group * 2 + slot) * 10;
                if (!neighbor[7]) continue;
                ++count;
                float state[16];
                for (int i = 0; i < 16; ++i)
                    state[i] = silu(dot(neighbor, M_neighbor1.data() + 10*i, 10) + M_neighbor1_bias[i]);
                for (int i = 0; i < 12; ++i)
                    pool[i] += dot(state, M_neighbor2.data() + 16*i, 16) + M_neighbor2_bias[i];
            }
            if (count == 2) for (int i = 0; i < 12; ++i) pool[i] *= .5f;
            pool[12] = .5f * count;
        }
        if (M_kind != Player) std::copy_n(M_owner.data() + 4 * sample.owner[t], 4, input.begin() + 54);
        std::array<float, 64> next;
        const auto x = [&](int i) { return dot(input.data(), M_input.data() + i*width, width) + M_input_bias[i]; };
        const auto h = [&](int i) { return dot(hidden.data(), M_recurrent.data() + i*64, 64) + M_recurrent_bias[i]; };
        for (int i = 0; i < 64; ++i) {
            const float reset = sigmoid(x(i) + h(i));
            const float update = sigmoid(x(i+64) + h(i+64));
            const float candidate = std::tanh(x(i+128) + reset * h(i+128));
            next[i] = candidate + update * (hidden[i] - candidate);
        }
        std::copy(next.begin(), next.end(), hidden.begin());
    }
    const auto & base = sample.baseline;
    const auto & x = sample.features.back();
    const float ox = x[19]*55, oy = x[20]*55;
    const float low = sample.geometry[0], high = sample.geometry[1], available = sample.geometry[2];
    const float span = std::max(.01f, high-low);
    const float anchor = std::clamp(std::hypot(base[0]-ox, base[1]-oy), low, high);
    const int head = M_kind == Ball ? 67 : 64;
    if (M_kind == Ball) {
        hidden[64] = span / 3; hidden[65] = (anchor-low) / span; hidden[66] = available;
    }
    float state[48];
    for (int i = 0; i < 48; ++i) state[i] = silu(dot(hidden.data(), M_head.data()+i*head, head) + M_head_bias[i]);
    std::array<float, 8> delta{}, output{};
    const int offset = M_kind == Forecast && sample.controlled ? 8 : 0;
    for (int i = 0; i < (M_kind == Player ? 3 : 8); ++i)
        delta[i] = std::tanh(dot(state, M_output.data()+(i+offset)*48, 48) + M_output_bias[i+offset]);
    constexpr float Pi = 3.14159265358979323846f;
    if (M_kind == Player) {
        const float angle = std::atan2(base[3], base[2]) + Pi * delta[2];
        output = {base[0]+1.5f*delta[0], base[1]+1.5f*delta[1], std::cos(angle), std::sin(angle)};
    }
    else {
        constexpr float bounds[] = {4, 4, 2, 2, 5, 5, 3, 3};
        for (int i = 0; i < 8; ++i) output[i] = base[i] + bounds[i]*delta[i];
        if (M_kind == Ball && available > 0) {
            const float radius = std::clamp(anchor + span*delta[0], low, high);
            const float angle = std::atan2(x[24], x[23]) + std::atan2(x[14], x[13]) + Pi/360 * delta[1];
            output[0] = ox + radius*std::cos(angle); output[1] = oy + radius*std::sin(angle);
        }
    }
    return output;
}

} // namespace denoise
