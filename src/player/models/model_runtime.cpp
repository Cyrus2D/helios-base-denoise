#include "model_runtime.h"
#include <boost/property_tree/ptree.hpp>
#include <boost/property_tree/json_parser.hpp>
#include <fstream>
#include <cmath>
#include <stdexcept>
#include <cstdint>
#include <algorithm>

namespace models {
namespace {
template<class T> T read( std::istream & f ) { T x; if(!f.read(reinterpret_cast<char*>(&x),sizeof(x))) throw std::runtime_error("Truncated model data"); return x; }
float sigmoid(float x) { return x>=0 ? 1.f/(1.f+std::exp(-x)) : std::exp(x)/(1.f+std::exp(x)); }
float norm(float x,float y) { return std::sqrt(x*x+y*y); }
}
RecurrentModel::RecurrentModel( const std::string & dir )
{
    const unsigned v=1;if(*reinterpret_cast<const unsigned char*>(&v)!=1) throw std::runtime_error("Model requires little endian");
    boost::property_tree::ptree root;boost::property_tree::read_json(dir+"/manifest.json",root);
    if(root.get<std::string>("format")!="rcsc-player-gap-v1" || root.get<int>("history")!=32 || root.get<int>("features")!=51 || root.get<int>("hidden")!=128 || root.get<int>("output")!=2) throw std::runtime_error("Unsupported model schema");
    M_bundle=root.get<std::string>("bundle_id");M_threshold=root.get<double>("threshold");M_baseline=root.get<double>("baseline");M_residual=root.get<bool>("wm_residual");
    const auto count=root.get<std::size_t>("float_count");if(count>2000000) throw std::runtime_error("Oversized model");
    std::ifstream file(dir+"/weights.bin",std::ios::binary);std::vector<float> data(count);
    if(!file.read(reinterpret_cast<char*>(data.data()),count*sizeof(float)) || file.peek()!=EOF) throw std::runtime_error("Invalid weight length");
    for(float x:data)if(!std::isfinite(x))throw std::runtime_error("Nonfinite weight");
    // Tensor names contain dots; property_tree path lookup is disabled for that level.
    auto load=[&](const std::string & key,int rows,int cols) {
        const auto & tensors=root.get_child("tensors");auto it=tensors.find(key);if(it==tensors.not_found())throw std::runtime_error("Missing tensor "+key);
        const auto & t=it->second;const auto off=t.get<std::size_t>("offset");
        if(t.get<std::size_t>("count")!=static_cast<std::size_t>(rows*cols) || off+rows*cols>data.size())throw std::runtime_error("Wrong tensor shape "+key);
        return Matrix(Eigen::Map<Matrix>(data.data()+off,rows,cols));
    };
    M_embedding=load("embedding.weight",12,4);M_input=load("input.0.weight",128,55);M_ib=load("input.0.bias",1,128);
    M_wi=load("gru.weight_ih_l0",384,128);M_wh=load("gru.weight_hh_l0",384,128);M_bi=load("gru.bias_ih_l0",1,384);M_bh=load("gru.bias_hh_l0",1,384);
    M_read=load("readout.0.weight",128,128);M_rb=load("readout.0.bias",1,128);M_head=load("head.weight",2,128);M_hb=load("head.bias",1,2);
    std::ifstream trees(dir+"/selector.bin",std::ios::binary);
    for(const auto & entry:root.get_child("trees")) {
        const int n=entry.second.get_value<int>();if(n<1||n>10000)throw std::runtime_error("Wrong tree size");
        std::vector<Node> nodes(n);
        for(auto & p:nodes) {
            p.cut=read<double>(trees);p.value=read<double>(trees);p.feature=read<int32_t>(trees);p.left=read<int32_t>(trees);p.right=read<int32_t>(trees);p.leaf=read<uint8_t>(trees);p.missing_left=read<uint8_t>(trees);
            if(!std::isfinite(p.cut)||!std::isfinite(p.value)||(!p.leaf&&(p.feature<0||p.feature>=74||p.left<0||p.left>=n||p.right<0||p.right>=n)))throw std::runtime_error("Invalid tree node");
        }
        M_trees.push_back(std::move(nodes));
    }
    if(trees.peek()!=EOF||M_trees.empty()||M_trees.size()>1000||!std::isfinite(M_baseline)||M_threshold<0||M_threshold>1)throw std::runtime_error("Invalid selector");
    Eigen::setNbThreads(1);
}

double RecurrentModel::score(const std::array<float,74> & x) const
{
    double raw=M_baseline;
    for(const auto & tree:M_trees) {
        int i=0;std::size_t steps=0;
        while(!tree[i].leaf) {
            if(++steps>tree.size())throw std::runtime_error("Cyclic tree");
            const auto & n=tree[i];i=(std::isnan(x[n.feature])?n.missing_left:x[n.feature]<=n.cut)?n.left:n.right;
        }
        raw+=tree[i].value;
    }
    return raw>=0?1./(1.+std::exp(-raw)):std::exp(raw)/(1.+std::exp(raw));
}

std::vector<RecurrentModel::Output> RecurrentModel::predict(const std::vector<Input> & inputs) const
{
    const int n=inputs.size();if(!n)return{};
    Matrix hidden=Matrix::Zero(n,128),x(n,55),dense(n,128),gi(n,384),gh(n,384);
    for(int t=0;t<32;++t) {
        for(int b=0;b<n;++b) {
            if(inputs[b].unum<1||inputs[b].unum>11)throw std::runtime_error("Unknown target uniform number");
            for(int k=0;k<51;++k)x(b,k)=inputs[b].window[t][k];
            x.block(b,51,1,4)=M_embedding.row(inputs[b].unum);
        }
        dense.noalias()=x*M_input.transpose();dense.rowwise()+=M_ib.row(0);
        dense=dense.unaryExpr([](float v){return v*sigmoid(v);});
        gi.noalias()=dense*M_wi.transpose();gi.rowwise()+=M_bi.row(0);
        gh.noalias()=hidden*M_wh.transpose();gh.rowwise()+=M_bh.row(0);
        for(int b=0;b<n;++b)for(int k=0;k<128;++k) {
            const float r=sigmoid(gi(b,k)+gh(b,k)),z=sigmoid(gi(b,k+128)+gh(b,k+128));
            const float candidate=std::tanh(gi(b,k+256)+r*gh(b,k+256));
            hidden(b,k)=(1.f-z)*candidate+z*hidden(b,k);
        }
    }
    dense.noalias()=hidden*M_read.transpose();dense.rowwise()+=M_rb.row(0);dense=dense.unaryExpr([](float v){return v*sigmoid(v);});
    Matrix result=dense*M_head.transpose();result.rowwise()+=M_hb.row(0);
    std::vector<Output> output(n);
    for(int b=0;b<n;++b) {
        const auto & in=inputs[b];const auto & last=in.window.back();
        for(int k=0;k<2;++k) output[b].position[k]=last[2+k]*1.5f*(last[10]*30.f)+std::tanh(result(b,k))*(last[10]*30.f)*1.5f+(M_residual?last[16+k]*10.f:0.f);
        std::array<float,74> f{};std::copy(last.begin(),last.end(),f.begin());
        const float dx=output[b].position[0]-in.stock[0],dy=output[b].position[1]-in.stock[1],length=norm(dx,dy),age=in.age;
        f[51]=dx;f[52]=dy;f[53]=length;f[54]=length/std::max(age,1.f);f[55]=norm(last[2]*1.5f,last[3]*1.5f);f[56]=norm(last[20]*1.5f,last[21]*1.5f);f[57]=norm(last[12]*1.5f,last[13]*1.5f);f[58]=norm(last[2]-last[12],last[3]-last[13]);
        f[59]=norm(last[30]*30.f-last[2]*1.5f*age,last[31]*30.f-last[3]*1.5f*age);f[60+in.unum-1]=1.f;
        f[71]=norm(in.stock[0]-last[24]*50.f,in.stock[1]-last[25]*50.f);f[72]=last[34]>.5f?norm(in.stock[0]-last[30]*30.f,in.stock[1]-last[31]*30.f):100.f;f[73]=last[34];
        output[b].score=score(f);
        if(!std::isfinite(output[b].position[0])||!std::isfinite(output[b].position[1])||!std::isfinite(output[b].score))throw std::runtime_error("Nonfinite model output");
    }
    return output;
}
}
