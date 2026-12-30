#include "coordinator_db.hpp"
#include "memoria/common/path_utils.hpp"
#include <sqlite3.h>
#include <algorithm>
#include <cstdio>
#include <cstring>
#include <filesystem>
#include <limits>
#include <utility>
namespace simulacrum::memoria { namespace {
Result<void> err(sqlite3* d,const char* op){return Result<void>::error(MemoriaStatus::ErrorStorageIo,std::string(op)+": "+(d?sqlite3_errmsg(d):"closed"));}
struct Stmt{sqlite3_stmt*p=nullptr;~Stmt(){if(p)sqlite3_finalize(p);}};
const char* layer(MemoryLayer v){return layer_name(v);} const char* residency(ResidencyTier v){return residency_name(v);}
void bindtext(sqlite3_stmt*s,int i,const std::string&v){sqlite3_bind_text(s,i,v.c_str(),-1,SQLITE_TRANSIENT);}
Result<MemoryLocation> row(sqlite3_stmt*s){MemoryLocation x; x.memory_id=(const char*)sqlite3_column_text(s,0);x.node_id=sqlite3_column_int64(s,1);x.template_id=(const char*)sqlite3_column_text(s,2);x.sector_id=(const char*)sqlite3_column_text(s,3);x.topic_id=(const char*)sqlite3_column_text(s,4);parse_layer((const char*)sqlite3_column_text(s,5),x.layer);parse_residency((const char*)sqlite3_column_text(s,6),x.residency);x.searchable=sqlite3_column_int(s,7)!=0;x.is_pinned=sqlite3_column_int(s,8)!=0;x.lifecycle_status=(const char*)sqlite3_column_text(s,9);x.supersede_depth=sqlite3_column_int(s,10);x.record_version=sqlite3_column_int64(s,11);x.has_conflict=sqlite3_column_int(s,12)!=0;const auto*e=(const char*)sqlite3_column_text(s,13);if(e)parse_epistemic(e,x.epistemic);x.updated_at=sqlite3_column_int64(s,14);return Result<MemoryLocation>::success(std::move(x));}
constexpr const char* cols="memory_id,node_id,template_id,sector_id,topic_id,layer,residency,searchable,is_pinned,lifecycle_status,supersede_depth,record_version,has_conflict,epistemic,updated_at";
}
CoordinatorDB::~CoordinatorDB(){close();}
Result<void> CoordinatorDB::exec_locked(const char*s){char*e=nullptr;int rc=sqlite3_exec(db_,s,nullptr,nullptr,&e);if(rc==SQLITE_OK)return Result<void>::success();std::string m=e?e:sqlite3_errmsg(db_);sqlite3_free(e);return Result<void>::error(MemoriaStatus::ErrorStorageIo,m);}
Result<void> CoordinatorDB::init_schema_locked(){auto r=exec_locked("CREATE TABLE IF NOT EXISTS memory_meta(key TEXT PRIMARY KEY,value INTEGER NOT NULL); INSERT OR IGNORE INTO memory_meta VALUES('id_sequence',0); INSERT OR IGNORE INTO memory_meta VALUES('node_sequence',0); INSERT OR IGNORE INTO memory_meta VALUES('store_revision',1); CREATE TABLE IF NOT EXISTS memory_locations(memory_id TEXT PRIMARY KEY,node_id INTEGER NOT NULL UNIQUE,template_id TEXT NOT NULL,sector_id TEXT NOT NULL,topic_id TEXT NOT NULL DEFAULT '',layer TEXT NOT NULL,residency TEXT NOT NULL,searchable INTEGER NOT NULL,is_pinned INTEGER NOT NULL,lifecycle_status TEXT NOT NULL,supersede_depth INTEGER NOT NULL,record_version INTEGER NOT NULL,has_conflict INTEGER NOT NULL,epistemic TEXT,updated_at INTEGER NOT NULL); CREATE INDEX IF NOT EXISTS idx_loc_sector_status ON memory_locations(sector_id,lifecycle_status); CREATE INDEX IF NOT EXISTS idx_loc_pinned ON memory_locations(is_pinned,lifecycle_status); CREATE INDEX IF NOT EXISTS idx_loc_node ON memory_locations(node_id); CREATE TABLE IF NOT EXISTS index_retry_queue(queue_id INTEGER PRIMARY KEY AUTOINCREMENT,memory_id TEXT NOT NULL UNIQUE,sector_id TEXT NOT NULL,record_version INTEGER NOT NULL,embedding BLOB NOT NULL); CREATE INDEX IF NOT EXISTS idx_index_retry_sector_order ON index_retry_queue(sector_id,queue_id); CREATE TABLE IF NOT EXISTS episode_consolidation_queue(episode_id TEXT PRIMARY KEY,session_id TEXT NOT NULL,from_turn INTEGER NOT NULL,to_turn INTEGER NOT NULL,created_at_ms INTEGER NOT NULL,state TEXT NOT NULL DEFAULT 'unassociated'); CREATE INDEX IF NOT EXISTS idx_ep_queue_state_time ON episode_consolidation_queue(state,created_at_ms);");return r;}
Result<uint64_t> CoordinatorDB::read_meta_u64_locked(const char*k)const{Stmt s;if(sqlite3_prepare_v2(db_,"SELECT value FROM memory_meta WHERE key=?",-1,&s.p,nullptr)!=SQLITE_OK)return Result<uint64_t>::error(MemoriaStatus::ErrorStorageIo,sqlite3_errmsg(db_));bindtext(s.p,1,k);if(sqlite3_step(s.p)!=SQLITE_ROW)return Result<uint64_t>::error(MemoriaStatus::ErrorNotFound,k);return Result<uint64_t>::success((uint64_t)sqlite3_column_int64(s.p,0));}
Result<uint64_t> CoordinatorDB::next_sequence_locked(const char*k){Stmt s;if(sqlite3_prepare_v2(db_,"UPDATE memory_meta SET value=value+1 WHERE key=? RETURNING value",-1,&s.p,nullptr)!=SQLITE_OK)return Result<uint64_t>::error(MemoriaStatus::ErrorStorageIo,sqlite3_errmsg(db_));bindtext(s.p,1,k);if(sqlite3_step(s.p)!=SQLITE_ROW)return Result<uint64_t>::error(MemoriaStatus::ErrorStorageIo,sqlite3_errmsg(db_));return Result<uint64_t>::success(sqlite3_column_int64(s.p,0));}
Result<void> CoordinatorDB::open(const std::string&p,const MemoriaConfig&c){std::lock_guard<std::mutex>l(mutex_);if(db_)return Result<void>::success();std::string e,n;if(!normalize_absolute_file_path(p,n,e)||!ensure_parent_directory(n,e))return Result<void>::error(MemoriaStatus::ErrorInvalidConfig,e);sqlite3*d=nullptr;if(sqlite3_open_v2(n.c_str(),&d,SQLITE_OPEN_READWRITE|SQLITE_OPEN_CREATE|SQLITE_OPEN_FULLMUTEX,nullptr)!=SQLITE_OK){auto x=err(d,"open");if(d)sqlite3_close(d);return x;}
 // An archived memory store shares the historical filename but uses different
 // location and record schemas. Do not run Memoria's DDL against that file.
 if(sqlite3_table_column_metadata(d,nullptr,"memory_locations","storage_group",
       nullptr,nullptr,nullptr,nullptr,nullptr)==SQLITE_OK &&
    sqlite3_table_column_metadata(d,nullptr,"memory_locations","sector_id",
       nullptr,nullptr,nullptr,nullptr,nullptr)!=SQLITE_OK){
    sqlite3_close(d);
    return Result<void>::error(MemoriaStatus::ErrorInvalidConfig,
        "legacy memory database detected, select a separate Memoria database");
 }
 db_=d;sqlite3_busy_timeout(db_,c.sqlite_busy_timeout_ms);const std::string pragmas="PRAGMA foreign_keys=ON;PRAGMA temp_store=FILE;PRAGMA synchronous=NORMAL;PRAGMA cache_size=-"+std::to_string(c.sqlite_cache_kb)+";PRAGMA journal_mode="+(c.journal_mode==JournalMode::Wal?"WAL;":"TRUNCATE;");auto pr=exec_locked(pragmas.c_str());if(!pr){sqlite3_close(db_);db_=nullptr;return pr;}auto r=init_schema_locked();if(!r){sqlite3_close(db_);db_=nullptr;return r;}auto rev=read_meta_u64_locked("store_revision");revision_.store(rev?rev.value:0);return Result<void>::success();}
void CoordinatorDB::close(){std::lock_guard<std::mutex>l(mutex_);if(db_){sqlite3_exec(db_,"ROLLBACK",nullptr,nullptr,nullptr);sqlite3_close_v2(db_);db_=nullptr;}revision_.store(0,std::memory_order_release);}
bool CoordinatorDB::is_open()const noexcept{std::lock_guard<std::mutex>l(mutex_);return db_;}
Result<void> CoordinatorDB::begin_transaction(){std::lock_guard<std::mutex>l(mutex_);return db_?exec_locked("BEGIN IMMEDIATE"):Result<void>::error(MemoriaStatus::ErrorNotOpen,"database closed");}
Result<void> CoordinatorDB::commit_transaction(){std::lock_guard<std::mutex>l(mutex_);if(!db_)return Result<void>::error(MemoriaStatus::ErrorNotOpen,"database closed");auto r=exec_locked("COMMIT");if(!r)exec_locked("ROLLBACK");else {auto v=read_meta_u64_locked("store_revision");if(v)revision_.store(v.value);}return r;}
void CoordinatorDB::rollback_transaction()noexcept{std::lock_guard<std::mutex>l(mutex_);if(db_)sqlite3_exec(db_,"ROLLBACK",nullptr,nullptr,nullptr);}
uint64_t CoordinatorDB::store_revision()const noexcept{return revision_.load();}
Result<uint64_t> CoordinatorDB::bump_store_revision(){std::lock_guard<std::mutex>l(mutex_);if(!db_)return Result<uint64_t>::error(MemoriaStatus::ErrorNotOpen,"database closed");auto r=next_sequence_locked("store_revision");if(r)revision_.store(r.value);return r;}
Result<void> CoordinatorDB::allocate_ids(const std::string&prefix,std::string&id,uint32_t&node){std::lock_guard<std::mutex>l(mutex_);if(!db_)return Result<void>::error(MemoriaStatus::ErrorNotOpen,"database closed");auto r=exec_locked("SAVEPOINT allocate_ids");if(!r)return r;const std::string id_key="id_seq:"+prefix;Stmt init;if(sqlite3_prepare_v2(db_,"INSERT OR IGNORE INTO memory_meta(key,value) VALUES(?,0)",-1,&init.p,nullptr)!=SQLITE_OK){exec_locked("ROLLBACK TO allocate_ids");exec_locked("RELEASE allocate_ids");return err(db_,"prepare id sequence");}bindtext(init.p,1,id_key);if(sqlite3_step(init.p)!=SQLITE_DONE){exec_locked("ROLLBACK TO allocate_ids");exec_locked("RELEASE allocate_ids");return err(db_,"initialize id sequence");}auto a=next_sequence_locked(id_key.c_str()),b=next_sequence_locked("node_sequence");if(!a||!b||b.value>UINT32_MAX){exec_locked("ROLLBACK TO allocate_ids");exec_locked("RELEASE allocate_ids");return Result<void>::error(MemoriaStatus::ErrorStorageIo,"ID sequence allocation failed");}char buf[32];std::snprintf(buf,sizeof(buf),"%06llu",(unsigned long long)a.value);id=prefix+buf;node=(uint32_t)b.value;r=exec_locked("RELEASE allocate_ids");if(!r)return r;return Result<void>::success();}
Result<void> CoordinatorDB::upsert_location(const MemoryLocation&x){std::lock_guard<std::mutex>l(mutex_);if(!db_)return Result<void>::error(MemoriaStatus::ErrorNotOpen,"database closed");const char*q="INSERT INTO memory_locations VALUES(?,?,?,?,?,?,?,?,?,?,?,?,?,?,?) ON CONFLICT(memory_id) DO UPDATE SET node_id=excluded.node_id,template_id=excluded.template_id,sector_id=excluded.sector_id,topic_id=excluded.topic_id,layer=excluded.layer,residency=excluded.residency,searchable=excluded.searchable,is_pinned=excluded.is_pinned,lifecycle_status=excluded.lifecycle_status,supersede_depth=excluded.supersede_depth,record_version=excluded.record_version,has_conflict=excluded.has_conflict,epistemic=excluded.epistemic,updated_at=excluded.updated_at";Stmt s;if(sqlite3_prepare_v2(db_,q,-1,&s.p,nullptr)!=SQLITE_OK)return err(db_,"prepare");bindtext(s.p,1,x.memory_id);sqlite3_bind_int64(s.p,2,x.node_id);bindtext(s.p,3,x.template_id);bindtext(s.p,4,x.sector_id);bindtext(s.p,5,x.topic_id);bindtext(s.p,6,layer(x.layer));bindtext(s.p,7,residency(x.residency));sqlite3_bind_int(s.p,8,x.searchable);sqlite3_bind_int(s.p,9,x.is_pinned);bindtext(s.p,10,x.lifecycle_status);sqlite3_bind_int(s.p,11,x.supersede_depth);sqlite3_bind_int64(s.p,12,x.record_version);sqlite3_bind_int(s.p,13,x.has_conflict);if(x.epistemic==EpistemicLevel::None)sqlite3_bind_null(s.p,14);else bindtext(s.p,14,epistemic_name(x.epistemic));sqlite3_bind_int64(s.p,15,x.updated_at);return sqlite3_step(s.p)==SQLITE_DONE?Result<void>::success():err(db_,"upsert location");}
Result<void> CoordinatorDB::update_status(const std::string&id,const std::string&st,int32_t dep,uint64_t ver,int64_t tm){std::lock_guard<std::mutex>l(mutex_);Stmt s;if(!db_)return Result<void>::error(MemoriaStatus::ErrorNotOpen,"closed");sqlite3_prepare_v2(db_,"UPDATE memory_locations SET lifecycle_status=?,supersede_depth=?,record_version=?,updated_at=? WHERE memory_id=?",-1,&s.p,nullptr);bindtext(s.p,1,st);sqlite3_bind_int(s.p,2,dep);sqlite3_bind_int64(s.p,3,ver);sqlite3_bind_int64(s.p,4,tm);bindtext(s.p,5,id);return sqlite3_step(s.p)==SQLITE_DONE?Result<void>::success():err(db_,"update status");}
Result<void> CoordinatorDB::set_has_conflict(const std::string&id,bool b,uint64_t v,int64_t t){std::lock_guard<std::mutex>l(mutex_);if(!db_)return Result<void>::error(MemoriaStatus::ErrorNotOpen,"closed");Stmt s;sqlite3_prepare_v2(db_,"UPDATE memory_locations SET has_conflict=?,record_version=?,updated_at=? WHERE memory_id=?",-1,&s.p,nullptr);sqlite3_bind_int(s.p,1,b);sqlite3_bind_int64(s.p,2,v);sqlite3_bind_int64(s.p,3,t);bindtext(s.p,4,id);return sqlite3_step(s.p)==SQLITE_DONE?Result<void>::success():err(db_,"conflict update");}
Result<bool> CoordinatorDB::remove_location(const std::string&id){std::lock_guard<std::mutex>l(mutex_);if(!db_)return Result<bool>::error(MemoriaStatus::ErrorNotOpen,"closed");Stmt s;sqlite3_prepare_v2(db_,"DELETE FROM memory_locations WHERE memory_id=?",-1,&s.p,nullptr);bindtext(s.p,1,id);if(sqlite3_step(s.p)!=SQLITE_DONE)return Result<bool>::error(MemoriaStatus::ErrorStorageIo,sqlite3_errmsg(db_));return Result<bool>::success(sqlite3_changes(db_)>0);}
Result<MemoryLocation> CoordinatorDB::find_location(const std::string&id)const{std::lock_guard<std::mutex>l(mutex_);if(!db_)return Result<MemoryLocation>::error(MemoriaStatus::ErrorNotOpen,"closed");Stmt s;std::string q=std::string("SELECT ")+cols+" FROM memory_locations WHERE memory_id=?";sqlite3_prepare_v2(db_,q.c_str(),-1,&s.p,nullptr);bindtext(s.p,1,id);if(sqlite3_step(s.p)!=SQLITE_ROW)return Result<MemoryLocation>::error(MemoriaStatus::ErrorNotFound,"location not found");return row(s.p);}
Result<MemoryLocation> CoordinatorDB::find_location_by_node_id(uint32_t id)const{std::lock_guard<std::mutex>l(mutex_);if(!db_)return Result<MemoryLocation>::error(MemoriaStatus::ErrorNotOpen,"closed");Stmt s;std::string q=std::string("SELECT ")+cols+" FROM memory_locations WHERE node_id=?";sqlite3_prepare_v2(db_,q.c_str(),-1,&s.p,nullptr);sqlite3_bind_int64(s.p,1,id);if(sqlite3_step(s.p)!=SQLITE_ROW)return Result<MemoryLocation>::error(MemoriaStatus::ErrorNotFound,"location not found");return row(s.p);}
std::optional<uint64_t> CoordinatorDB::get_record_version(const std::string&id)const{auto x=find_location(id);if(!x)return {};return x.value.record_version;}
Result<std::vector<MemoryLocation>> CoordinatorDB::list_locations(const std::string&sec,const std::string&status)const{std::lock_guard<std::mutex>l(mutex_);if(!db_)return Result<std::vector<MemoryLocation>>::error(MemoriaStatus::ErrorNotOpen,"closed");std::string q=std::string("SELECT ")+cols+" FROM memory_locations WHERE (?='' OR sector_id=?) AND (?='' OR lifecycle_status=?) ORDER BY node_id";Stmt s;sqlite3_prepare_v2(db_,q.c_str(),-1,&s.p,nullptr);bindtext(s.p,1,sec);bindtext(s.p,2,sec);bindtext(s.p,3,status);bindtext(s.p,4,status);std::vector<MemoryLocation>v;int rc;while((rc=sqlite3_step(s.p))==SQLITE_ROW)v.push_back(row(s.p).value);if(rc!=SQLITE_DONE)return Result<std::vector<MemoryLocation>>::error(MemoriaStatus::ErrorStorageIo,sqlite3_errmsg(db_));return Result<std::vector<MemoryLocation>>::success(std::move(v));}
Result<std::vector<MemoryLocation>> CoordinatorDB::list_pinned_active_locations()const{auto x=list_locations("","active");if(!x)return x;auto&v=x.value;v.erase(std::remove_if(v.begin(),v.end(),[](const auto&a){return !a.is_pinned&&a.residency!=ResidencyTier::PinnedRam;}),v.end());return x;}
Result<void> CoordinatorDB::fill_stats(MemoriaStats&out)const{auto x=list_locations();if(!x)return Result<void>::error(x.status,x.error_message);out.total_records=x.value.size();out.store_revision=store_revision();for(auto&a:x.value){++out.count_by_sector[a.sector_id];if(a.is_pinned)++out.pinned_records_count;if(a.lifecycle_status=="active"){if(a.layer==MemoryLayer::Surface)++out.active_surface_count;else ++out.active_deep_count;}else if(a.lifecycle_status=="superseded")++out.superseded_count;else if(a.lifecycle_status=="archived")++out.archived_count;}return Result<void>::success();}
Result<void> CoordinatorDB::enqueue_index_retry(const IndexRetryEntry& item) {
 std::lock_guard<std::mutex> lock(mutex_);
 if(!db_)return Result<void>::error(MemoriaStatus::ErrorNotOpen,"closed");
 if(item.memory_id.empty()||item.sector_id.empty()||item.embedding.empty()||
    item.embedding.size()>static_cast<size_t>(std::numeric_limits<int>::max())/sizeof(float))
  return Result<void>::error(MemoriaStatus::ErrorInvalidConfig,"invalid vector-index retry item");
 Stmt stmt;
 const char* sql="INSERT INTO index_retry_queue(memory_id,sector_id,record_version,embedding) VALUES(?,?,?,?) ON CONFLICT(memory_id) DO UPDATE SET sector_id=excluded.sector_id,record_version=excluded.record_version,embedding=excluded.embedding";
 if(sqlite3_prepare_v2(db_,sql,-1,&stmt.p,nullptr)!=SQLITE_OK)return err(db_,"prepare retry enqueue");
 bindtext(stmt.p,1,item.memory_id);bindtext(stmt.p,2,item.sector_id);
 sqlite3_bind_int64(stmt.p,3,static_cast<sqlite3_int64>(item.record_version));
 const auto bytes=static_cast<int>(item.embedding.size()*sizeof(float));
 sqlite3_bind_blob(stmt.p,4,item.embedding.data(),bytes,SQLITE_TRANSIENT);
 return sqlite3_step(stmt.p)==SQLITE_DONE?Result<void>::success():err(db_,"enqueue vector-index retry");
}
Result<std::vector<IndexRetryEntry>> CoordinatorDB::list_index_retries(const std::string& sector)const {
 std::lock_guard<std::mutex> lock(mutex_);
 if(!db_)return Result<std::vector<IndexRetryEntry>>::error(MemoriaStatus::ErrorNotOpen,"closed");
 Stmt stmt;
 const char* sql="SELECT memory_id,sector_id,record_version,embedding FROM index_retry_queue WHERE (?='' OR sector_id=?) ORDER BY queue_id";
 if(sqlite3_prepare_v2(db_,sql,-1,&stmt.p,nullptr)!=SQLITE_OK)return Result<std::vector<IndexRetryEntry>>::error(MemoriaStatus::ErrorStorageIo,sqlite3_errmsg(db_));
 bindtext(stmt.p,1,sector);bindtext(stmt.p,2,sector);
 std::vector<IndexRetryEntry> items;int rc;
 while((rc=sqlite3_step(stmt.p))==SQLITE_ROW){
  IndexRetryEntry item;
  const auto* id=reinterpret_cast<const char*>(sqlite3_column_text(stmt.p,0));
  const auto* sid=reinterpret_cast<const char*>(sqlite3_column_text(stmt.p,1));
  if(id)item.memory_id=id;
  if(sid)item.sector_id=sid;
  item.record_version=static_cast<uint64_t>(sqlite3_column_int64(stmt.p,2));
  const void* blob=sqlite3_column_blob(stmt.p,3);const int bytes=sqlite3_column_bytes(stmt.p,3);
  if(!blob||bytes<=0||bytes%static_cast<int>(sizeof(float))!=0)
   return Result<std::vector<IndexRetryEntry>>::error(MemoriaStatus::ErrorStorageIo,"invalid embedding in vector-index retry queue");
  item.embedding.resize(static_cast<size_t>(bytes)/sizeof(float));
  std::memcpy(item.embedding.data(),blob,static_cast<size_t>(bytes));items.push_back(std::move(item));
 }
 if(rc!=SQLITE_DONE)return Result<std::vector<IndexRetryEntry>>::error(MemoriaStatus::ErrorStorageIo,sqlite3_errmsg(db_));
 return Result<std::vector<IndexRetryEntry>>::success(std::move(items));
}
Result<void> CoordinatorDB::remove_index_retry(const std::string& id) {
 std::lock_guard<std::mutex> lock(mutex_);
 if(!db_)return Result<void>::error(MemoriaStatus::ErrorNotOpen,"closed");
 Stmt stmt;if(sqlite3_prepare_v2(db_,"DELETE FROM index_retry_queue WHERE memory_id=?",-1,&stmt.p,nullptr)!=SQLITE_OK)return err(db_,"prepare retry removal");
 bindtext(stmt.p,1,id);
 return sqlite3_step(stmt.p)==SQLITE_DONE?Result<void>::success():err(db_,"remove vector-index retry");
}
Result<void> CoordinatorDB::enqueue_episode_consolidation(const EpisodeQueueEntry& entry) {
 std::lock_guard<std::mutex> lock(mutex_);
 if(!db_)return Result<void>::error(MemoriaStatus::ErrorNotOpen,"closed");
 if(entry.episode_id.empty())return Result<void>::error(MemoriaStatus::ErrorInvalidConfig,"empty episode_id");
 Stmt stmt;
 const char* sql="INSERT INTO episode_consolidation_queue(episode_id,session_id,from_turn,to_turn,created_at_ms,state) VALUES(?,?,?,?,?,?) ON CONFLICT(episode_id) DO UPDATE SET session_id=excluded.session_id,from_turn=excluded.from_turn,to_turn=excluded.to_turn,created_at_ms=excluded.created_at_ms,state=excluded.state";
 if(sqlite3_prepare_v2(db_,sql,-1,&stmt.p,nullptr)!=SQLITE_OK)return err(db_,"prepare episode queue enqueue");
 bindtext(stmt.p,1,entry.episode_id);
 bindtext(stmt.p,2,entry.session_id);
 sqlite3_bind_int64(stmt.p,3,static_cast<sqlite3_int64>(entry.from_turn));
 sqlite3_bind_int64(stmt.p,4,static_cast<sqlite3_int64>(entry.to_turn));
 sqlite3_bind_int64(stmt.p,5,entry.created_at_ms);
 bindtext(stmt.p,6,entry.state.empty()?"unassociated":entry.state);
 return sqlite3_step(stmt.p)==SQLITE_DONE?Result<void>::success():err(db_,"enqueue episode consolidation");
}
Result<void> CoordinatorDB::mark_episode_consolidation_state(const std::string& episode_id,const std::string& state) {
 std::lock_guard<std::mutex> lock(mutex_);
 if(!db_)return Result<void>::error(MemoriaStatus::ErrorNotOpen,"closed");
 Stmt stmt;
 if(sqlite3_prepare_v2(db_,"UPDATE episode_consolidation_queue SET state=? WHERE episode_id=?",-1,&stmt.p,nullptr)!=SQLITE_OK)return err(db_,"prepare episode queue state");
 bindtext(stmt.p,1,state);
 bindtext(stmt.p,2,episode_id);
 return sqlite3_step(stmt.p)==SQLITE_DONE?Result<void>::success():err(db_,"update episode consolidation state");
}
std::optional<EpisodeQueueEntry> CoordinatorDB::next_unassociated_episode() const {
 std::lock_guard<std::mutex> lock(mutex_);
 if(!db_)return std::nullopt;
 Stmt stmt;
 const char* sql="SELECT episode_id,session_id,from_turn,to_turn,created_at_ms,state FROM episode_consolidation_queue WHERE state='unassociated' ORDER BY created_at_ms ASC, rowid ASC LIMIT 1";
 if(sqlite3_prepare_v2(db_,sql,-1,&stmt.p,nullptr)!=SQLITE_OK)return std::nullopt;
 if(sqlite3_step(stmt.p)!=SQLITE_ROW)return std::nullopt;
 EpisodeQueueEntry e;
 const auto* eid=reinterpret_cast<const char*>(sqlite3_column_text(stmt.p,0));
 const auto* sid=reinterpret_cast<const char*>(sqlite3_column_text(stmt.p,1));
 const auto* st=reinterpret_cast<const char*>(sqlite3_column_text(stmt.p,5));
 if(eid)e.episode_id=eid;
 if(sid)e.session_id=sid;
 e.from_turn=static_cast<uint64_t>(sqlite3_column_int64(stmt.p,2));
 e.to_turn=static_cast<uint64_t>(sqlite3_column_int64(stmt.p,3));
 e.created_at_ms=sqlite3_column_int64(stmt.p,4);
 if(st)e.state=st;
 return e;
}
std::string CoordinatorDB::latest_episode_queue_id() const {
 std::lock_guard<std::mutex> lock(mutex_);
 if(!db_)return {};
 Stmt stmt;
 if(sqlite3_prepare_v2(db_,"SELECT episode_id FROM episode_consolidation_queue ORDER BY created_at_ms DESC, rowid DESC LIMIT 1",-1,&stmt.p,nullptr)!=SQLITE_OK)return {};
 if(sqlite3_step(stmt.p)!=SQLITE_ROW)return {};
 const auto* eid=reinterpret_cast<const char*>(sqlite3_column_text(stmt.p,0));
 return eid?std::string(eid):std::string();
}
std::vector<std::string> CoordinatorDB::episode_queue_ids_exceeding(size_t max_active) const {
 std::lock_guard<std::mutex> lock(mutex_);
 if(!db_)return {};
 Stmt cnt;
 if(sqlite3_prepare_v2(db_,"SELECT COUNT(*) FROM episode_consolidation_queue WHERE state IN ('unassociated','associated')",-1,&cnt.p,nullptr)!=SQLITE_OK)return {};
 int64_t total=sqlite3_step(cnt.p)==SQLITE_ROW?sqlite3_column_int64(cnt.p,0):0;
 if(total<=static_cast<int64_t>(max_active))return {};
 const int64_t excess=total-static_cast<int64_t>(max_active);
 Stmt sel;
 const char* sql="SELECT episode_id FROM episode_consolidation_queue WHERE state IN ('unassociated','associated') ORDER BY CASE state WHEN 'associated' THEN 0 ELSE 1 END ASC, created_at_ms ASC, rowid ASC LIMIT ?";
 if(sqlite3_prepare_v2(db_,sql,-1,&sel.p,nullptr)!=SQLITE_OK)return {};
 sqlite3_bind_int64(sel.p,1,excess);
 std::vector<std::string> ids;
 while(sqlite3_step(sel.p)==SQLITE_ROW){
  const auto* eid=reinterpret_cast<const char*>(sqlite3_column_text(sel.p,0));
  if(eid)ids.emplace_back(eid);
 }
 return ids;
}
std::vector<std::string> CoordinatorDB::episode_ids_expired(int64_t now_ms,int64_t ttl_ms) const {
 std::lock_guard<std::mutex> lock(mutex_);
 if(!db_||ttl_ms<=0)return {};
 const int64_t cutoff=now_ms-ttl_ms;
 Stmt sel;
 const char* sql=
  "SELECT episode_id FROM episode_consolidation_queue "
  "WHERE state IN ('unassociated','associated') AND created_at_ms<=? "
  "UNION "
  "SELECT memory_id FROM memory_locations "
  "WHERE sector_id='episode' AND lifecycle_status='active_deep' AND updated_at<=?";
 if(sqlite3_prepare_v2(db_,sql,-1,&sel.p,nullptr)!=SQLITE_OK)return {};
 sqlite3_bind_int64(sel.p,1,cutoff);
 sqlite3_bind_int64(sel.p,2,cutoff);
 std::vector<std::string> ids;
 while(sqlite3_step(sel.p)==SQLITE_ROW){
  const auto* eid=reinterpret_cast<const char*>(sqlite3_column_text(sel.p,0));
  if(eid)ids.emplace_back(eid);
 }
 return ids;
}
size_t CoordinatorDB::active_episode_queue_count() const {
 std::lock_guard<std::mutex> lock(mutex_);
 if(!db_)return 0;
 Stmt cnt;
 if(sqlite3_prepare_v2(db_,"SELECT COUNT(*) FROM episode_consolidation_queue WHERE state IN ('unassociated','associated')",-1,&cnt.p,nullptr)!=SQLITE_OK)return 0;
 return sqlite3_step(cnt.p)==SQLITE_ROW?static_cast<size_t>(sqlite3_column_int64(cnt.p,0)):0;
}
SqliteHandleView CoordinatorDB::handle_view()const noexcept{return {db_,&mutex_};}
}
