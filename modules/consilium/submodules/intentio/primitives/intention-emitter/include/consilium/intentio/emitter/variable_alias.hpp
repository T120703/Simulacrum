#pragma once

#include "consilium/intentio/emitter/intention_emitter.hpp"
namespace simulacrum::consilium::intentio {
class VariableAliasRegistry {
public:
 using Values=std::map<std::string,std::string>;
 explicit VariableAliasRegistry(Values aliases={},size_t max_depth=16)
     :aliases_(std::move(aliases)),max_depth_(max_depth){}
 std::string resolve(const std::string&,const SystemState&,const Values& metadata={}) const;
private:
 Values aliases_;
 size_t max_depth_;
};
}
