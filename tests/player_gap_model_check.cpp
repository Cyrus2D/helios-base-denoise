#include "models/model_runtime.h"
#include <fstream>
#include <iostream>
#include <chrono>
#include <algorithm>
#include <cmath>
#include <cstdint>

template<class T> T get(std::istream & s){T x;if(!s.read(reinterpret_cast<char*>(&x),sizeof(x)))throw std::runtime_error("Truncated fixture");return x;}
int main(int argc,char ** argv)
{
    if(argc!=2)return 2;
    models::RecurrentModel model(argv[1]);std::ifstream f(std::string(argv[1])+"/golden.bin",std::ios::binary);
    const auto n=get<uint32_t>(f);std::vector<models::RecurrentModel::Input> input(n);std::vector<std::array<float,2>> expected(n);std::vector<double> score(n);
    for(unsigned i=0;i<n;++i){input[i].unum=get<int32_t>(f);input[i].age=get<int32_t>(f);for(auto & row:input[i].window)for(auto & x:row)x=get<float>(f);for(auto & x:input[i].stock)x=get<float>(f);for(auto & x:expected[i])x=get<float>(f);score[i]=get<double>(f);}
    const auto out=model.predict(input);double maxpos=0,maxscore=0;int mismatch=0;
    for(unsigned i=0;i<n;++i){maxpos=std::max<double>(maxpos,std::hypot(out[i].position[0]-expected[i][0],out[i].position[1]-expected[i][1]));maxscore=std::max(maxscore,std::fabs(out[i].score-score[i]));mismatch+=(out[i].score>model.threshold())!=(score[i]>model.threshold());}
    input.resize(21);std::vector<double> elapsed;
    for(int i=0;i<35;++i){auto t=std::chrono::steady_clock::now();const auto result=model.predict(input);if(result.size()!=21)return 3;double ms=std::chrono::duration<double,std::milli>(std::chrono::steady_clock::now()-t).count();if(i>=5)elapsed.push_back(ms);}
    std::sort(elapsed.begin(),elapsed.end());
    std::cout<<"samples="<<n<<" max_position_m="<<maxpos<<" max_score="<<maxscore<<" decision_mismatch="<<mismatch<<" cpu_21_targets_median_ms="<<elapsed[15]<<" p95_ms="<<elapsed[28]<<'\n';
    return maxpos<.0002&&maxscore<1e-6&&!mismatch?0:1;
}
