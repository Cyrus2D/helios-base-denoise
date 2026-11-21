#include "player_gap_estimator.h"
#include <rcsc/player/world_model.h>
#include <rcsc/player/visual_sensor.h>
#include <rcsc/player/body_sensor.h>
#include <rcsc/common/server_param.h>
#include <cmath>
#include <chrono>
#include <iostream>
#include <cstdio>
#include <cstdlib>

namespace models {
namespace {
using rcsc::Vector2D;
bool valid(const Vector2D & p) { return p.isValid()&&std::isfinite(p.x)&&std::isfinite(p.y); }
// The training CSV inputs were emitted with four decimal places. Match that
// representation before float32 conversion, including the logger's tie rounding.
double q4(double x) { char b[128];std::snprintf(b,sizeof(b),"%.4f",x);return std::strtod(b,nullptr); }
Vector2D f32(const Vector2D & p) { return Vector2D(static_cast<float>(q4(p.x)),static_cast<float>(q4(p.y))); }
int id(rcsc::SideID side,int unum) { return unum>=1&&unum<=11&&side!=rcsc::NEUTRAL?unum+(side==rcsc::RIGHT?11:0):0; }
}
PlayerGapEstimator::PlayerGapEstimator(const std::string & path,bool log_features):M_model(path),M_log_features(log_features){ M_previous_named.fill(-1); }
void PlayerGapEstimator::reset() { M_history={};M_last=-1;M_last_self=Vector2D::INVALIDATED; }

rcsc::PlayerPredictionFrame PlayerGapEstimator::update(const rcsc::WorldModel & wm,const rcsc::VisualSensor & visual,const rcsc::BodySensor & body)
{
    using namespace rcsc;
    PlayerPredictionFrame result;result.cycle=wm.time().cycle();result.stopped=wm.time().stopped();
    const auto & sp=ServerParam::i();
    if ( wm.gameMode().type()==GameMode::PlayOn && result.stopped==0 && (M_first_playon<0 || result.cycle<M_first_playon) )
    { M_first_playon=result.cycle;M_previous_named.fill(-1); }
    const bool supported=wm.clientVersion()>=19&&sp.seeNoQuantization()&&!sp.fullView()&&sp.seeNoFadeAll()&&sp.seeNoFadeUnum()&&sp.playerSayMsgSize()==0;
    if(M_failed||!supported||wm.gameMode().type()!=GameMode::PlayOn||result.stopped!=0||!wm.self().posValid()||!wm.self().faceValid()) {
        result.status=M_failed?"inference_error":!supported?"unsupported_server":"inactive_or_invalid_self";reset();return result;
    }
    if(M_last+1!=result.cycle||(valid(M_last_self)&&wm.self().pos().dist(M_last_self)>5.))reset();
    M_last=result.cycle;M_last_self=wm.self().pos();result.active=true;result.status="ok";
    std::array<const PlayerObject*,23> players{};
    auto tracks=[&](const PlayerObject::List & list){for(const auto & p:list){int i=id(p.side(),p.unum());if(i&&(!players[i]||p.trackedPosCount()<players[i]->trackedPosCount()))players[i]=&p;}};
    tracks(wm.teammateObjects());tracks(wm.opponentObjects());
    const int self_id=id(wm.ourSide(),wm.self().unum());
    std::array<bool,23> named{},pos_known{},vel_known{};
    std::array<Vector2D,23> pos{},vel{},center{},velocity{};
    std::array<int,23> age{};
    if(wm.seePlayerRecordTime()==wm.time()&&wm.seeTime()==wm.time()) {
        for(const auto & rec:wm.seePlayerRecords()) {
            const int i=id(rec.list_==0?wm.theirSide():rec.list_==2?wm.ourSide():NEUTRAL,rec.unum_);if(!i||i==self_id||named[i]||!valid(rec.pos_))continue;
            const VisualSensor::PlayerCont * list=nullptr;
            if(rec.list_==0)list=&visual.opponents();else if(rec.list_==2)list=&visual.teammates();
            if(!list||rec.index_<0||rec.index_>=static_cast<int>(list->size()))continue;
            auto it=list->begin();std::advance(it,rec.index_);const auto & raw=*it;
            if(raw.unum_!=rec.unum_)continue;
            auto & h=M_history[i];const Vector2D seen=f32(rec.pos_);
            // prepare.py retains a numeric masked value for the first named
            // sighting: previous position is zero, dt uses the previous global
            // named cycle (or the first PlayOn row). Keep that training contract.
            const double dt=std::max(1L,result.cycle-(M_previous_named[i]>=0?M_previous_named[i]:M_first_playon));
            const Vector2D previous=h.named>=0?h.anchor:Vector2D(0,0);
            h.mean_move=Vector2D(static_cast<float>(seen.x-previous.x)/dt,static_cast<float>(seen.y-previous.y)/dt);
            h.mean_known=h.named>=0;M_previous_named[i]=result.cycle;
            h.anchor=seen;h.named=result.cycle;named[i]=true;
            if(raw.has_vel_&&valid(rec.vel_)) { h.vel=f32(rec.vel_);h.velocity=result.cycle; }
            if(raw.body_!=VisualSensor::DIR_ERR&&std::isfinite(raw.body_)) {
                const double angle=(static_cast<float>(q4(raw.body_))+q4(wm.self().face().degree()))*3.14159265358979323846/180.;
                h.body_cos=std::cos(angle);h.body_sin=std::sin(angle);h.body=result.cycle;
            }
        }
    }
    for(int i=1;i<=22;++i)if(i!=self_id) {
        const auto * p=players[i];const auto & h=M_history[i];
        pos_known[i]=p&&p->posValid()&&valid(p->trackedPos());vel_known[i]=p&&p->velValid()&&valid(p->vel());
        if(pos_known[i])pos[i]=f32(p->trackedPos());
        if(vel_known[i])vel[i]=f32(p->vel());
        age[i]=h.named<0?0:result.cycle-h.named;
        velocity[i]=h.velocity>=0?h.vel:h.mean_known?h.mean_move:Vector2D(0,0);
        center[i]=h.anchor+velocity[i]*age[i];
    }
    const bool bp=wm.ball().posValid()&&valid(wm.ball().pos()),bv=bp&&wm.ball().velValid()&&valid(wm.ball().vel());
    const Vector2D ball=bp?f32(wm.ball().pos()):Vector2D(0,0),ballv=bv?f32(wm.ball().vel()):Vector2D(0,0);
    const double face=q4(wm.self().face().degree())*3.14159265358979323846/180.;
    const Vector2D own(q4(wm.self().pos().x),q4(wm.self().pos().y));
    std::vector<RecurrentModel::Input> batch;std::vector<int> slots;
    for(int i=1;i<=22;++i)if(i!=self_id) {
        auto & h=M_history[i];const auto * p=players[i];std::array<float,51> f{};
        const Vector2D mean=h.mean_move;
        const Vector2D w=pos_known[i]?pos[i]-center[i]:Vector2D(0,0),observer=own-h.anchor,br=ball-h.anchor;
        f[0]=static_cast<float>(h.anchor.x)/52.5f;f[1]=static_cast<float>(h.anchor.y)/34.f;
        f[2]=velocity[i].x/1.5;f[3]=velocity[i].y/1.5;f[4]=h.velocity>=0;f[5]=(h.velocity>=0?result.cycle-h.velocity:60)/30.;
        f[6]=h.body_cos;f[7]=h.body_sin;f[8]=h.body>=0;f[9]=(h.body>=0?result.cycle-h.body:60)/30.;
        f[10]=age[i]/30.;f[11]=named[i];f[12]=mean.x/1.5;f[13]=mean.y/1.5;f[14]=h.mean_known;
        f[15]=pos_known[i]&&p->trackedPosCount()==0&&!named[i];f[16]=w.x/10.;f[17]=w.y/10.;f[18]=pos_known[i];f[19]=pos_known[i]?p->trackedPosCount()/30.:1.;
        f[20]=vel_known[i]?static_cast<float>(vel[i].x)/1.5f:0;f[21]=vel_known[i]?static_cast<float>(vel[i].y)/1.5f:0;f[22]=vel_known[i];f[23]=vel_known[i]?p->velCount()/10.:1.;
        f[24]=observer.x/50.;f[25]=observer.y/50.;f[26]=std::cos(face);f[27]=std::sin(face);
        f[28]=(body.viewWidth().type()==ViewWidth::NARROW?60.:body.viewWidth().type()==ViewWidth::WIDE?180.:120.)/180.;f[29]=wm.seeTime()==wm.time();
        f[30]=bp?br.x/30.:0;f[31]=bp?br.y/30.:0;f[32]=bv?static_cast<float>(ballv.x)/3.f:0;f[33]=bv?static_cast<float>(ballv.y)/3.f:0;
        f[34]=bp;f[35]=bv;f[36]=bp?wm.ball().posCount()/30.:1.;f[37]=(i<=11)==(wm.ourSide()==LEFT);
        float vx=0,vy=0;int available=0,nv=0,counts[2]={0,0};double closest=100,nearest[2]={1e100,1e100};Vector2D relative[2];
        for(int j=1;j<=22;++j)if(j!=self_id&&j!=i&&pos_known[j]) {
            ++available;const Vector2D d=pos[j]-center[i];const double distance=d.r();const int group=((j<=11)==(wm.ourSide()==LEFT))?0:1;
            closest=std::min(closest,distance);
            if(distance<nearest[group]){nearest[group]=distance;relative[group]=d;}
            if(distance<10){++counts[group];if(vel_known[j]){vx+=static_cast<float>(vel[j].x);vy+=static_cast<float>(vel[j].y);++nv;}}
        }
        for(int k=0;k<2;++k){const int c=38+4*k;const bool known=nearest[k]<1e99;f[c]=known?relative[k].x/20.:0;f[c+1]=known?relative[k].y/20.:0;f[c+2]=known;f[c+3]=counts[k]/10.;}
        f[46]=(vx/std::max(nv,1))/1.5;f[47]=(vy/std::max(nv,1))/1.5;f[48]=available/20.;f[49]=std::min(closest,100.)/20.;f[50]=wm.self().posCount()/3.;
        for(float & value:f){if(std::isnan(value))value=0;else if(std::isinf(value))value=value>0?5:-5;}
        h.frames.push_back(f);if(h.frames.size()>32)h.frames.pop_front();
        PlayerPositionPrediction rec;rec.side=i<=11?LEFT:RIGHT;rec.unum=(i-1)%11+1;rec.stock=pos_known[i]?p->trackedPos():Vector2D::INVALIDATED;rec.stock_count=pos_known[i]?p->trackedPosCount():1000;rec.decision_count=rec.stock_count;rec.named_age=age[i];
        rec.eligible=h.named>=0&&age[i]>=1&&age[i]<=30&&pos_known[i]&&p->trackedPosCount()>0;
        if(M_log_features)rec.features.assign(f.begin(),f.end());
        result.players.push_back(std::move(rec));
        if(result.players.back().eligible) {
            RecurrentModel::Input in;in.unum=(i-1)%11+1;in.age=age[i];in.stock={static_cast<float>(pos[i].x-h.anchor.x),static_cast<float>(pos[i].y-h.anchor.y)};
            int t=32-h.frames.size();for(const auto & v:h.frames)in.window[t++]=v;
            batch.push_back(std::move(in));slots.push_back(i);
        }
    }
    const auto begin=std::chrono::steady_clock::now();
    try {
        const auto output=M_model.predict(batch);
        for(std::size_t k=0;k<slots.size();++k) {
            const int i=slots[k];for(auto & rec:result.players)if(id(rec.side,rec.unum)==i) {
                rec.predicted=M_history[i].anchor+Vector2D(output[k].position[0],output[k].position[1]);rec.score=output[k].score;rec.selected=rec.score>M_model.threshold();break;
            }
        }
    }catch(const std::exception & e){M_failed=true;result.active=false;result.status="inference_error";std::cerr<<"Player gap prediction disabled: "<<e.what()<<'\n';}
    result.inference_us=std::chrono::duration<double,std::micro>(std::chrono::steady_clock::now()-begin).count();return result;
}
}
