#include "debug_overlay.h"
#include <rcsc/player/player_agent.h>
#include <rcsc/player/world_model.h>
#include <rcsc/player/player_config.h>
#include <rcsc/player/debug_client.h>
#include <rcsc/player/visual_sensor.h>
#include <rcsc/common/logger.h>
#include <rcsc/common/player_type.h>
#include <rcsc/common/server_param.h>
#include <algorithm>
#include <array>
#include <cmath>
#include <iomanip>
#include <sstream>
#include <vector>

namespace denoise {
namespace {
using namespace rcsc;
using State = WorldModel::DenoiseDebugState;
constexpr const char * STOCK = "#888888";
constexpr const char * USED = "#00bfff";
constexpr const char * MODEL = "#b455ff";
constexpr const char * TRUTH = "#00a040";
int targetNumber(const std::string & target) {
    const auto colon = target.find(':');
    if (colon == std::string::npos) return 0;
    const auto number = target.substr(colon+1);
    if (number.empty() || number.size()>2
        || !std::all_of(number.begin(),number.end(),[](char c){return c>='0'&&c<='9';})) return 0;
    return std::stoi(number);
}
int idOf(const AbstractPlayerObject & p) { return p.unum() + (p.side()==RIGHT ? 11 : 0); }
State stateOf(const PlayerObject & p) {
    State s;
    if(p.posValid()) s.pos=p.pos();
    if(p.velValid()) s.vel=p.vel();
    s.body=p.body().degree();s.body_valid=p.bodyValid();
    s.pos_count=p.posCount();s.vel_count=p.velCount();s.body_count=p.bodyCount();
    return s;
}
State ballState(const WorldModel & wm) {
    State s;
    if(wm.ball().posValid()) s.pos=wm.ball().pos();
    if(wm.ball().velValid()) s.vel=wm.ball().vel();
    s.pos_count=wm.ball().posCount();s.vel_count=wm.ball().velCount();
    return s;
}
std::string scalar(double v) { std::ostringstream o;o<<std::fixed<<std::setprecision(3)<<v;return o.str(); }
std::string vectorText(const Vector2D & p) {
    return p.isValid() ? "("+scalar(p.x)+","+scalar(p.y)+")" : "n/a";
}
std::string stateText(const State & s,bool body) {
    std::ostringstream o;
    o<<"p="<<vectorText(s.pos)<<" v="<<vectorText(s.vel);
    if(body) o<<" body="<<(s.body_valid?scalar(s.body):"n/a");
    o<<" ages="<<s.pos_count<<"/"<<s.vel_count;
    if(body)o<<"/"<<s.body_count;
    return o.str();
}
std::string errorText(const State & s,const State & truth,bool body) {
    std::string out="ep="+(s.pos.isValid()&&truth.pos.isValid()?scalar(s.pos.dist(truth.pos)):"n/a");
    out+=" ev="+(s.vel.isValid()&&truth.vel.isValid()?scalar(s.vel.dist(truth.vel)):"n/a");
    if(body)out+=" eb="+(s.body_valid&&truth.body_valid?scalar(std::abs(AngleDeg(s.body-truth.body).degree())):"n/a");
    return out;
}
void arrow(DebugClient & dc,const Vector2D & p,const Vector2D & v,double scale,const char * color) {
    if(!p.isValid()||!v.isValid()||v.r()<.001)return;
    const Vector2D end=p+v*scale;
    dc.addLine(p,end,color);
    const double head=std::min(.25,(end-p).r()*.3);
    dc.addLine(end,end+Vector2D::polar2vector(head,v.th()+150),color);
    dc.addLine(end,end+Vector2D::polar2vector(head,v.th()-150),color);
}
void drawState(DebugClient & dc,const State & s,double radius,double scale,const char * color,bool detail) {
    if(!s.pos.isValid())return;
    dc.addCircle(s.pos,radius,color);
    if(!detail)return;
    arrow(dc,s.pos,s.vel,scale,color);
    if(s.body_valid)dc.addLine(s.pos,s.pos+Vector2D::polar2vector(.8,AngleDeg(s.body)),color);
}
struct Raw { double distance=-1;bool body=false; };
Raw rawOf(const PlayerAgent & a,const PlayerObject * p) {
    Raw result;
    if(a.visualSensor().time()!=a.world().time())return result;
    if(!p) {
        if(!a.visualSensor().balls().empty())result.distance=a.visualSensor().balls().front().dist_;
    } else {
        const auto & list=p->side()==a.world().ourSide()?a.visualSensor().teammates():a.visualSensor().opponents();
        for(const auto & r:list)if(r.unum_==p->unum()) {
            result.distance=r.dist_;result.body=r.body_!=VisualSensor::DIR_ERR;break;
        }
    }
    return result;
}
std::string appliedStatus(bool enabled,bool ready,bool apply,bool used,double distance,double guard) {
    if(!enabled)return "off";
    if(!ready)return "unavailable:warmup/ineligible";
    if(used)return "applied";
    if(!apply)return "shadow";
    if(distance>=0&&distance<guard)return "protected:range<"+scalar(guard);
    return "not-applied";
}
}

bool DebugOverlay::valid() const {
    if(mode!="off"&&mode!="focus"&&mode!="overview")return false;
    if(observer<0||observer>11||!std::isfinite(velocity_scale)||velocity_scale<=0||velocity_scale>10)return false;
    if(target=="nearest"||target=="ball")return true;
    int n=targetNumber(target);
    return n>=1&&n<=11&&(target.substr(0,target.find(':'))=="teammate"||target.substr(0,target.find(':'))=="opponent");
}

void DebugOverlay::draw(rcsc::PlayerAgent & agent) const {
    using namespace rcsc;
    const auto & wm=agent.world();
    if(mode=="off"||(observer&&wm.self().unum()!=observer)
       ||(!agent.config().debugServerConnect()&&!agent.config().debugServerLogging())
       ||wm.denoiseDebugTime()!=wm.time())return;
    auto & dc=agent.debugClient();
    dc.clearDrawings(); // Dedicated inspector view; retain behavior messages/comments.
    dc.setMaxPacketSize(7800); // Viewer currently receives into an 8192-byte buffer.
    const auto & options=wm.stateModelOptions();
    std::vector<const PlayerObject*> players;
    for(auto * p:wm.teammates())if(p->unum()>=1&&p->unum()<=11)players.push_back(p);
    for(auto * p:wm.opponents())if(p->unum()>=1&&p->unum()<=11)players.push_back(p);
    const PlayerObject * focus=nullptr;
    if(target=="nearest") {
        for(auto * p:players)if(p->posValid()&&(!focus||p->pos().dist2(wm.ball().pos())<focus->pos().dist2(wm.ball().pos())))focus=p;
    } else if(target!="ball") {
        const SideID side=target.substr(0,target.find(':'))=="teammate"?wm.ourSide():wm.theirSide();
        for(auto * p:players)if(p->side()==side&&p->unum()==targetNumber(target))focus=p;
    }
    const bool have_truth=agent.config().debugFullstate()&&agent.fullstateWorld().isValid()
        &&agent.fullstateWorld().time()==wm.time();
    std::ostringstream message;
    message<<"DENOISE gray=stock cyan=used purple=model green=truth; v x"<<velocity_scale
           <<" cycles; p=m v=m/c body=deg; ages=p/v/b|";
    message<<"self kickable "<<wm.denoiseDebugStockKickable()<<"->"<<wm.self().isKickable()<<"|";
    auto detail=[&](const PlayerObject * p) {
        const int id=p?idOf(*p):0;
        const bool body=p!=nullptr;
        const State & stock=wm.denoiseDebugStock(id);
        const State used=p?stateOf(*p):ballState(wm);
        if(!stock.pos.isValid()&&!used.pos.isValid())return;
        State candidate;State truth;
        const auto & r=wm.exp4Record(id);
        const bool ready=wm.stateModelEnabled()&&r.vel.isValid()&&wm.seeTime()==wm.time()
            &&wm.gameMode().type()==GameMode::PlayOn&&wm.time().stopped()==0;
        bool pos_ready=false,pos_used=false;
        if(!p&&ready) {candidate.pos=r.pos;pos_ready=r.pos.isValid();pos_used=r.pos_applied;}
        if(p&&wm.seeTime()==wm.time())for(const auto & sight:wm.seePlayerRecords()) {
            if(sight.side_==p->side()&&sight.unum_==p->unum()&&sight.denoised_pos_.isValid()) {
                candidate.pos=sight.denoised_pos_;pos_ready=true;pos_used=sight.denoise_applied_;break;
            }
        }
        if(ready) {candidate.vel=r.vel;candidate.body=r.body;candidate.body_valid=body;}
        const Raw raw=rawOf(agent,p);
        const std::string position_status=p?(pos_used?"applied":pos_ready?"shadow":"unavailable"):
            appliedStatus(options.ball_enabled&&wm.stateModelEnabled(),ready,options.apply_ball,r.pos_applied,
                          raw.distance,options.ball_position_min_dist);
        const std::string velocity_status=appliedStatus(wm.stateModelEnabled()&&(p?options.player_enabled:options.ball_enabled),
            ready,p?options.apply_player:options.apply_ball,r.vel_applied,raw.distance,
            p?options.player_velocity_min_dist:options.ball_velocity_min_dist);
        const std::string body_status=!p?"n/a":raw.body?"observed:preserved":
            appliedStatus(wm.stateModelEnabled()&&options.player_enabled,ready,options.apply_player,r.body_applied,-1,0);
        if(have_truth) {
            if(!p)truth=ballState(agent.fullstateWorld());
            else {
                const auto & list=p->side()==wm.ourSide()?agent.fullstateWorld().teammates():agent.fullstateWorld().opponents();
                for(auto * q:list)if(q->side()==p->side()&&q->unum()==p->unum()){truth=stateOf(*q);break;}
            }
        }
        const std::string name=p?(p->side()==wm.ourSide()?"tm":"opp")+std::to_string(p->unum()):"ball";
        message<<name<<" rawDist="<<(raw.distance>=0?scalar(raw.distance):"n/a")
               <<" pos:"<<position_status<<" vel:"<<velocity_status;
        if(body)message<<" body:"<<body_status;
        message<<"|"<<name<<" STOCK "<<stateText(stock,body)<<"|"
               <<name<<" USED "<<stateText(used,body)<<"|";
        if((pos_ready&&!pos_used)||(ready&&!r.vel_applied)||(body&&ready&&!r.body_applied)) {
            // Candidates do not have a WM age. Do not display invented sensor counts.
            message<<name<<" MODEL";
            if(pos_ready&&!pos_used)message<<" p="<<vectorText(candidate.pos);
            if(ready&&!r.vel_applied)message<<" v="<<vectorText(candidate.vel);
            if(body&&ready&&!r.body_applied)message<<" body="<<scalar(candidate.body);
            message<<"|";
        }
        if(stock.pos.isValid()&&used.pos.isValid())message<<name<<" deltaPos="<<scalar(stock.pos.dist(used.pos))<<"m|";
        if(have_truth&&truth.pos.isValid()) {
            message<<name<<" TRUTH p="<<vectorText(truth.pos)<<" v="<<vectorText(truth.vel)
                   <<(body?" body="+scalar(truth.body):"")<<"|"<<name<<" ERR stock "<<errorText(stock,truth,body)
                   <<" used "<<errorText(used,truth,body)<<"|";
        }
        const double radius=p?.32:.16;
        drawState(dc,stock,radius,velocity_scale,STOCK,true);
        drawState(dc,used,radius*.8,velocity_scale,USED,true);
        if(stock.pos.isValid()&&used.pos.isValid())dc.addLine(stock.pos,used.pos,"#eeaa00");
        if(truth.pos.isValid())drawState(dc,truth,radius*.6,velocity_scale,TRUTH,true);
        // Draw the model only when a field is available but was not used.
        State blocked;
        if(pos_ready&&!pos_used)blocked.pos=candidate.pos;
        if(ready&&!r.vel_applied) {blocked.vel=candidate.vel;if(!blocked.pos.isValid())blocked.pos=used.pos;}
        if(body&&ready&&!r.body_applied) {
            blocked.body=candidate.body;blocked.body_valid=true;
            if(!blocked.pos.isValid())blocked.pos=used.pos;
        }
        drawState(dc,blocked,radius*1.2,velocity_scale,MODEL,true);
        if(p) {
            const double area=p->playerTypePtr()?p->playerTypePtr()->kickableArea():ServerParam::i().defaultKickableArea();
            message<<name<<" ballDist "<<(stock.pos.isValid()&&wm.denoiseDebugStock(0).pos.isValid()?scalar(stock.pos.dist(wm.denoiseDebugStock(0).pos)):"n/a")
                   <<"->"<<(used.pos.isValid()&&wm.ball().posValid()?scalar(used.pos.dist(wm.ball().pos())):"n/a")
                   <<" kickRadius="<<scalar(area)<<"|";
            dc.addComment(p," DENOISE deltaP=%s pos:%s vel:%s body:%s",
                stock.pos.isValid()&&used.pos.isValid()?scalar(stock.pos.dist(used.pos)).c_str():"n/a",
                position_status.c_str(),velocity_status.c_str(),body_status.c_str());
        }
    };
    detail(nullptr);
    if(focus)detail(focus);
    else if(target!="ball")message<<"target unavailable: "<<target<<"|";
    if(mode=="overview")for(auto * p:players) {
        if(p==focus)continue;
        const auto & before=wm.denoiseDebugStock(idOf(*p));
        const auto after=stateOf(*p);
        drawState(dc,before,.32,velocity_scale,STOCK,false);
        drawState(dc,after,.24,velocity_scale,USED,false);
        if(before.pos.isValid()&&after.pos.isValid())dc.addLine(before.pos,after.pos,"#eeaa00");
    }
    dc.setMessage(message.str());
    dlog.addText(Logger::WORLD,"%s",message.str().c_str());
}
}
