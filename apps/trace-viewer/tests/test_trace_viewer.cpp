#include "trace_viewer/time_utils.hpp"
#include "trace_viewer/viewer_store.hpp"
#include "trace_viewer/export_formatter.hpp"

#include <sqlite3.h>

#include <cstdio>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <string>

using namespace trace_viewer;

namespace {
void require(bool condition, const char* message) {
    if (!condition) {
        std::cerr << "FAIL: " << message << '\n';
        std::exit(1);
    }
}

void exec(sqlite3* db, const char* sql) {
    char* err = nullptr;
    require(sqlite3_exec(db, sql, nullptr, nullptr, &err) == SQLITE_OK,
            err ? err : "sqlite exec failed");
    sqlite3_free(err);
}
}

int main() {
    namespace fs = std::filesystem;
    const fs::path temp = fs::temp_directory_path() / "trace-viewer-tests";
    fs::remove_all(temp);
    fs::create_directories(temp);

    const fs::path db_path = temp / "trace.sqlite";
    sqlite3* db = nullptr;
    require(sqlite3_open(db_path.string().c_str(), &db) == SQLITE_OK, "create fixture db");
    exec(db,
        "CREATE TABLE traces(trace_id TEXT PRIMARY KEY,trace_kind TEXT NOT NULL,cognitive_depth TEXT NOT NULL DEFAULT '',"
        "session_id TEXT NOT NULL DEFAULT '',started_ms INTEGER NOT NULL,ended_ms INTEGER NOT NULL DEFAULT 0,status TEXT NOT NULL DEFAULT 'ok',label TEXT NOT NULL DEFAULT '');"
        "CREATE TABLE trace_nodes(node_id TEXT PRIMARY KEY,trace_id TEXT NOT NULL,seq_in_trace INTEGER NOT NULL DEFAULT 0,ts_ms INTEGER NOT NULL,"
        "tag TEXT NOT NULL,cognitive_depth TEXT NOT NULL DEFAULT '',node_kind TEXT NOT NULL,summary TEXT NOT NULL,route TEXT NOT NULL DEFAULT '',"
        "intent_tag TEXT NOT NULL DEFAULT '',emotion_tag TEXT NOT NULL DEFAULT '',topic_id TEXT NOT NULL DEFAULT '',token_count INTEGER NOT NULL DEFAULT 0,"
        "duration_ms REAL NOT NULL DEFAULT 0.0,attrs_json TEXT NOT NULL DEFAULT '{}',artifact_id TEXT NOT NULL DEFAULT '',artifact_cat TEXT NOT NULL DEFAULT '',"
        "artifact_file TEXT NOT NULL DEFAULT '',artifact_off INTEGER NOT NULL DEFAULT 0,artifact_len INTEGER NOT NULL DEFAULT 0);"
        "CREATE TABLE trace_edges(edge_id INTEGER PRIMARY KEY AUTOINCREMENT,trace_id TEXT NOT NULL,from_node TEXT NOT NULL,to_node TEXT NOT NULL,rel TEXT NOT NULL,label TEXT NOT NULL DEFAULT '',ts_ms INTEGER NOT NULL);"
        "CREATE TABLE trace_item_refs(id INTEGER PRIMARY KEY AUTOINCREMENT,trace_id TEXT NOT NULL,node_id TEXT NOT NULL,ref_kind TEXT NOT NULL,ref_id TEXT NOT NULL,role TEXT NOT NULL DEFAULT '',score REAL NOT NULL DEFAULT 0.0);");

    // SQLite fixture data, all values are bound rather than embedded in SQL.
    sqlite3_stmt* stmt = nullptr;
    require(sqlite3_prepare_v2(db,
        "INSERT INTO traces(trace_id,trace_kind,cognitive_depth,session_id,started_ms,ended_ms,status,label) VALUES(?,?,?,?,?,?,?,?);",
        -1,&stmt,nullptr)==SQLITE_OK,"prepare trace insert");
    sqlite3_bind_text(stmt,1,"T-000001",-1,SQLITE_STATIC); sqlite3_bind_text(stmt,2,"chat",-1,SQLITE_STATIC);
    sqlite3_bind_text(stmt,3,"chat",-1,SQLITE_STATIC); sqlite3_bind_text(stmt,4,"session-1",-1,SQLITE_STATIC);
    sqlite3_bind_int64(stmt,5,1700000000000); sqlite3_bind_int64(stmt,6,1700000010000);
    sqlite3_bind_text(stmt,7,"ok",-1,SQLITE_STATIC); sqlite3_bind_text(stmt,8,"test",-1,SQLITE_STATIC);
    require(sqlite3_step(stmt)==SQLITE_DONE,"insert trace"); sqlite3_finalize(stmt);

    const std::string line = "{\"id\":\"A-000001\",\"payload\":{\"answer\":42}}\n";
    std::ofstream artifact_stream(temp/"prompts.jsonl",std::ios::binary|std::ios::app);
    require(static_cast<bool>(artifact_stream),"open artifact");
    const std::size_t offset=0; artifact_stream<<line; artifact_stream.close();

    require(sqlite3_prepare_v2(db,
        "INSERT INTO trace_nodes(node_id,trace_id,seq_in_trace,ts_ms,tag,cognitive_depth,node_kind,summary,route,intent_tag,emotion_tag,topic_id,token_count,duration_ms,attrs_json,artifact_id,artifact_cat,artifact_file,artifact_off,artifact_len) "
        "VALUES(?,?,?,?,?,?,?,?,?,?,?,?,?,?,?,?,?,?,?,?);",-1,&stmt,nullptr)==SQLITE_OK,"prepare node insert");
    for(int i=1;i<=3;++i){
        const std::string node="N-00000"+std::to_string(i); sqlite3_bind_text(stmt,1,node.c_str(),-1,SQLITE_TRANSIENT);
        sqlite3_bind_text(stmt,2,"T-000001",-1,SQLITE_STATIC); sqlite3_bind_int(stmt,3,i); sqlite3_bind_int64(stmt,4,1700000000000+i*100);
        sqlite3_bind_text(stmt,5,"LLM_CHAT",-1,SQLITE_STATIC); sqlite3_bind_text(stmt,6,"chat",-1,SQLITE_STATIC);
        sqlite3_bind_text(stmt,7,"CHAT",-1,SQLITE_STATIC); sqlite3_bind_text(stmt,8,("node "+std::to_string(i)).c_str(),-1,SQLITE_TRANSIENT);
        sqlite3_bind_text(stmt,9,"/chat",-1,SQLITE_STATIC); sqlite3_bind_text(stmt,10,"INTENT",-1,SQLITE_STATIC);
        sqlite3_bind_text(stmt,11,"happy",-1,SQLITE_STATIC); sqlite3_bind_text(stmt,12,"topic-1",-1,SQLITE_STATIC);
        sqlite3_bind_int(stmt,13,10*i); sqlite3_bind_double(stmt,14,i*1.5); sqlite3_bind_text(stmt,15,"{}",-1,SQLITE_STATIC);
        sqlite3_bind_text(stmt,16,i==1?"A-000001":"",-1,SQLITE_TRANSIENT); sqlite3_bind_text(stmt,17,i==1?"prompts":"",-1,SQLITE_TRANSIENT);
        sqlite3_bind_text(stmt,18,i==1?"prompts.jsonl":"",-1,SQLITE_TRANSIENT); sqlite3_bind_int64(stmt,19,i==1?static_cast<sqlite3_int64>(offset):0); sqlite3_bind_int64(stmt,20,i==1?static_cast<sqlite3_int64>(line.size()):0);
        require(sqlite3_step(stmt)==SQLITE_DONE,"insert node"); sqlite3_reset(stmt);sqlite3_clear_bindings(stmt);
    }
    sqlite3_finalize(stmt);
    exec(db,"INSERT INTO trace_edges(trace_id,from_node,to_node,rel,label,ts_ms) VALUES('T-000001','N-000001','N-000002','parent','next',1700000000100);");
    exec(db,"INSERT INTO trace_item_refs(trace_id,node_id,ref_kind,ref_id,role,score) VALUES('T-000001','N-000001','memory','M-1','source',0.75);");
    sqlite3_close(db);

    int64_t parsed=0;
    require(parse_time_point("2026-12-04",parsed),"parse date");
    require(parse_time_point("2026-12-04 12:30",parsed),"parse datetime minute");
    require(parse_time_point("2026-12-04T12:30:45",parsed),"parse iso datetime");
    require(parse_time_point("1700000000123",parsed)&&parsed==1700000000123,"parse epoch ms");

    ViewerStore store(db_path.string(),temp.string());
    require(store.open(),store.error().c_str());
    require(store.traces().size()==1,"list traces");
    require(store.trace("T-000001")->status=="ok","get trace");
    require(store.nodes("T-000001").size()==3,"list nodes");
    require(store.graph("T-000001")->edges.size()==1,"get graph");
    require(store.refs("T-000001").size()==1,"get refs");
    require(store.filter_nodes({}).size()==3,"filter nodes");
    require(store.tail(2).size()==2,"tail nodes");
    require(store.stats().node_count==3,"node stats");
    require(store.count_traces()==1,"count traces");
    require(store.count_nodes()==3,"count all nodes");
    require(store.count_nodes("T-000001")==3,"count trace nodes");

    const FacetValues facets=store.list_facets();
    require(facets.trace_kinds.size()==1&&facets.trace_kinds[0]=="chat","trace facet");
    require(facets.tags.size()==1&&facets.tags[0]=="LLM_CHAT","tag facet");
    require(facets.ref_kinds.size()==1&&facets.ref_kinds[0]=="memory","ref facet");

    const auto graph=store.graph("T-000001");
    require(graph.has_value(),"layout graph");
    const auto layout=compute_dag_layout(*graph);
    require(layout.size()==3,"layout node count");
    bool saw_root=false;
    bool saw_child=false;
    for (const auto& item : layout) {
        saw_root |= item.depth==0;
        saw_child |= item.depth==1;
    }
    require(saw_root&&saw_child,"layout DAG depth");

    AiExportOptions export_options;
    const std::string trace_export=format_trace_for_ai(store,"T-000001",export_options);
    require(trace_export.find("T-000001")!=std::string::npos,"trace AI export");
    const std::string node_export=format_node_for_ai(store,"N-000001",export_options);
    require(node_export.find("N-000001")!=std::string::npos,"node AI export");
    const std::string list_export=format_traces_list_for_ai(store,10,0,export_options);
    require(list_export.find("T-000001")!=std::string::npos,"trace list AI export");

    TraceFilter filter;filter.ref_kind="memory";filter.limit=10;
    require(store.filter(filter).size()==1,"item ref filter");
    auto artifact=store.artifact("A-000001");
    require(artifact&&artifact->payload["payload"]["answer"]==42,"artifact offset read");

    fs::remove_all(temp);
    std::cout << "trace_viewer_tests: PASS\n";
    return 0;
}
