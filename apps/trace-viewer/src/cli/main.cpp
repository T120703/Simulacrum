#include "trace_viewer/viewer_store.hpp"
#include "trace_viewer/cli_renderer.hpp"
#include "trace_viewer/time_utils.hpp"

#include <algorithm>
#include <iostream>
#include <sstream>
#include <string>
#include <vector>

using namespace trace_viewer;

namespace {
void print_usage() {
    std::cout << "usage: trace-viewer [options] <traces|trace|graph|lineage|filter|stats|tail|artifact|refs|nodes> [id]\n"
                 "  --db <path>       SQLite graph database (default logs/trace_graph.sqlite)\n"
                 "  --artifacts <dir> Artifact directory (default logs/artifacts)\n"
                 "  --json            Emit JSON\n"
                 "  --limit <n>       Result limit\n"
                 "  --offset <n>      Result offset\n"
                 "  --from <time>     Start epoch ms or ISO time\n"
                 "  --to <time>       End epoch ms or ISO time\n"
                 "  --tag <tag>       Filter node tag\n"
                 "  --kind <kind>     Filter trace kind\n"
                 "  --depth <depth>   Filter cognitive depth\n"
                 "  --session <id>    Filter session id\n"
                 "  --text <text>     Search summary or attributes\n";
}

std::string value_of(std::vector<std::string>& args, const std::string& name) {
    for (std::size_t i=0;i+1<args.size();++i) if(args[i]==name) {std::string v=args[i+1];args.erase(args.begin()+static_cast<long>(i),args.begin()+static_cast<long>(i+2));return v;}
    return {};
}
bool flag(std::vector<std::string>& args,const std::string& name){for(std::size_t i=0;i<args.size();++i)if(args[i]==name){args.erase(args.begin()+static_cast<long>(i));return true;}return false;}
std::size_t number(const std::string&s,std::size_t fallback){try{if(!s.empty())return static_cast<std::size_t>(std::stoull(s));}catch(...){}return fallback;}
}

int main(int argc,char**argv){
    std::vector<std::string> args;
    for(int i=1;i<argc;++i)args.emplace_back(argv[i]);
    bool json=flag(args,"--json")||flag(args,"-j");
    std::string db=value_of(args,"--db"); if(db.empty()) db="logs/trace_graph.sqlite";
    std::string artifacts=value_of(args,"--artifacts"); if(artifacts.empty()) artifacts="logs/artifacts";
    std::string limit_s=value_of(args,"--limit"); std::size_t limit=number(limit_s,100);
    std::string offset_s=value_of(args,"--offset"); std::size_t offset=number(offset_s,0);
    std::string from_s=value_of(args,"--from"); std::string to_s=value_of(args,"--to");
    std::string tag=value_of(args,"--tag");std::string kind=value_of(args,"--kind");std::string depth=value_of(args,"--depth");
    std::string session=value_of(args,"--session");std::string text=value_of(args,"--text");

    if(args.empty()){print_usage();return 1;}
    const std::string command=args.front();args.erase(args.begin());
    if(command=="help"||command=="--help"||command=="-h"){print_usage();return 0;}

    ViewerStore store(db,artifacts);CliRenderer renderer(std::cout);
    if(!store.open()){renderer.error(store.error());return 2;}

    TraceFilter filter;filter.limit=limit;filter.offset=offset;filter.tag=tag;filter.trace_kind=kind;filter.cognitive_depth=depth;filter.session_id=session;filter.text=text;
    if(!from_s.empty()){int64_t ms=0;if(parse_time_point(from_s,ms))filter.from_ms=ms;else{renderer.error("invalid --from time: "+from_s);return 2;}}
    if(!to_s.empty()){int64_t ms=0;if(parse_time_point(to_s,ms))filter.to_ms=ms;else{renderer.error("invalid --to time: "+to_s);return 2;}}

    if(command=="traces")renderer.traces(store.traces(limit,offset),json);
    else if(command=="trace"||command=="graph"||command=="lineage"||command=="nodes"||command=="refs"){
        if(args.empty()){renderer.error("missing id");return 2;}const std::string id=args.front();
        if(command=="trace"){auto v=store.trace(id);if(!v){renderer.error("trace not found: "+id);return 3;}renderer.trace(*v,json);}
        else if(command=="graph"){auto v=store.graph(id);if(!v){renderer.error("trace not found: "+id);return 3;}renderer.graph(*v,json);}
        else if(command=="lineage"){auto v=store.lineage(id);if(!v){renderer.error("node not found: "+id);return 3;}renderer.lineage(*v,json);}
        else if(command=="nodes")renderer.nodes(store.nodes(id,limit),json);
        else renderer.refs(store.refs(id),json);
    } else if(command=="filter")renderer.nodes(store.filter(filter),json);
    else if(command=="stats")renderer.stats(store.stats(filter),json);
    else if(command=="tail")renderer.nodes(store.tail(limit),json);
    else if(command=="artifact"){
        if(args.empty()){renderer.error("missing artifact id");return 2;}auto v=store.artifact(args.front());if(!v){renderer.error("artifact not found: "+args.front());return 3;}renderer.artifact(*v,json);
    } else {renderer.error("unknown subcommand: "+command);print_usage();return 1;}
    return 0;
}
