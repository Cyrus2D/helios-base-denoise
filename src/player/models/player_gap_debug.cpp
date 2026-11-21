#include "player_gap_debug.h"
#include <rcsc/player/player_agent.h>
#include <rcsc/player/player_config.h>
#include <rcsc/player/world_model.h>
#include <rcsc/player/debug_client.h>
#include <rcsc/common/logger.h>
#include <rcsc/geom/rect_2d.h>
#include <algorithm>
#include <cmath>
#include <iomanip>
#include <sstream>
#include <set>

namespace models {
namespace {
constexpr const char * STOCK = "#ff9f1c";
constexpr const char * USED = "#00d5ff";
constexpr double RADIUS = 0.30; // Fixed marker size, never uncertainty/kickability.
bool validPosition( const rcsc::Vector2D & p )
{ return p.isValid() && std::isfinite( p.x ) && std::isfinite( p.y ); }
int number( const std::string & target )
{
    const auto colon = target.find( ':' );
    if ( colon == std::string::npos ) return 0;
    const auto value = target.substr( colon + 1 );
    if ( value.empty() || value.size() > 2
         || ! std::all_of( value.begin(), value.end(), []( char c ) { return c >= '0' && c <= '9'; } ) ) return 0;
    const int n = std::stoi( value );
    return n >= 1 && n <= 11 ? n : 0;
}
}

bool PlayerGapDebug::valid() const
{
    if ( mode != "off" && mode != "live" && mode != "dlog" && mode != "both" ) return false;
    if ( target == "all" ) return true;
    return number( target ) != 0
        && ( target.substr( 0, target.find( ':' ) ) == "teammate"
             || target.substr( 0, target.find( ':' ) ) == "opponent" );
}

void PlayerGapDebug::draw( rcsc::PlayerAgent & agent, const std::string & model_mode,
                          const std::string & count_policy ) const
{
    using namespace rcsc;
    if ( mode == "off" ) return;
    const auto & wm = agent.world();
    const auto & frame = wm.playerPredictionFrame();
    const bool current = frame.cycle == wm.time().cycle() && frame.stopped == wm.time().stopped();
    auto & dc = agent.debugClient();
    std::ostringstream banner;
    const std::set< const AbstractPlayerObject * > unique( wm.allPlayers().begin(), wm.allPlayers().end() );
    auto no_duplicates = []( const auto & list ) {
        std::set< const void * > seen;
        for ( const auto * p : list ) if ( ! seen.insert( p ).second ) return false;
        return true;
    };
    const bool cache_ok = no_duplicates( wm.allPlayers() ) && no_duplicates( wm.ourPlayers() )
        && no_duplicates( wm.theirPlayers() ) && no_duplicates( wm.teammatesFromSelf() )
        && no_duplicates( wm.opponentsFromSelf() ) && no_duplicates( wm.teammatesFromBall() )
        && no_duplicates( wm.opponentsFromBall() );
    banner << "GAP revision=cache-v2 cache=" << wm.allPlayers().size() << "/" << unique.size() << " observer=" << ( wm.ourSide() == LEFT ? 'l' : 'r' ) << wm.self().unum()
           << " mode=" << model_mode << " count=" << count_policy
           << " cache_ok=" << cache_ok << " orange-circle=original cyan-square=USED line=correction"
           << " target=" << target << " status=" << ( current ? frame.status : "off" );
    if ( live() )
    {
        dc.clearDrawings(); // Dedicated inspector; no planner lines competing for shape limits.
        dc.setMaxPacketSize( 7800 ); // SoccerWindow's receive buffer is 8192 bytes.
        dc.setMessage( banner.str() );
    }
    if ( file() ) dlog.addText( Logger::WORLD, "[GAP] %s", banner.str().c_str() );

    auto draw_list = [&]( const PlayerObject::List & list ) {
        for ( const auto & p : list )
        {
            if ( p.unum() < 1 || p.unum() > 11 || p.side() == NEUTRAL || ! p.posValid()
                 || ! validPosition( p.trackedPos() ) || ! validPosition( p.pos() ) ) continue;
            const bool teammate = p.side() == wm.ourSide();
            if ( target != "all"
                 && ( p.unum() != number( target )
                      || teammate != ( target.substr( 0, target.find( ':' ) ) == "teammate" ) ) ) continue;
            const PlayerPositionPrediction * rec = nullptr;
            if ( current ) for ( const auto & r : frame.players )
                if ( r.side == p.side() && r.unum == p.unum()
                     && r.stock_count == p.trackedPosCount() && r.stock == p.trackedPos() ) { rec = &r; break; }
            const auto & raw = p.trackedPos();
            const auto & used = p.pos();
            const bool applied = p.hasPositionPrediction();
            const char * status = applied ? "APPLY" : model_mode == "off" ? "WM:off" : rec && rec->eligible
                ? ( rec->selected ? "SHADOW" : "WM:gated" )
                : p.trackedPosCount() == 0 ? "WM:fresh" : "WM:unavailable";
            const std::string name = ( teammate ? "t" : "o" ) + std::to_string( p.unum() );
            std::ostringstream comment;
            comment << name << ' ' << status << " pc=" << p.trackedPosCount() << '>' << p.posCount();
            if ( rec && rec->eligible ) comment << " a=" << rec->named_age << " s=" << std::fixed << std::setprecision( 2 ) << rec->score;
            const Rect2D marker = Rect2D::from_center( used, 2 * RADIUS, 2 * RADIUS );
            if ( live() )
            {
                dc.addCircle( raw, RADIUS, STOCK );
                dc.addRectangle( marker, USED );
                if ( raw.dist2( used ) > 1.0e-12 ) dc.addLine( raw, used, USED );
                dc.addComment( &p, "%s", comment.str().c_str() );
            }
            if ( file() )
            {
                dlog.addCircle( Logger::WORLD, raw, RADIUS, STOCK );
                dlog.addRect( Logger::WORLD, marker, USED );
                if ( raw.dist2( used ) > 1.0e-12 ) dlog.addLine( Logger::WORLD, raw, used, USED );
                dlog.addMessage( Logger::WORLD, used + Vector2D( .45, -.45 ), comment.str().c_str(), USED );
                std::ostringstream detail;
                detail << std::fixed << std::setprecision( 4 ) << "[GAP] " << comment.str()
                       << " raw=(" << raw.x << ',' << raw.y << ") used=(" << used.x << ',' << used.y
                       << ") shift=" << raw.dist( used );
                if ( rec && rec->eligible && validPosition( rec->predicted ) )
                    detail << " proposal=(" << rec->predicted.x << ',' << rec->predicted.y << ") score=" << rec->score;
                dlog.addText( Logger::WORLD, "%s", detail.str().c_str() );
            }
        }
    };
    draw_list( wm.teammateObjects() );
    draw_list( wm.opponentObjects() );
}
}
