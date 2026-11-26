#ifndef HELIOS_GAUSSIAN_PLAYER_MODEL_H
#define HELIOS_GAUSSIAN_PLAYER_MODEL_H

#include <rcsc/player/world_model.h>

#include <array>
#include <memory>
#include <string>
#include <vector>

namespace rcsc { class VisualSensor; }

// Exp6 GRU with the same eight-frame feature layout as extract_windows.cpp.
class GaussianPlayerModel {
public:
    static constexpr int HISTORY = 8;
    static constexpr int FEATURES = 14;
    using Window = std::array< std::array<float, FEATURES>, HISTORY >;

    explicit GaussianPlayerModel( const std::string & weights_path );
    ~GaussianPlayerModel();

    std::vector<rcsc::Vector2D> predict( const std::vector<Window> & windows ) const;
    std::vector<rcsc::WorldModel::PlayerPositionCorrection>
    update( const rcsc::WorldModel & wm, const rcsc::VisualSensor & see, bool gaussian );

private:
    struct Impl;
    std::unique_ptr<Impl> M_impl;
};

#endif
