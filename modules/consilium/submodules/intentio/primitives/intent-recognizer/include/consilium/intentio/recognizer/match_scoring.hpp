#pragma once
#include "consilium/intentio/types/intent_definition.hpp"
#include <algorithm>
#include <cmath>

namespace simulacrum::consilium::intentio::detail {
inline float cosine(const std::vector<float>& x,const std::vector<float>& y,
                    const std::vector<float>& center){
    if(x.size()!=y.size()||x.empty())return 0;
    double dot=0,nx=0,ny=0;
    for(size_t i=0;i<x.size();++i){
        const double offset=i<center.size()?center[i]:0;
        const double a=x[i]-offset,b=y[i]-offset;
        dot+=a*b;
        nx+=a*a;
        ny+=b*b;
    }
    if(nx<=0||ny<=0)return 0;
    const double value=dot/std::sqrt(nx*ny);
    return std::isfinite(value)?static_cast<float>(std::clamp(value,0.0,1.0)):0;
}
// Backends supply raw scores and record thresholds. Decide acceptance after reranking.
inline void finalize_matches(std::vector<IntentMatch>& matches, const ScoringConfig& config) {
    for(auto& match:matches){
        if(!std::isfinite(match.score))match.score=0;
        match.threshold=std::max(config.threshold,match.threshold);
        match.accepted=match.score>0 && match.score>=match.threshold;
    }
    std::sort(matches.begin(),matches.end(),[](const auto& a,const auto& b){
        return a.score!=b.score ? a.score>b.score : a.key<b.key;
    });
    for(size_t i=1;i<matches.size();++i)
        if(matches.front().score-matches[i].score<config.min_margin)matches[i].accepted=false;
    size_t rejected=0;
    matches.erase(std::remove_if(matches.begin(),matches.end(),[&](const auto& match){
        return !match.accepted && ++rejected>config.top_k;
    }),matches.end());
}
}
