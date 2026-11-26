#include "gaussian_player_model.h"

#include <rcsc/common/server_param.h>
#include <rcsc/player/visual_sensor.h>

#include <Eigen/Core>

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <fstream>
#include <iterator>
#include <stdexcept>

namespace {

using rcsc::Vector2D;
constexpr int HIDDEN = 40;
constexpr int GATES = 3 * HIDDEN;
constexpr double RADIANS = 3.14159265358979323846 / 180.;
constexpr double MIN_RANGE = 5.;
constexpr double MAX_SHIFT = .25;

struct PositionFilter {
    Eigen::Vector4d state = Eigen::Vector4d::Zero();
    Eigen::Matrix4d covariance = Eigen::Matrix4d::Zero();

    void reset( const Vector2D & pos, double variance )
    {
        state << pos.x, pos.y, 0., 0.;
        covariance.setZero();
        covariance.diagonal() << variance, variance, .45*.45, .45*.45;
    }

    void predict()
    {
        Eigen::Matrix4d transition = Eigen::Matrix4d::Identity();
        transition(0, 2) = transition(1, 3) = 1.;
        state = transition * state;
        covariance = transition * covariance * transition.transpose();
        constexpr double q = .20*.20;
        for ( int i = 0; i < 2; ++i )
        {
            covariance(i, i) += .25*q;
            covariance(i, i+2) += .5*q;
            covariance(i+2, i) += .5*q;
            covariance(i+2, i+2) += q;
        }
    }

    void measure( const Vector2D & pos, const Vector2D & axis, double variance )
    {
        const Eigen::Vector4d observation( axis.x, axis.y, 0., 0. );
        const Eigen::Vector4d projected = covariance * observation;
        const Eigen::Vector4d gain = projected / ( variance + observation.dot( projected ) );
        state += gain * ( pos.innerProduct( axis ) - observation.dot( state ) );
        covariance -= gain * projected.transpose();
    }
};

struct Sample {
    Vector2D pos, velocity, ray, kalman_delta;
    double distance = 0., sigma = 0.;
    bool direct = false, teammate = false;
};

struct Track {
    std::array<Sample, GaussianPlayerModel::HISTORY> samples;
    PositionFilter filter;
    long last_cycle = -2;
    int length = 0;
};

template<typename Derived>
void readTensor( std::istream & in, Eigen::MatrixBase<Derived> & tensor )
{
    // The checkpoint uses row-major, little-endian IEEE 754 float32.
    for ( Eigen::Index row = 0; row < tensor.rows(); ++row )
    {
        for ( Eigen::Index col = 0; col < tensor.cols(); ++col )
        {
            unsigned char bytes[4];
            if ( ! in.read( reinterpret_cast<char *>( bytes ), sizeof( bytes ) ) )
            {
                throw std::runtime_error( "truncated Exp6 weights" );
            }
            const std::uint32_t bits = std::uint32_t( bytes[0] )
                | ( std::uint32_t( bytes[1] ) << 8 )
                | ( std::uint32_t( bytes[2] ) << 16 )
                | ( std::uint32_t( bytes[3] ) << 24 );
            float value;
            static_assert( sizeof( value ) == sizeof( bits ), "expected float32" );
            std::memcpy( &value, &bits, sizeof( value ) );
            if ( ! std::isfinite( value ) ) throw std::runtime_error( "invalid Exp6 weight" );
            tensor( row, col ) = value;
        }
    }
}

double logged( double value )
{
    // Training used four-decimal CSV values.
    return std::nearbyint( value * 10000. ) / 10000.;
}

Vector2D logged( const Vector2D & value )
{
    return Vector2D( logged( value.x ), logged( value.y ) );
}

bool valid( const Vector2D & value )
{
    return value.isValid() && std::isfinite( value.x ) && std::isfinite( value.y );
}

bool matchesTrainingSensor( const rcsc::ServerParam & sp )
{
    return sp.synchMode() && sp.fullView() && ( sp.seeNoFadeUnum() || sp.seeNoFadeAll() )
        && ! sp.seeNoiseFree() && ! sp.seeNoQuantization() && sp.playerSayMsgSize() == 0
        && std::abs( sp.distNoiseRate() - .0125 ) < 1.e-8
        && std::abs( sp.focusDistNoiseRate() - .0125 ) < 1.e-8;
}

} // namespace

struct GaussianPlayerModel::Impl {
    Eigen::MatrixXf input_weights{GATES, FEATURES}, recurrent_weights{GATES, HIDDEN};
    Eigen::VectorXf input_bias{GATES}, recurrent_bias{GATES};
    Eigen::MatrixXf dense_weights{HIDDEN, HIDDEN}, output_weights{3, HIDDEN};
    Eigen::VectorXf dense_bias{HIDDEN}, output_bias{3};
    std::array<Track, 22> tracks;
    long last_cycle = -2;
};

