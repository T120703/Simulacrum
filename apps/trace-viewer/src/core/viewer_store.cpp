#include "trace_viewer/viewer_store.hpp"

#include <sqlite3.h>
#include <nlohmann/json.hpp>

#include <filesystem>
#include <fstream>
#include <unordered_set>
#include <vector>

namespace trace_viewer {

namespace {
std::string column_text(sqlite3_stmt* stmt, int column) {
    const auto* text = sqlite3_column_text(stmt, column);
    return text ? reinterpret_cast<const char*>(text) : std::string{};
}

nlohmann::json parse_json_object(const std::string& text) {
    if (text.empty()) return nlohmann::json::object();
    try {
        const auto parsed = nlohmann::json::parse(text);
        return parsed;
    } catch (...) {
        return nlohmann::json::object();
    }
}

void bind_optional_ms(sqlite3_stmt* stmt, int index, const std::optional<int64_t>& value) {
    if (value) sqlite3_bind_int64(stmt, index, *value);
}
}

ViewerStore::ViewerStore(std::string database_path)
    : database_path_(std::move(database_path)) {
    std::filesystem::path db(database_path_);
    if (!db.parent_path().empty()) artifact_directory_ = db.parent_path().string();
}

ViewerStore::ViewerStore(std::string database_path, std::string artifact_directory)
    : database_path_(std::move(database_path)), artifact_directory_(std::move(artifact_directory)) {}

ViewerStore::~ViewerStore() {
    std::lock_guard<std::mutex> lock(mutex_);
    if (db_) sqlite3_close_v2(db_);
    db_ = nullptr;
}

bool ViewerStore::open() {
    std::lock_guard<std::mutex> lock(mutex_);
    if (db_) return true;
    error_.clear();
    sqlite3* raw = nullptr;
    if (sqlite3_open_v2(database_path_.c_str(), &raw,
                        SQLITE_OPEN_READONLY | SQLITE_OPEN_FULLMUTEX, nullptr) != SQLITE_OK) {
        error_ = raw ? sqlite3_errmsg(raw) : "unable to open SQLite database";
        if (raw) sqlite3_close_v2(raw);
        return false;
    }
    sqlite3_busy_timeout(raw, 3000);
    db_ = raw;
    return true;
}

bool ViewerStore::is_open() const {
    std::lock_guard<std::mutex> lock(mutex_);
    return db_ != nullptr;
}

std::string ViewerStore::error() const {
    std::lock_guard<std::mutex> lock(mutex_);
    return error_;
}

std::vector<TraceRecord> ViewerStore::traces(std::size_t limit, std::size_t offset) const {
    std::lock_guard<std::mutex> lock(mutex_);
    std::vector<TraceRecord> result;
    if (!db_) return result;
    sqlite3_stmt* stmt = nullptr;
    const char* sql = "SELECT trace_id,trace_kind,cognitive_depth,session_id,started_ms,ended_ms,status,label "
                      "FROM traces ORDER BY started_ms DESC LIMIT ? OFFSET ?;";
    if (sqlite3_prepare_v2(db_, sql, -1, &stmt, nullptr) != SQLITE_OK) {
        error_ = sqlite3_errmsg(db_); return result;
    }
    sqlite3_bind_int64(stmt, 1, static_cast<sqlite3_int64>(limit));
    sqlite3_bind_int64(stmt, 2, static_cast<sqlite3_int64>(offset));
    while (sqlite3_step(stmt) == SQLITE_ROW) {
        TraceRecord v;
        v.trace_id=column_text(stmt,0); v.trace_kind=column_text(stmt,1); v.cognitive_depth=column_text(stmt,2);
        v.session_id=column_text(stmt,3); v.started_ms=sqlite3_column_int64(stmt,4); v.ended_ms=sqlite3_column_int64(stmt,5);
        v.status=column_text(stmt,6); v.label=column_text(stmt,7); result.push_back(std::move(v));
    }
    sqlite3_finalize(stmt);
    return result;
}

std::vector<TraceRecord> ViewerStore::list_traces(std::size_t limit, std::size_t offset) const { return traces(limit, offset); }

int64_t ViewerStore::count_traces() const {
    std::lock_guard<std::mutex> lock(mutex_);
    if (!db_) return 0;
    sqlite3_stmt* stmt = nullptr;
    if (sqlite3_prepare_v2(db_, "SELECT COUNT(*) FROM traces;", -1, &stmt, nullptr) != SQLITE_OK) {
        error_ = sqlite3_errmsg(db_);
        return 0;
    }
    int64_t count = 0;
    if (sqlite3_step(stmt) == SQLITE_ROW) count = sqlite3_column_int64(stmt, 0);
    sqlite3_finalize(stmt);
    return count;
}

std::optional<TraceRecord> ViewerStore::trace(const std::string& trace_id) const {
    std::lock_guard<std::mutex> lock(mutex_);
    if (!db_) return std::nullopt;
    sqlite3_stmt* stmt = nullptr;
    const char* sql = "SELECT trace_id,trace_kind,cognitive_depth,session_id,started_ms,ended_ms,status,label "
                      "FROM traces WHERE trace_id=?;";
    if (sqlite3_prepare_v2(db_, sql, -1, &stmt, nullptr) != SQLITE_OK) return std::nullopt;
    sqlite3_bind_text(stmt,1,trace_id.c_str(),-1,SQLITE_TRANSIENT);
    std::optional<TraceRecord> result;
    if (sqlite3_step(stmt)==SQLITE_ROW) {
        TraceRecord v; v.trace_id=column_text(stmt,0); v.trace_kind=column_text(stmt,1); v.cognitive_depth=column_text(stmt,2);
        v.session_id=column_text(stmt,3); v.started_ms=sqlite3_column_int64(stmt,4); v.ended_ms=sqlite3_column_int64(stmt,5);
        v.status=column_text(stmt,6); v.label=column_text(stmt,7); result=v;
    }
    sqlite3_finalize(stmt); return result;
}

std::optional<TraceRecord> ViewerStore::get_trace(const std::string& trace_id) const { return trace(trace_id); }

std::vector<NodeRecord> ViewerStore::nodes(const std::string& trace_id, std::size_t limit) const {
    std::lock_guard<std::mutex> lock(mutex_);
    std::vector<NodeRecord> result;
    if (!db_) return result;
    sqlite3_stmt* stmt=nullptr;
    const char* sql="SELECT node_id,trace_id,seq_in_trace,ts_ms,tag,cognitive_depth,node_kind,summary,route,intent_tag,"
                    "emotion_tag,topic_id,token_count,duration_ms,attrs_json,artifact_id,artifact_cat,artifact_file,artifact_off,artifact_len "
                    "FROM trace_nodes WHERE trace_id=? ORDER BY seq_in_trace ASC LIMIT ?;";
    if(sqlite3_prepare_v2(db_,sql,-1,&stmt,nullptr)!=SQLITE_OK){error_=sqlite3_errmsg(db_);return result;}
    sqlite3_bind_text(stmt,1,trace_id.c_str(),-1,SQLITE_TRANSIENT); sqlite3_bind_int64(stmt,2,static_cast<sqlite3_int64>(limit));
    while(sqlite3_step(stmt)==SQLITE_ROW){
        NodeRecord v; v.node_id=column_text(stmt,0); v.trace_id=column_text(stmt,1); v.seq_in_trace=sqlite3_column_int64(stmt,2);
        v.ts_ms=sqlite3_column_int64(stmt,3); v.tag=column_text(stmt,4); v.cognitive_depth=column_text(stmt,5); v.node_kind=column_text(stmt,6);
        v.summary=column_text(stmt,7); v.route=column_text(stmt,8); v.intent_tag=column_text(stmt,9); v.emotion_tag=column_text(stmt,10);
        v.topic_id=column_text(stmt,11); v.token_count=sqlite3_column_int64(stmt,12); v.duration_ms=sqlite3_column_double(stmt,13);
        v.attrs_json=parse_json_object(column_text(stmt,14)); v.artifact_id=column_text(stmt,15); v.artifact_cat=column_text(stmt,16);
        v.artifact_file=column_text(stmt,17); v.artifact_off=sqlite3_column_int64(stmt,18); v.artifact_len=sqlite3_column_int64(stmt,19);
        result.push_back(std::move(v));
    }
    sqlite3_finalize(stmt); return result;
}
std::vector<NodeRecord> ViewerStore::nodes_for_trace(const std::string& trace_id,std::size_t limit)const{return nodes(trace_id,limit);} 

int64_t ViewerStore::count_nodes(const std::string& trace_id) const {
    std::lock_guard<std::mutex> lock(mutex_);
    if (!db_) return 0;
    sqlite3_stmt* stmt = nullptr;
    const char* sql = trace_id.empty()
        ? "SELECT COUNT(*) FROM trace_nodes;"
        : "SELECT COUNT(*) FROM trace_nodes WHERE trace_id=?;";
    if (sqlite3_prepare_v2(db_, sql, -1, &stmt, nullptr) != SQLITE_OK) {
        error_ = sqlite3_errmsg(db_);
        return 0;
    }
    if (!trace_id.empty()) sqlite3_bind_text(stmt, 1, trace_id.c_str(), -1, SQLITE_TRANSIENT);
    int64_t count = 0;
    if (sqlite3_step(stmt) == SQLITE_ROW) count = sqlite3_column_int64(stmt, 0);
    sqlite3_finalize(stmt);
    return count;
}

std::optional<NodeRecord> ViewerStore::node(const std::string& node_id) const {
    std::lock_guard<std::mutex> lock(mutex_);
    if(!db_)return std::nullopt;
    sqlite3_stmt* stmt=nullptr;
    const char* sql="SELECT node_id,trace_id,seq_in_trace,ts_ms,tag,cognitive_depth,node_kind,summary,route,intent_tag,emotion_tag,topic_id,token_count,duration_ms,attrs_json,artifact_id,artifact_cat,artifact_file,artifact_off,artifact_len FROM trace_nodes WHERE node_id=?;";
    if(sqlite3_prepare_v2(db_,sql,-1,&stmt,nullptr)!=SQLITE_OK)return std::nullopt;
    sqlite3_bind_text(stmt,1,node_id.c_str(),-1,SQLITE_TRANSIENT);
    std::optional<NodeRecord> result;
    if(sqlite3_step(stmt)==SQLITE_ROW){NodeRecord v;v.node_id=column_text(stmt,0);v.trace_id=column_text(stmt,1);v.seq_in_trace=sqlite3_column_int64(stmt,2);v.ts_ms=sqlite3_column_int64(stmt,3);v.tag=column_text(stmt,4);v.cognitive_depth=column_text(stmt,5);v.node_kind=column_text(stmt,6);v.summary=column_text(stmt,7);v.route=column_text(stmt,8);v.intent_tag=column_text(stmt,9);v.emotion_tag=column_text(stmt,10);v.topic_id=column_text(stmt,11);v.token_count=sqlite3_column_int64(stmt,12);v.duration_ms=sqlite3_column_double(stmt,13);v.attrs_json=parse_json_object(column_text(stmt,14));v.artifact_id=column_text(stmt,15);v.artifact_cat=column_text(stmt,16);v.artifact_file=column_text(stmt,17);v.artifact_off=sqlite3_column_int64(stmt,18);v.artifact_len=sqlite3_column_int64(stmt,19);result=v;}
    sqlite3_finalize(stmt);return result;
}

std::vector<EdgeRecord> ViewerStore::edges(const std::string& trace_id)const{
    std::lock_guard<std::mutex> lock(mutex_);std::vector<EdgeRecord> result;if(!db_)return result;sqlite3_stmt*stmt=nullptr;
    if(sqlite3_prepare_v2(db_,"SELECT edge_id,trace_id,from_node,to_node,rel,label,ts_ms FROM trace_edges WHERE trace_id=? ORDER BY edge_id ASC;",-1,&stmt,nullptr)!=SQLITE_OK)return result;
    sqlite3_bind_text(stmt,1,trace_id.c_str(),-1,SQLITE_TRANSIENT);while(sqlite3_step(stmt)==SQLITE_ROW){EdgeRecord v;v.edge_id=sqlite3_column_int64(stmt,0);v.trace_id=column_text(stmt,1);v.from_node=column_text(stmt,2);v.to_node=column_text(stmt,3);v.rel=column_text(stmt,4);v.label=column_text(stmt,5);v.ts_ms=sqlite3_column_int64(stmt,6);result.push_back(v);}sqlite3_finalize(stmt);return result;
}

std::vector<ItemRefRecord> ViewerStore::refs(const std::string& trace_id)const{
    std::lock_guard<std::mutex> lock(mutex_);std::vector<ItemRefRecord> result;if(!db_)return result;sqlite3_stmt*stmt=nullptr;
    if(sqlite3_prepare_v2(db_,"SELECT id,trace_id,node_id,ref_kind,ref_id,role,score FROM trace_item_refs WHERE trace_id=? ORDER BY id ASC;",-1,&stmt,nullptr)!=SQLITE_OK)return result;
    sqlite3_bind_text(stmt,1,trace_id.c_str(),-1,SQLITE_TRANSIENT);while(sqlite3_step(stmt)==SQLITE_ROW){ItemRefRecord v;v.id=sqlite3_column_int64(stmt,0);v.trace_id=column_text(stmt,1);v.node_id=column_text(stmt,2);v.ref_kind=column_text(stmt,3);v.ref_id=column_text(stmt,4);v.role=column_text(stmt,5);v.score=sqlite3_column_double(stmt,6);result.push_back(v);}sqlite3_finalize(stmt);return result;
}

std::optional<GraphRecord> ViewerStore::graph(const std::string& trace_id)const{
    const auto t=trace(trace_id);if(!t)return std::nullopt;GraphRecord g;g.trace=*t;g.nodes=nodes(trace_id,1000000);g.edges=edges(trace_id);return g;
}

std::optional<LineageRecord> ViewerStore::lineage(const std::string& node_id)const{
    std::lock_guard<std::mutex> lock(mutex_);if(!db_)return std::nullopt;
    LineageRecord result;std::unordered_set<std::string> seen;
    std::vector<std::string> frontier{node_id};
    while(!frontier.empty()){
        const auto current=frontier.back();frontier.pop_back();if(!seen.insert(current).second)continue;
        sqlite3_stmt*stmt=nullptr;if(sqlite3_prepare_v2(db_,"SELECT edge_id,trace_id,from_node,to_node,rel,label,ts_ms FROM trace_edges WHERE to_node=?;",-1,&stmt,nullptr)!=SQLITE_OK)break;
        sqlite3_bind_text(stmt,1,current.c_str(),-1,SQLITE_TRANSIENT);while(sqlite3_step(stmt)==SQLITE_ROW){EdgeRecord e;e.edge_id=sqlite3_column_int64(stmt,0);e.trace_id=column_text(stmt,1);e.from_node=column_text(stmt,2);e.to_node=column_text(stmt,3);e.rel=column_text(stmt,4);e.label=column_text(stmt,5);e.ts_ms=sqlite3_column_int64(stmt,6);result.edges.push_back(e);frontier.push_back(e.from_node);}sqlite3_finalize(stmt);
    }
    seen.clear();frontier={node_id};std::unordered_set<std::string> descendants_seen;
    while(!frontier.empty()){
        const auto current=frontier.back();frontier.pop_back();if(!descendants_seen.insert(current).second)continue;
        sqlite3_stmt*stmt=nullptr;if(sqlite3_prepare_v2(db_,"SELECT edge_id,trace_id,from_node,to_node,rel,label,ts_ms FROM trace_edges WHERE from_node=?;",-1,&stmt,nullptr)!=SQLITE_OK)break;
        sqlite3_bind_text(stmt,1,current.c_str(),-1,SQLITE_TRANSIENT);while(sqlite3_step(stmt)==SQLITE_ROW){EdgeRecord e;e.edge_id=sqlite3_column_int64(stmt,0);e.trace_id=column_text(stmt,1);e.from_node=column_text(stmt,2);e.to_node=column_text(stmt,3);e.rel=column_text(stmt,4);e.label=column_text(stmt,5);e.ts_ms=sqlite3_column_int64(stmt,6);result.edges.push_back(e);frontier.push_back(e.to_node);}sqlite3_finalize(stmt);
    }
    // Resolve all distinct node IDs appearing in the collected edges.
    std::unordered_set<std::string> ids;
    for(const auto&e:result.edges){ids.insert(e.from_node);ids.insert(e.to_node);}ids.insert(node_id);
    for(const auto&id:ids){sqlite3_stmt*stmt=nullptr;if(sqlite3_prepare_v2(db_,"SELECT node_id,trace_id,seq_in_trace,ts_ms,tag,cognitive_depth,node_kind,summary,route,intent_tag,emotion_tag,topic_id,token_count,duration_ms,attrs_json,artifact_id,artifact_cat,artifact_file,artifact_off,artifact_len FROM trace_nodes WHERE node_id=?;",-1,&stmt,nullptr)!=SQLITE_OK)continue;sqlite3_bind_text(stmt,1,id.c_str(),-1,SQLITE_TRANSIENT);if(sqlite3_step(stmt)==SQLITE_ROW){NodeRecord v;v.node_id=column_text(stmt,0);v.trace_id=column_text(stmt,1);v.seq_in_trace=sqlite3_column_int64(stmt,2);v.ts_ms=sqlite3_column_int64(stmt,3);v.tag=column_text(stmt,4);v.cognitive_depth=column_text(stmt,5);v.node_kind=column_text(stmt,6);v.summary=column_text(stmt,7);v.route=column_text(stmt,8);v.intent_tag=column_text(stmt,9);v.emotion_tag=column_text(stmt,10);v.topic_id=column_text(stmt,11);v.token_count=sqlite3_column_int64(stmt,12);v.duration_ms=sqlite3_column_double(stmt,13);v.attrs_json=parse_json_object(column_text(stmt,14));v.artifact_id=column_text(stmt,15);v.artifact_cat=column_text(stmt,16);v.artifact_file=column_text(stmt,17);v.artifact_off=sqlite3_column_int64(stmt,18);v.artifact_len=sqlite3_column_int64(stmt,19);if(id==node_id){}else{result.descendants.push_back(v);}}sqlite3_finalize(stmt);} 
    return result;
}

std::vector<NodeRecord> ViewerStore::filter(const TraceFilter& f)const{
    std::lock_guard<std::mutex> lock(mutex_);std::vector<NodeRecord>result;if(!db_)return result;
    std::string sql="SELECT n.node_id,n.trace_id,n.seq_in_trace,n.ts_ms,n.tag,n.cognitive_depth,n.node_kind,n.summary,n.route,n.intent_tag,n.emotion_tag,n.topic_id,n.token_count,n.duration_ms,n.attrs_json,n.artifact_id,n.artifact_cat,n.artifact_file,n.artifact_off,n.artifact_len FROM trace_nodes n";
    std::vector<std::string>where;
    if(f.ref_kind.empty()&&f.ref_id.empty()){}else sql+=" LEFT JOIN trace_item_refs r ON r.node_id=n.node_id";
    if(f.from_ms)where.push_back("n.ts_ms>=?");if(f.to_ms)where.push_back("n.ts_ms<=?");
    if(!f.trace_id.empty())where.push_back("n.trace_id=?");if(!f.tag.empty())where.push_back("n.tag=?");if(!f.node_kind.empty())where.push_back("n.node_kind=?");
    if(!f.cognitive_depth.empty())where.push_back("n.cognitive_depth=?");if(!f.route.empty())where.push_back("n.route=?");if(!f.intent_tag.empty())where.push_back("n.intent_tag=?");
    if(!f.emotion_tag.empty())where.push_back("n.emotion_tag=?");if(!f.topic_id.empty())where.push_back("n.topic_id=?");if(!f.artifact_cat.empty())where.push_back("n.artifact_cat=?");
    if(!f.ref_kind.empty())where.push_back("r.ref_kind=?");if(!f.ref_id.empty())where.push_back("r.ref_id=?");
    if(!f.session_id.empty()||!f.trace_kind.empty()){sql+=" LEFT JOIN traces t ON t.trace_id=n.trace_id";if(!f.session_id.empty())where.push_back("t.session_id=?");if(!f.trace_kind.empty())where.push_back("t.trace_kind=?");}
    if(!f.text.empty())where.push_back("(n.summary LIKE ? OR n.attrs_json LIKE ?)");
    if(!where.empty()){sql+=" WHERE "+where[0];for(std::size_t i=1;i<where.size();++i)sql+= " AND "+where[i];}
    sql+=" ORDER BY n.ts_ms DESC,n.seq_in_trace DESC LIMIT ? OFFSET ?;";
    sqlite3_stmt*stmt=nullptr;if(sqlite3_prepare_v2(db_,sql.c_str(),-1,&stmt,nullptr)!=SQLITE_OK){error_=sqlite3_errmsg(db_);return result;}int index=1;
    if(f.from_ms){sqlite3_bind_int64(stmt,index++,*f.from_ms);}if(f.to_ms){sqlite3_bind_int64(stmt,index++,*f.to_ms);}if(!f.trace_id.empty())sqlite3_bind_text(stmt,index++,f.trace_id.c_str(),-1,SQLITE_TRANSIENT);if(!f.tag.empty())sqlite3_bind_text(stmt,index++,f.tag.c_str(),-1,SQLITE_TRANSIENT);if(!f.node_kind.empty())sqlite3_bind_text(stmt,index++,f.node_kind.c_str(),-1,SQLITE_TRANSIENT);if(!f.cognitive_depth.empty())sqlite3_bind_text(stmt,index++,f.cognitive_depth.c_str(),-1,SQLITE_TRANSIENT);if(!f.route.empty())sqlite3_bind_text(stmt,index++,f.route.c_str(),-1,SQLITE_TRANSIENT);if(!f.intent_tag.empty())sqlite3_bind_text(stmt,index++,f.intent_tag.c_str(),-1,SQLITE_TRANSIENT);if(!f.emotion_tag.empty())sqlite3_bind_text(stmt,index++,f.emotion_tag.c_str(),-1,SQLITE_TRANSIENT);if(!f.topic_id.empty())sqlite3_bind_text(stmt,index++,f.topic_id.c_str(),-1,SQLITE_TRANSIENT);if(!f.artifact_cat.empty())sqlite3_bind_text(stmt,index++,f.artifact_cat.c_str(),-1,SQLITE_TRANSIENT);if(!f.ref_kind.empty())sqlite3_bind_text(stmt,index++,f.ref_kind.c_str(),-1,SQLITE_TRANSIENT);if(!f.ref_id.empty())sqlite3_bind_text(stmt,index++,f.ref_id.c_str(),-1,SQLITE_TRANSIENT);if(!f.session_id.empty())sqlite3_bind_text(stmt,index++,f.session_id.c_str(),-1,SQLITE_TRANSIENT);if(!f.trace_kind.empty())sqlite3_bind_text(stmt,index++,f.trace_kind.c_str(),-1,SQLITE_TRANSIENT);if(!f.text.empty()){std::string pattern="%"+f.text+"%";sqlite3_bind_text(stmt,index++,pattern.c_str(),-1,SQLITE_TRANSIENT);sqlite3_bind_text(stmt,index++,pattern.c_str(),-1,SQLITE_TRANSIENT);}sqlite3_bind_int64(stmt,index++,static_cast<sqlite3_int64>(f.limit));sqlite3_bind_int64(stmt,index++,static_cast<sqlite3_int64>(f.offset));
    while(sqlite3_step(stmt)==SQLITE_ROW){NodeRecord v;v.node_id=column_text(stmt,0);v.trace_id=column_text(stmt,1);v.seq_in_trace=sqlite3_column_int64(stmt,2);v.ts_ms=sqlite3_column_int64(stmt,3);v.tag=column_text(stmt,4);v.cognitive_depth=column_text(stmt,5);v.node_kind=column_text(stmt,6);v.summary=column_text(stmt,7);v.route=column_text(stmt,8);v.intent_tag=column_text(stmt,9);v.emotion_tag=column_text(stmt,10);v.topic_id=column_text(stmt,11);v.token_count=sqlite3_column_int64(stmt,12);v.duration_ms=sqlite3_column_double(stmt,13);v.attrs_json=parse_json_object(column_text(stmt,14));v.artifact_id=column_text(stmt,15);v.artifact_cat=column_text(stmt,16);v.artifact_file=column_text(stmt,17);v.artifact_off=sqlite3_column_int64(stmt,18);v.artifact_len=sqlite3_column_int64(stmt,19);result.push_back(std::move(v));}sqlite3_finalize(stmt);return result;
}
std::vector<NodeRecord> ViewerStore::filter_nodes(const TraceFilter& f)const{return filter(f);}

TraceStats ViewerStore::stats(const TraceFilter& f)const{
    std::lock_guard<std::mutex>lock(mutex_);TraceStats s;if(!db_)return s;
    auto scalar=[](sqlite3*db,const char*sql,sqlite3_stmt**out){if(sqlite3_prepare_v2(db,sql,-1,out,nullptr)!=SQLITE_OK)return false;return true;};
    sqlite3_stmt*stmt=nullptr;
    if(scalar(db_,"SELECT COUNT(*) AS trace_count,COALESCE(MIN(started_ms),0) AS min_ts_ms,COALESCE(MAX(started_ms),0) AS max_ts_ms FROM traces;",&stmt)&&sqlite3_step(stmt)==SQLITE_ROW){s.trace_count=sqlite3_column_int64(stmt,0);s.min_ts_ms=sqlite3_column_int64(stmt,1);s.max_ts_ms=sqlite3_column_int64(stmt,2);}if(stmt)sqlite3_finalize(stmt);
    stmt=nullptr;if(scalar(db_,"SELECT COUNT(*) AS node_count,COALESCE(SUM(token_count),0) AS token_count,COALESCE(SUM(duration_ms),0.0) AS duration_ms,COALESCE(MIN(ts_ms),0) AS min_ts_ms,COALESCE(MAX(ts_ms),0) AS max_ts_ms FROM trace_nodes;",&stmt)&&sqlite3_step(stmt)==SQLITE_ROW){s.node_count=sqlite3_column_int64(stmt,0);s.token_count=sqlite3_column_int64(stmt,1);s.duration_ms=sqlite3_column_double(stmt,2);if(s.min_ts_ms==0)s.min_ts_ms=sqlite3_column_int64(stmt,3);s.max_ts_ms=sqlite3_column_int64(stmt,4);}if(stmt)sqlite3_finalize(stmt);
    stmt=nullptr;if(scalar(db_,"SELECT COUNT(*) AS edge_count FROM trace_edges;",&stmt)&&sqlite3_step(stmt)==SQLITE_ROW)s.edge_count=sqlite3_column_int64(stmt,0);if(stmt)sqlite3_finalize(stmt);
    stmt=nullptr;if(scalar(db_,"SELECT COUNT(*) AS ref_count FROM trace_item_refs;",&stmt)&&sqlite3_step(stmt)==SQLITE_ROW)s.ref_count=sqlite3_column_int64(stmt,0);if(stmt)sqlite3_finalize(stmt);
    stmt=nullptr;if(scalar(db_,"SELECT COUNT(*) AS artifact_count FROM trace_nodes WHERE artifact_id<>'';",&stmt)&&sqlite3_step(stmt)==SQLITE_ROW)s.artifact_count=sqlite3_column_int64(stmt,0);if(stmt)sqlite3_finalize(stmt);
    (void)f;return s;
}
TraceStats ViewerStore::get_stats(const TraceFilter& f)const{return stats(f);}

std::vector<NodeRecord> ViewerStore::tail(std::size_t limit)const{
    TraceFilter f;f.limit=limit;f.offset=0;return filter(f);
}
std::vector<NodeRecord> ViewerStore::tail_nodes(std::size_t limit)const{return tail(limit);}

std::optional<ArtifactRecord> ViewerStore::artifact(const std::string& artifact_id)const{
    std::lock_guard<std::mutex>lock(mutex_);if(!db_)return std::nullopt;sqlite3_stmt*stmt=nullptr;
    if(sqlite3_prepare_v2(db_,"SELECT artifact_id,trace_id,node_id,ts_ms,cognitive_depth,artifact_file,artifact_off,artifact_len FROM trace_nodes WHERE artifact_id=? LIMIT 1;",-1,&stmt,nullptr)!=SQLITE_OK)return std::nullopt;
    sqlite3_bind_text(stmt,1,artifact_id.c_str(),-1,SQLITE_TRANSIENT);std::optional<ArtifactRecord>result;if(sqlite3_step(stmt)==SQLITE_ROW){ArtifactRecord v;v.artifact_id=column_text(stmt,0);v.trace_id=column_text(stmt,1);v.node_id=column_text(stmt,2);v.ts_ms=sqlite3_column_int64(stmt,3);v.cognitive_depth=column_text(stmt,4);const std::string file=column_text(stmt,5);const int64_t offset=sqlite3_column_int64(stmt,6);const int64_t length=sqlite3_column_int64(stmt,7);std::filesystem::path path=file;if(path.is_relative())path=std::filesystem::path(artifact_directory_)/path;std::ifstream in(path,std::ios::binary);if(in){in.seekg(static_cast<std::streamoff>(offset));std::string line(static_cast<std::size_t>(length),' ');if(length>0&&in.read(line.data(),static_cast<std::streamsize>(length))){try{v.payload=nlohmann::json::parse(line);}catch(...){v.payload=line;}}else if(length==0){std::string rest((std::istreambuf_iterator<char>(in)),std::istreambuf_iterator<char>());try{v.payload=nlohmann::json::parse(rest);}catch(...){v.payload=rest;}}}result=v;}sqlite3_finalize(stmt);return result;
}
std::optional<ArtifactRecord>ViewerStore::read_artifact(const std::string&artifact_id)const{return artifact(artifact_id);}

FacetValues ViewerStore::list_facets() const {
    std::lock_guard<std::mutex> lock(mutex_);
    FacetValues facets;
    if (!db_) return facets;

    auto distinct = [this](const char* sql) {
        std::vector<std::string> values;
        sqlite3_stmt* stmt = nullptr;
        if (sqlite3_prepare_v2(db_, sql, -1, &stmt, nullptr) != SQLITE_OK) {
            error_ = sqlite3_errmsg(db_);
            return values;
        }
        while (sqlite3_step(stmt) == SQLITE_ROW) {
            const std::string value = column_text(stmt, 0);
            if (!value.empty()) values.push_back(value);
        }
        sqlite3_finalize(stmt);
        return values;
    };

    facets.trace_kinds = distinct("SELECT DISTINCT trace_kind FROM traces WHERE trace_kind<>'' ORDER BY trace_kind;");
    facets.cognitive_depths = distinct("SELECT DISTINCT cognitive_depth FROM trace_nodes WHERE cognitive_depth<>'' ORDER BY cognitive_depth;");
    facets.session_ids = distinct("SELECT DISTINCT session_id FROM traces WHERE session_id<>'' ORDER BY session_id;");
    facets.statuses = distinct("SELECT DISTINCT status FROM traces WHERE status<>'' ORDER BY status;");
    facets.tags = distinct("SELECT DISTINCT tag FROM trace_nodes WHERE tag<>'' ORDER BY tag;");
    facets.node_kinds = distinct("SELECT DISTINCT node_kind FROM trace_nodes WHERE node_kind<>'' ORDER BY node_kind;");
    facets.routes = distinct("SELECT DISTINCT route FROM trace_nodes WHERE route<>'' ORDER BY route;");
    facets.intent_tags = distinct("SELECT DISTINCT intent_tag FROM trace_nodes WHERE intent_tag<>'' ORDER BY intent_tag;");
    facets.emotion_tags = distinct("SELECT DISTINCT emotion_tag FROM trace_nodes WHERE emotion_tag<>'' ORDER BY emotion_tag;");
    facets.topic_ids = distinct("SELECT DISTINCT topic_id FROM trace_nodes WHERE topic_id<>'' ORDER BY topic_id;");
    facets.artifact_cats = distinct("SELECT DISTINCT artifact_cat FROM trace_nodes WHERE artifact_cat<>'' ORDER BY artifact_cat;");
    facets.ref_kinds = distinct("SELECT DISTINCT ref_kind FROM trace_item_refs WHERE ref_kind<>'' ORDER BY ref_kind;");
    return facets;
}

} // namespace trace_viewer
