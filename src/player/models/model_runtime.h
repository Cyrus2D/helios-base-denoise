#ifndef HELIOS_MODELS_MODEL_RUNTIME_H
#define HELIOS_MODELS_MODEL_RUNTIME_H
#include <Eigen/Dense>
#include <array>
#include <string>
#include <vector>

namespace models {
//! Small reusable CPU runtime: dense/SiLU, PyTorch-compatible GRU and numeric trees.
class RecurrentModel {
public:
    using Matrix = Eigen::Matrix<float,Eigen::Dynamic,Eigen::Dynamic,Eigen::RowMajor>;
    struct Input {
        std::array<std::array<float,51>,32> window{};
        std::array<float,2> stock{}; //!< displacement from the last named anchor
        int unum = 0, age = 0;
    };
    struct Output { std::array<float,2> position{}; double score = 0; };
    explicit RecurrentModel( const std::string & directory );
    std::vector<Output> predict( const std::vector<Input> & inputs ) const;
    const std::string & bundleId() const { return M_bundle; }
    double threshold() const { return M_threshold; }
private:
    struct Node { double cut=0,value=0; int feature=0,left=0,right=0; bool leaf=false,missing_left=false; };
    std::vector<std::vector<Node>> M_trees;
    Matrix M_embedding,M_input,M_ib,M_wi,M_wh,M_bi,M_bh,M_read,M_rb,M_head,M_hb;
    double M_baseline=0,M_threshold=.8;
    bool M_residual=true;
    std::string M_bundle;
    double score( const std::array<float,74> & x ) const;
};
}
#endif