GaussianPlayerModel::GaussianPlayerModel( const std::string & path )
    : M_impl( std::make_unique<Impl>() )
{
    std::ifstream input( path, std::ios::binary );
    char magic[8];
    if ( ! input.read( magic, sizeof( magic ) ) || std::memcmp( magic, "E6GRU001", 8 ) != 0 )
    {
        throw std::runtime_error( "cannot read Exp6 player weights: " + path );
    }
    readTensor( input, M_impl->input_weights );
    readTensor( input, M_impl->recurrent_weights );
    readTensor( input, M_impl->input_bias );
    readTensor( input, M_impl->recurrent_bias );
    readTensor( input, M_impl->dense_weights );
    readTensor( input, M_impl->dense_bias );
    readTensor( input, M_impl->output_weights );
    readTensor( input, M_impl->output_bias );
    if ( input.peek() != std::char_traits<char>::eof() )
    {
        throw std::runtime_error( "extra data in Exp6 player weights: " + path );
    }
}

GaussianPlayerModel::~GaussianPlayerModel() = default;

std::vector<Vector2D>
GaussianPlayerModel::predict( const std::vector<Window> & windows ) const
{
    if ( windows.empty() ) return {};

    const auto count = static_cast<Eigen::Index>( windows.size() );
    Eigen::MatrixXf state = Eigen::MatrixXf::Zero( HIDDEN, count );
    Eigen::MatrixXf input( FEATURES, count );
    Eigen::MatrixXf visual( GATES, count ), recurrent( GATES, count );
    Eigen::ArrayXXf reset( HIDDEN, count ), update( HIDDEN, count ), candidate( HIDDEN, count );
    const auto & model = *M_impl;

    // PyTorch GRU gate order is reset, update, candidate.
    for ( int t = 0; t < HISTORY; ++t )
    {
        for ( Eigen::Index i = 0; i < count; ++i )
        {
            input.col( i ) = Eigen::Map<const Eigen::VectorXf>( windows[i][t].data(), FEATURES );
        }
        visual.noalias() = model.input_weights * input;
        visual.colwise() += model.input_bias;
        recurrent.noalias() = model.recurrent_weights * state;
        recurrent.colwise() += model.recurrent_bias;
        reset = 1.f / ( 1.f + ( -( visual.topRows( HIDDEN ) + recurrent.topRows( HIDDEN ) ).array() ).exp() );
        update = 1.f / ( 1.f + ( -( visual.middleRows( HIDDEN, HIDDEN )
                                    + recurrent.middleRows( HIDDEN, HIDDEN ) ).array() ).exp() );
        candidate = ( visual.bottomRows( HIDDEN ).array() + reset * recurrent.bottomRows( HIDDEN ).array() ).tanh();
        state.array() = update * state.array() + ( 1.f - update ) * candidate;
    }

    Eigen::MatrixXf dense = ( model.dense_weights * state ).colwise() + model.dense_bias;
    dense.array() /= 1.f + ( -dense.array() ).exp();
    const Eigen::MatrixXf output = ( model.output_weights * dense ).colwise() + model.output_bias;
    std::vector<Vector2D> corrections;
    corrections.reserve( windows.size() );
    for ( Eigen::Index i = 0; i < count; ++i )
    {
        const float trust = 1.f / ( 1.f + std::exp( -( output(0, i) + 1.4f ) ) );
        corrections.emplace_back( trust * input(9, i) + 2.f * std::tanh( output(1, i) ),
                                  trust * input(10, i) + 2.f * std::tanh( output(2, i) ) );
    }
    return corrections;
}

