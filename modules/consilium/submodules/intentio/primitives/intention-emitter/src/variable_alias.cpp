#include "consilium/intentio/emitter/variable_alias.hpp"
#include <algorithm>
#include <stdexcept>

namespace simulacrum::consilium::intentio {
namespace {
std::string expand(const std::string& text,const SystemState& state,const std::map<std::string,std::string>& aliases,const std::map<std::string,std::string>& metadata,std::vector<std::string>& stack,size_t depth,size_t max_depth){
 if(depth>max_depth)throw std::runtime_error("alias depth exceeded");
 std::string result;for(size_t i=0;i<text.size();){if(i+1<text.size()&&text[i]=='{'&&text[i+1]=='{'){result+='{';i+=2;continue;}if(i+1<text.size()&&text[i]=='}'&&text[i+1]=='}'){result+='}';i+=2;continue;}if(text[i]!='{'){result+=text[i++];continue;}size_t end=text.find('}',i+1);if(end==std::string::npos)throw std::runtime_error("unclosed template token");auto token=text.substr(i+1,end-i-1);if(token.empty()||token.find('{')!=std::string::npos)throw std::runtime_error("invalid template token");auto sep=token.find('|');auto name=token.substr(0,sep);auto fallback=sep==std::string::npos?std::string():token.substr(sep+1);std::string value;bool found=false;if(name.rfind("state.",0)==0){value=state.get_string(name.substr(6));found=state.has(name.substr(6));}else if(name.rfind("intent.",0)==0){auto at=metadata.find(name);if(at!=metadata.end()){value=at->second;found=true;}}else if(name.rfind("meta.",0)==0){auto at=metadata.find(name.substr(5));if(at!=metadata.end()){value=at->second;found=true;}}else {auto at=aliases.find(name);if(at!=aliases.end()){value=at->second;found=true;}}
 if(found&&!value.empty()){if(std::find(stack.begin(),stack.end(),name)!=stack.end())value=fallback;else {stack.push_back(name);value=expand(value,state,aliases,metadata,stack,depth+1,max_depth);stack.pop_back();}}else value=fallback;result+=value;i=end+1;}return result;
}
}
std::string VariableAliasRegistry::resolve(const std::string& text,const SystemState& state,const Values& meta) const {
 std::vector<std::string> stack;
 return expand(text,state,aliases_,meta,stack,0,max_depth_);
}
std::string IntentionEmitter::resolve_template(const std::string& t,const SystemState& s,const std::map<std::string,std::string>& aliases,const std::map<std::string,std::string>& meta) const {return VariableAliasRegistry(config_.expand_aliases?aliases:VariableAliasRegistry::Values{},config_.max_alias_depth).resolve(t,s,meta);}
}
