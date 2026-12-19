#include "consilium/intentio/types/intent_definition.hpp"
#include <chrono>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <stdexcept>
using namespace simulacrum::consilium::intentio;
namespace fs=std::filesystem;
static void require(bool yes,const char* message){if(!yes)throw std::runtime_error(message);}
static void write(const fs::path& path,const std::string& data){std::ofstream f(path);f<<data;if(!f)throw std::runtime_error("fixture write failed");}
int main(){fs::path dir=fs::temp_directory_path()/("intentio-paths-"+std::to_string(std::chrono::steady_clock::now().time_since_epoch().count()));try{
 fs::create_directories(dir);
 write(dir/"records.json",R"([{"key":"hello","pack_id":"domain","patterns":["hello"],"examples":["greeting"]}])");
 write(dir/"pack.json",R"({"schema_version":1,"pack_id":"domain","storage":"records.json","residency":"on_demand"})");
 write(dir/"gate.json",R"({"schema_version":1,"depth":0,"lane":0,"mode":"lexical","packs":["pack.json"]})");
 write(dir/"config.json",R"({"schema_version":1,"gates":["gate.json"]})");
 auto d=load_definitions_from_json((dir/"config.json").string());require(d.config.gates.size()==1&&d.config.gates[0].packs==std::vector<std::string>{"domain"},"gate and pack file refs resolved");require(d.packs.size()==1&&d.records.empty()&&d.packs.front().storage==(dir/"records.json").string(),"legacy storage path resolved lazily");
 write(dir/"lazy.json",R"({"schema_version":1,"packs":[{"schema_version":1,"pack_id":"cold","storage":{"path":"unopened.json","residency":"cold"}}],"gates":[{"schema_version":1,"depth":0,"lane":"cold","when":{"conditions":[{"key":"enabled","op":"exists"}]},"packs":["cold"]}]})");
 auto lazy=load_definitions_from_json((dir/"lazy.json").string());
 require(lazy.records.empty()&&lazy.packs.front().file_backed,"unreferenced records stay lazy");
 write(dir/"catalog.json",R"({"schema_version":1,"packs":[{"schema_version":1,"pack_id":"p","storage":{"path":"not-opened.json","intent_keys":["hello"]},"emit_rules":[{"name":"say","kind":"reply","when":{"conditions":[{"source":"intent","key":"hello","op":"active"}]}}]}],"gates":[{"schema_version":1,"depth":0,"lane":"x","packs":["p"]}]})");
 auto linked=load_definitions_from_json((dir/"catalog.json").string());
 require(linked.records.size()==1&&linked.records.front().key=="hello","catalog links without opening storage");
 write(dir/"bad.json",R"({"schema_version":1,"gates":["missing.json"]})");bool rejected=false;try{(void)load_definitions_from_json((dir/"bad.json").string());}catch(const std::exception&){rejected=true;}require(rejected,"missing gate ref rejected");
 fs::remove_all(dir);std::cout<<"[PASS] paths\n";
 }catch(const std::exception& e){fs::remove_all(dir);std::cerr<<e.what()<<'\n';return 1;}}