std::vector<rcsc::WorldModel::PlayerPositionCorrection>
GaussianPlayerModel::update( const rcsc::WorldModel & wm, const rcsc::VisualSensor & see,
                             const bool gaussian )
{
    using rcsc::WorldModel;
    auto & impl = *M_impl;
    const long cycle = wm.time().cycle();
    if ( ! gaussian || ! matchesTrainingSensor( rcsc::ServerParam::i() )
         || wm.gameMode().type() != rcsc::GameMode::PlayOn
         || wm.time().stopped() != 0 || wm.seeTime() != wm.time()
         || wm.seePlayerRecordTime() != wm.time() )
    {
        impl.last_cycle = -2;
        return {};
    }
    if ( impl.last_cycle + 1 != cycle )
    {
        for ( auto & track : impl.tracks ) track.last_cycle = -2;
    }
    impl.last_cycle = cycle;

    std::array<const WorldModel::SeePlayerRecord *, 22> named{};
    std::array<bool, 22> duplicate{};
    for ( const auto & rec : wm.seePlayerRecords() )
    {
        if ( ( rec.list_ != 0 && rec.list_ != 2 ) || rec.unum_ < 1 || rec.unum_ > 11 ) continue;
        const int id = ( rec.list_ == 0 ? 11 : 0 ) + rec.unum_ - 1;
        duplicate[id] |= named[id] != nullptr;
        named[id] = &rec;
    }

    struct Pending {
        WorldModel::PlayerPositionCorrection correction;
        Vector2D ray, tangent;
    };
    std::vector<Pending> pending;
    std::vector<Window> windows;
    pending.reserve( 21 );
    windows.reserve( 21 );
    const double focus = logged( wm.self().focusDist() );
    const double focus_dir = logged( wm.self().focusDir().degree() );
    for ( std::size_t id = 0; id < named.size(); ++id )
    {
        const auto * rec = named[id];
        if ( ! rec || duplicate[id] || ! valid( rec->pos_ ) || ! valid( rec->rpos_ ) ) continue;
        const bool teammate = rec->list_ == 2;
        const auto & players = teammate ? see.teammates() : see.opponents();
        if ( rec->index_ < 0 || static_cast<std::size_t>( rec->index_ ) >= players.size() ) continue;
        const auto & raw = *std::next( players.begin(), rec->index_ );
        if ( raw.unum_ != rec->unum_ || ! std::isfinite( raw.dist_ ) || raw.dist_ < 0.
             || ! std::isfinite( raw.dir_ ) ) continue;

        const double distance = logged( raw.dist_ );
        const Vector2D pos = logged( rec->pos_ );
        const Vector2D relative = logged( rec->rpos_ );
        const double length = relative.r();
        const Vector2D ray = length > 1.e-4 ? relative / length : Vector2D( 1., 0. );
        const Vector2D tangent( -ray.y, ray.x );
        const bool direct = raw.has_vel_ && valid( rec->vel_ );
        const Vector2D velocity = direct ? logged( rec->vel_ ) : Vector2D( 0., 0. );
        const double angle = ( logged( raw.dir_ ) - focus_dir ) * RADIANS;
        const double focus_to_target = focus > 0.
            ? std::hypot( distance * std::cos( angle ) - focus, distance * std::sin( angle ) )
            : distance;
        const double sigma = .0125 * ( distance + focus_to_target );
        const double radial_var = sigma*sigma + .04*.04;
        const double tangent_std = .008*distance;
        const double tangent_var = tangent_std*tangent_std + .04*.04;

        auto & track = impl.tracks[id];
        if ( track.last_cycle + 1 == cycle )
        {
            track.filter.predict();
            track.filter.measure( pos, ray, radial_var );
            track.filter.measure( pos, tangent, tangent_var );
        }
        else
        {
            track.length = 0;
            track.filter.reset( pos, radial_var );
        }
        const auto & state = track.filter.state;
        const Vector2D kalman_delta = Vector2D( state[0], state[1] ) - pos;
        track.samples[cycle % HISTORY] = { pos, velocity, ray, kalman_delta, distance, sigma, direct, teammate };
        track.length = std::min( track.length + 1, HISTORY );
        track.last_cycle = cycle;

        if ( distance < MIN_RANGE ) continue;

        Window window{};
        for ( int i = HISTORY - track.length; i < HISTORY; ++i )
        {
            const auto & s = track.samples[( cycle - HISTORY + 1 + i ) % HISTORY];
            const Vector2D displacement = s.pos - pos;
            const double values[FEATURES] = {
                displacement.innerProduct( ray )/3., displacement.innerProduct( tangent )/3.,
                s.velocity.innerProduct( ray ), s.velocity.innerProduct( tangent ), s.direct ? 1. : 0.,
                s.distance / 50., s.sigma, s.ray.innerProduct( ray ), s.ray.innerProduct( tangent ),
                s.kalman_delta.innerProduct( ray ), s.kalman_delta.innerProduct( tangent ),
                s.teammate ? 1. : 0., 1., double( HISTORY - 1 - i ) / HISTORY
            };
            std::copy_n( values, FEATURES, window[i].begin() );
        }
        windows.push_back( window );
        pending.push_back( {{ teammate ? wm.ourSide() : wm.theirSide(), rec->unum_, rec->pos_, {} },
                            ray, tangent} );
    }

    const auto predictions = predict( windows );
    std::vector<WorldModel::PlayerPositionCorrection> result;
    result.reserve( pending.size() );
    for ( std::size_t i = 0; i < pending.size(); ++i )
    {
        const auto & p = pending[i];
        Vector2D delta = p.ray * predictions[i].x + p.tangent * predictions[i].y;
        const double size = delta.r();
        if ( ! std::isfinite( size ) || size == 0. ) continue;
        if ( size > MAX_SHIFT ) delta *= MAX_SHIFT / size;
        auto correction = p.correction;
        correction.delta = delta;
        result.push_back( correction );
    }
    return result;
}
