#pragma once
#include "memoria/vector_index/vector_types.hpp"
#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <limits>

namespace simulacrum::memoria::detail {
constexpr size_t kPerEntryIndexOverhead = 128;
inline size_t sat_add(size_t a,size_t b) noexcept { return a>std::numeric_limits<size_t>::max()-b?std::numeric_limits<size_t>::max():a+b; }
inline size_t sat_mul(size_t a,size_t b) noexcept { return b && a>std::numeric_limits<size_t>::max()/b?std::numeric_limits<size_t>::max():a*b; }
inline size_t vector_raw_bytes(int32_t d,VectorPrecision p) noexcept { if(d<=0)return 0; return sat_mul(static_cast<size_t>(d),p==VectorPrecision::Float32?sizeof(float):p==VectorPrecision::Float16?sizeof(uint16_t):sizeof(int8_t)); }
inline size_t bytes_per_slot_vector(int32_t d,VectorPrecision p) noexcept { return sat_add(vector_raw_bytes(d,p),p==VectorPrecision::Int8?sizeof(float):0); }
inline uint16_t float_to_f16(float f) noexcept {
 uint32_t x; std::memcpy(&x,&f,4); uint32_t sign=(x>>16)&0x8000, e=(x>>23)&255, m=x&0x7fffff;
 if(e==255)return static_cast<uint16_t>(sign|(m?0x7e00|(m>>13):0x7bff));
 int exp=static_cast<int>(e)-112; if(exp>=31)return static_cast<uint16_t>(sign|0x7bff);
 if(exp<=0){if(exp< -10)return static_cast<uint16_t>(sign); m|=0x800000; unsigned sh=14-exp, hm=m>>sh, rem=m&((1u<<sh)-1), half=1u<<(sh-1); if(rem>half||(rem==half&&(hm&1)))++hm; return static_cast<uint16_t>(sign|hm);}
 m+=0xfff+((m>>13)&1); if(m&0x800000){m=0;if(++exp>=31)return static_cast<uint16_t>(sign|0x7bff);} return static_cast<uint16_t>(sign|(exp<<10)|(m>>13));
}
inline float f16_to_float(uint16_t h) noexcept {
 static const std::array<float,65536> table=[] { std::array<float,65536> a{}; for(uint32_t h=0;h<65536;++h){uint32_t s=(h&0x8000u)<<16,e=(h>>10)&31,m=h&1023,b; if(!e){if(!m)b=s;else {int exp=-14; while(!(m&1024)){m<<=1;--exp;} m&=1023;b=s|((exp+127)<<23)|(m<<13);}}else if(e==31)b=s|0x7f800000u|(m<<13);else b=s|((e+112)<<23)|(m<<13); std::memcpy(&a[h],&b,4);} return a;}(); return table[h];
}
inline float quantize_int8(const float* src,int32_t d,int8_t* dst) { float mx=0; for(int32_t i=0;i<d;++i)mx=std::max(mx,std::fabs(src[i])); if(mx<1e-12f){std::fill_n(dst,d,int8_t{0});return 1;} float s=mx/127; for(int32_t i=0;i<d;++i)dst[i]=static_cast<int8_t>(std::clamp(std::lround(src[i]/s),-127l,127l)); return s; }
struct PreparedQueryScore { const float* query=nullptr; int32_t dimension=0; DistanceMetric metric=DistanceMetric::Cosine; float inverse_norm=0; PreparedQueryScore()=default; PreparedQueryScore(const float* q,int32_t d,DistanceMetric m):query(q),dimension(d),metric(m){if(q){double n=0;for(int32_t i=0;i<d;++i)n+=double(q[i])*q[i]; if(n>1e-24)inverse_norm=static_cast<float>(1/std::sqrt(n));}} };
inline float score_values(const PreparedQueryScore& q,const float* v,float vector_inverse_norm=0) noexcept { if(!q.query||!v||q.dimension<=0)return 0; double dot=0,sq=0,nv=0; for(int32_t i=0;i<q.dimension;++i){double a=q.query[i],b=v[i],d=a-b;dot+=a*b;sq+=d*d;nv+=b*b;} if(q.metric==DistanceMetric::DotProduct)return static_cast<float>(dot); if(q.metric==DistanceMetric::Euclidean)return static_cast<float>(1/(1+std::sqrt(sq))); if(vector_inverse_norm==0&&nv>1e-24)vector_inverse_norm=static_cast<float>(1/std::sqrt(nv)); return q.inverse_norm&&vector_inverse_norm?static_cast<float>(dot*q.inverse_norm*vector_inverse_norm):0; }
} // namespace simulacrum::memoria::detail
