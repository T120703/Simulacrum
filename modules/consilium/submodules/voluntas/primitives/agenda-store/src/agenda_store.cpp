#include "consilium/voluntas/session_visibility.hpp"
#include "consilium/voluntas/agenda_store.hpp"
#include <sqlite3.h>
#include <algorithm>
#include <cmath>
#include <limits>
#include <mutex>
#include <unordered_map>
#include <unordered_set>
namespace simulacrum::consilium::voluntas {
namespace {
bool valid(const AgendaItem& i) { return i.id>=0 && i.parent_id>=0 && std::isfinite(i.urgency) && std::isfinite(i.importance) && std::isfinite(i.social_expectation); }
bool matches(const AgendaItem& i,const AgendaFilter& f) {
    return (!f.open_only||is_open_status(i.status)) && (f.parent_id<0||f.parent_id==i.parent_id) &&
        (f.session_id.empty()||detail::session_visible(i,f.session_id)) &&
        (f.include_persistent||i.horizon==GoalHorizon::Session) && (f.topic_id.empty()||f.topic_id==i.topic_id) && (!f.kind||*f.kind==i.kind);
}
void sort_items(std::vector<AgendaItem>& v) { std::sort(v.begin(),v.end(),[](const auto&a,const auto&b){
    if(a.urgency!=b.urgency)return a.urgency>b.urgency;
    if(a.sequence_order!=b.sequence_order)return a.sequence_order<b.sequence_order;
    return a.id<b.id;
}); }
bool resolve(const std::vector<AgendaBatchEntry>& es,const std::unordered_set<IntentionId>& existing,
             IntentionId next,std::vector<AgendaItem>& result,std::vector<IntentionId>& ids) {
    std::unordered_map<std::string,IntentionId> refs; std::unordered_set<IntentionId> used=existing;
    for(const auto& e:es) { if(e.ref.empty()||refs.count(e.ref)||!valid(e.item))return false;
        if(e.item.id>0) { if(!used.insert(e.item.id).second)return false; refs[e.ref]=e.item.id; }
    }
    for(const auto& e:es)if(!refs.count(e.ref)) { while(used.count(next))++next; refs[e.ref]=next; used.insert(next++); }
    for(const auto& e:es) {
        auto i=e.item; i.id=refs.at(e.ref);
        if(!e.parent_ref.empty()) { auto it=refs.find(e.parent_ref);if(it==refs.end())return false;i.parent_id=it->second; }
        for(const auto& d:e.depends_on_refs) { auto it=refs.find(d);if(it==refs.end())return false;i.depends_on.push_back(it->second); }
        ids.push_back(i.id);result.push_back(std::move(i));
    }
    // Check resolved IDs, including mixed numeric and symbolic references.
    std::unordered_map<IntentionId,size_t> incoming;
    std::unordered_map<IntentionId,std::vector<IntentionId>> users;
    for(const auto& item:result)incoming.emplace(item.id,0);
    for(const auto& item:result){
        auto link=[&](IntentionId id){
            if(!incoming.count(id))return;
            ++incoming[item.id];
            users[id].push_back(item.id);
        };
        link(item.parent_id);
        for(auto dep:item.depends_on)link(dep);
    }
    std::vector<IntentionId> ready;
    for(const auto& [id,count]:incoming)if(!count)ready.push_back(id);
    for(size_t i=0;i<ready.size();++i)
        for(auto id:users[ready[i]])if(!--incoming[id])ready.push_back(id);
    if(ready.size()!=result.size())return false;
    return true;
}
bool exec(sqlite3* db,const char* sql) { return sqlite3_exec(db,sql,nullptr,nullptr,nullptr)==SQLITE_OK; }
struct Statement { sqlite3_stmt* p=nullptr; Statement(sqlite3*db,const char*sql){sqlite3_prepare_v2(db,sql,-1,&p,nullptr);} ~Statement(){sqlite3_finalize(p);} explicit operator bool()const{return p!=nullptr;} };
void bind(sqlite3_stmt*p,int n,const std::string& s){sqlite3_bind_text(p,n,s.c_str(),static_cast<int>(s.size()),SQLITE_TRANSIENT);}
std::string text(sqlite3_stmt*p,int n){const auto*x=sqlite3_column_text(p,n);return x?std::string(reinterpret_cast<const char*>(x),sqlite3_column_bytes(p,n)):std::string{};}
IntentionId next_id(sqlite3*db){Statement st(db,"SELECT value FROM voluntas_meta WHERE key='next_id'");if(st&&sqlite3_step(st.p)==SQLITE_ROW)return std::stoll(text(st.p,0));return 1;}
bool save_next(sqlite3*db,IntentionId id){Statement st(db,"INSERT OR REPLACE INTO voluntas_meta(key,value) VALUES('next_id',CAST(?1 AS TEXT))");if(!st)return false;if(sqlite3_bind_int64(st.p,1,id)!=SQLITE_OK)return false;return sqlite3_step(st.p)==SQLITE_DONE;}
bool schema_v1(sqlite3*db){Statement st(db,"SELECT value FROM voluntas_meta WHERE key='schema_version'");return st&&sqlite3_step(st.p)==SQLITE_ROW&&text(st.p,0)=="1";}
constexpr const char* item_columns = "id,parent_id,kind,status,horizon,session_id,topic_id,summary,blocked_reason,paused,sequence_order,urgency,importance,social_expectation,defer_until_ms,batch_correlation_id,external_emitted_id,payload,created_at_ms,updated_at_ms";
constexpr const char* schema =
    "CREATE TABLE IF NOT EXISTS voluntas_meta(key TEXT PRIMARY KEY,value TEXT NOT NULL);"
    "CREATE TABLE IF NOT EXISTS voluntas_items("
    "id INTEGER PRIMARY KEY,parent_id INTEGER NOT NULL,kind INTEGER NOT NULL,status INTEGER NOT NULL,"
    "horizon INTEGER NOT NULL,session_id TEXT NOT NULL,topic_id TEXT NOT NULL,summary TEXT NOT NULL,"
    "blocked_reason TEXT NOT NULL,paused INTEGER NOT NULL,sequence_order INTEGER NOT NULL,"
    "urgency REAL NOT NULL,importance REAL NOT NULL,social_expectation REAL NOT NULL,"
    "defer_until_ms INTEGER NOT NULL,batch_correlation_id TEXT NOT NULL,external_emitted_id TEXT NOT NULL,"
    "payload TEXT NOT NULL,created_at_ms INTEGER NOT NULL,updated_at_ms INTEGER NOT NULL);"
    "CREATE INDEX IF NOT EXISTS voluntas_session ON voluntas_items(session_id);"
    "CREATE INDEX IF NOT EXISTS voluntas_status ON voluntas_items(status);"
    "CREATE INDEX IF NOT EXISTS voluntas_topic ON voluntas_items(topic_id);"
    "CREATE TABLE IF NOT EXISTS voluntas_item_deps(item_id INTEGER NOT NULL REFERENCES voluntas_items(id) ON DELETE CASCADE,position INTEGER NOT NULL,"
    "dependency_id INTEGER NOT NULL,PRIMARY KEY(item_id,position));"
    "CREATE TABLE IF NOT EXISTS voluntas_revisions(revision_id INTEGER PRIMARY KEY,item_id INTEGER NOT NULL,"
    "session_id TEXT NOT NULL,note TEXT NOT NULL,created_at_ms INTEGER NOT NULL);"
    "INSERT OR IGNORE INTO voluntas_meta VALUES('schema_version','1');";
bool initialize(sqlite3* db){
    if(!exec(db,"BEGIN IMMEDIATE"))return false;
    bool ok=exec(db,schema)&&schema_v1(db);
    if(ok){
        Statement fk(db,"PRAGMA foreign_key_list(voluntas_item_deps)");
        if(!fk)ok=false;
        else if(sqlite3_step(fk.p)==SQLITE_DONE){
            ok=exec(db,"ALTER TABLE voluntas_item_deps RENAME TO voluntas_deps_v1_old;") &&
               exec(db,schema) &&
               exec(db,"INSERT INTO voluntas_item_deps(item_id,position,dependency_id) "
                       "SELECT item_id,position,dependency_id FROM voluntas_deps_v1_old;"
                       "DROP TABLE voluntas_deps_v1_old;");
        }
    }
    if(ok){Statement st(db,"SELECT parent_id,kind,status,session_id,summary,payload FROM voluntas_items LIMIT 0");ok=static_cast<bool>(st);}
    if(ok)ok=exec(db,"COMMIT");
    if(!ok)exec(db,"ROLLBACK");
    return ok;
}
bool dependencies(sqlite3*db,AgendaItem& i){
    Statement st(db,"SELECT dependency_id FROM voluntas_item_deps WHERE item_id=?1 ORDER BY position");
    if(!st)return false;
    sqlite3_bind_int64(st.p,1,i.id);
    int rc=SQLITE_OK;
    while((rc=sqlite3_step(st.p))==SQLITE_ROW)i.depends_on.push_back(sqlite3_column_int64(st.p,0));
    return rc==SQLITE_DONE;
}
AgendaItem read_item(sqlite3_stmt* st){
    AgendaItem i;
    i.id=sqlite3_column_int64(st,0);i.parent_id=sqlite3_column_int64(st,1);
    i.kind=static_cast<IntentionKind>(sqlite3_column_int(st,2));i.status=static_cast<IntentionStatus>(sqlite3_column_int(st,3));
    i.horizon=static_cast<GoalHorizon>(sqlite3_column_int(st,4));i.session_id=text(st,5);
    i.topic_id=text(st,6);i.summary=text(st,7);i.blocked_reason=text(st,8);
    i.paused=sqlite3_column_int(st,9)!=0;i.sequence_order=static_cast<size_t>(sqlite3_column_int64(st,10));
    i.urgency=static_cast<float>(sqlite3_column_double(st,11));i.importance=static_cast<float>(sqlite3_column_double(st,12));
    i.social_expectation=static_cast<float>(sqlite3_column_double(st,13));i.defer_until_ms=sqlite3_column_int64(st,14);
    i.batch_correlation_id=text(st,15);i.external_emitted_id=text(st,16);i.payload=text(st,17);
    i.created_at_ms=sqlite3_column_int64(st,18);i.updated_at_ms=sqlite3_column_int64(st,19);
    return i;
}
bool put(sqlite3*db,const AgendaItem&i,bool update){
    if(i.sequence_order>static_cast<size_t>(std::numeric_limits<sqlite3_int64>::max()))return false;
    const char* insert="INSERT INTO voluntas_items(id,parent_id,kind,status,horizon,session_id,topic_id,summary,blocked_reason,paused,sequence_order,urgency,importance,social_expectation,defer_until_ms,batch_correlation_id,external_emitted_id,payload,created_at_ms,updated_at_ms) VALUES(?1,?2,?3,?4,?5,?6,?7,?8,?9,?10,?11,?12,?13,?14,?15,?16,?17,?18,?19,?20)";
    const char* change="UPDATE voluntas_items SET parent_id=?2,kind=?3,status=?4,horizon=?5,session_id=?6,topic_id=?7,summary=?8,blocked_reason=?9,paused=?10,sequence_order=?11,urgency=?12,importance=?13,social_expectation=?14,defer_until_ms=?15,batch_correlation_id=?16,external_emitted_id=?17,payload=?18,created_at_ms=?19,updated_at_ms=?20 WHERE id=?1";
    Statement st(db,update?change:insert);if(!st)return false;
    sqlite3_bind_int64(st.p,1,i.id);sqlite3_bind_int64(st.p,2,i.parent_id);
    sqlite3_bind_int(st.p,3,static_cast<int>(i.kind));sqlite3_bind_int(st.p,4,static_cast<int>(i.status));
    sqlite3_bind_int(st.p,5,static_cast<int>(i.horizon));bind(st.p,6,i.session_id);
    bind(st.p,7,i.topic_id);bind(st.p,8,i.summary);bind(st.p,9,i.blocked_reason);
    sqlite3_bind_int(st.p,10,i.paused?1:0);sqlite3_bind_int64(st.p,11,static_cast<sqlite3_int64>(i.sequence_order));
    sqlite3_bind_double(st.p,12,i.urgency);sqlite3_bind_double(st.p,13,i.importance);
    sqlite3_bind_double(st.p,14,i.social_expectation);sqlite3_bind_int64(st.p,15,i.defer_until_ms);
    bind(st.p,16,i.batch_correlation_id);bind(st.p,17,i.external_emitted_id);bind(st.p,18,i.payload);
    sqlite3_bind_int64(st.p,19,i.created_at_ms);sqlite3_bind_int64(st.p,20,i.updated_at_ms);
    if(sqlite3_step(st.p)!=SQLITE_DONE||(update&&sqlite3_changes(db)!=1))return false;
    Statement del(db,"DELETE FROM voluntas_item_deps WHERE item_id=?1");if(!del)return false;
    sqlite3_bind_int64(del.p,1,i.id);if(sqlite3_step(del.p)!=SQLITE_DONE)return false;
    for(size_t n=0;n<i.depends_on.size();++n){
        Statement dep(db,"INSERT INTO voluntas_item_deps(item_id,position,dependency_id) VALUES(?1,?2,?3)");
        if(!dep)return false;
        sqlite3_bind_int64(dep.p,1,i.id);sqlite3_bind_int64(dep.p,2,static_cast<sqlite3_int64>(n));
        sqlite3_bind_int64(dep.p,3,i.depends_on[n]);if(sqlite3_step(dep.p)!=SQLITE_DONE)return false;
    }
    return true;
}
std::vector<AgendaItem> load(sqlite3*db){
    std::vector<AgendaItem> v;
    const std::string sql=std::string("SELECT ")+item_columns+" FROM voluntas_items ORDER BY id";
    Statement st(db,sql.c_str());if(!st)return v;
    while(sqlite3_step(st.p)==SQLITE_ROW){auto i=read_item(st.p);if(dependencies(db,i))v.push_back(std::move(i));}
    return v;
}
}
IntentionId InMemoryAgendaStore::create(AgendaItem i){std::unique_lock l(mutex_);if(!valid(i))return 0;if(i.id>0){for(const auto&x:items_)if(x.id==i.id)return 0;next_id_=std::max(next_id_,i.id+1);}else i.id=next_id_++;auto id=i.id;items_.push_back(std::move(i));return id;}
bool InMemoryAgendaStore::update(const AgendaItem&i){std::unique_lock l(mutex_);if(!valid(i)||i.id<=0)return false;for(auto&x:items_)if(x.id==i.id){x=i;return true;}return false;}
bool InMemoryAgendaStore::create_batch(const std::vector<AgendaBatchEntry>&es,std::vector<IntentionId>*out){std::unique_lock l(mutex_);std::unordered_set<IntentionId> used;for(auto&i:items_)used.insert(i.id);std::vector<AgendaItem> rows;std::vector<IntentionId> ids;if(!resolve(es,used,next_id_,rows,ids))return false;for(auto&i:rows){next_id_=std::max(next_id_,i.id+1);items_.push_back(std::move(i));}if(out)*out=std::move(ids);return true;}
std::optional<AgendaItem> InMemoryAgendaStore::get(IntentionId id)const{std::shared_lock l(mutex_);for(auto&i:items_)if(i.id==id)return i;return{};}
std::vector<AgendaItem> InMemoryAgendaStore::list(const AgendaFilter&f)const{std::shared_lock l(mutex_);std::vector<AgendaItem>v;for(auto&i:items_)if(matches(i,f))v.push_back(i);sort_items(v);return v;}
int64_t InMemoryAgendaStore::add_revision(WorkRevision r){std::unique_lock l(mutex_);if(r.item_id<=0||std::none_of(items_.begin(),items_.end(),[&](const auto&i){return i.id==r.item_id;}))return 0;r.revision_id=next_revision_id_++;revisions_.push_back(r);return r.revision_id;}
std::vector<WorkRevision> InMemoryAgendaStore::list_revisions(IntentionId id)const{std::shared_lock l(mutex_);std::vector<WorkRevision>v;for(auto&r:revisions_)if(id<=0||r.item_id==id)v.push_back(r);return v;}
PruneResult InMemoryAgendaStore::prune_closed(const PruneOptions&o){std::unique_lock l(mutex_);std::sort(items_.begin(),items_.end(),[](const auto&a,const auto&b){auto ta=a.updated_at_ms>0?a.updated_at_ms:a.created_at_ms;auto tb=b.updated_at_ms>0?b.updated_at_ms:b.created_at_ms;return ta==tb?a.id<b.id:ta<tb;});PruneResult r;std::unordered_set<IntentionId>refs;if(o.keep_open_dependencies)for(auto&i:items_)if(is_open_status(i.status)){if(i.parent_id>0)refs.insert(i.parent_id);for(auto d:i.depends_on)refs.insert(d);}for(auto it=items_.begin();it!=items_.end();){bool eligible=(it->status==IntentionStatus::Completed&&o.include_completed)||(it->status==IntentionStatus::Cancelled&&o.include_cancelled);auto ts=it->updated_at_ms>0?it->updated_at_ms:it->created_at_ms;if(!eligible||(o.min_age_ms>0&&(o.now_ms<=0||ts>o.now_ms-o.min_age_ms))){++it;continue;}if(o.keep_open_dependencies&&refs.count(it->id)){++r.skipped_referenced;++it;continue;}if(o.max_items&&r.pruned_items>=o.max_items)break;auto id=it->id;it=items_.erase(it);++r.pruned_items;revisions_.erase(std::remove_if(revisions_.begin(),revisions_.end(),[&](auto&x){return x.item_id==id;}),revisions_.end());}return r;}
void InMemoryAgendaStore::clear(){std::unique_lock l(mutex_);items_.clear();revisions_.clear();next_id_=1;next_revision_id_=1;}
SqliteAgendaStore::~SqliteAgendaStore(){close();}
bool SqliteAgendaStore::open(const std::string&path,std::string*e){std::unique_lock state(state_mutex_);close_locked();sqlite3* db=nullptr;if(sqlite3_open(path.c_str(),&db)!=SQLITE_OK){if(e)*e=db?sqlite3_errmsg(db):"sqlite open failed";sqlite3_close(db);return false;}sqlite3_busy_timeout(db,5000);std::unique_lock lock(owned_db_mutex_);if(!exec(db,"PRAGMA temp_store=MEMORY")||!exec(db,"PRAGMA foreign_keys=ON")||!initialize(db)){if(e)*e=std::string("SQLite schema initialization failed: ")+sqlite3_errmsg(db);sqlite3_close(db);return false;}db_=db;db_mutex_=&owned_db_mutex_;owns_db_=true;last_error_.clear();if(e)e->clear();return true;}
bool SqliteAgendaStore::attach(SqliteHandleView h,std::string*e){if(!h.db||!h.mutex){if(e)*e="invalid borrowed sqlite handle";return false;}std::unique_lock state(state_mutex_);close_locked();std::unique_lock lock(*h.mutex);if(!initialize(h.db)){if(e)*e="SQLite schema initialization failed or unsupported schema_version";return false;}db_=h.db;db_mutex_=h.mutex;owns_db_=false;last_error_.clear();if(e)e->clear();return true;}
void SqliteAgendaStore::close(){
    std::unique_lock state(state_mutex_);
    close_locked();
}
void SqliteAgendaStore::close_locked(){if(db_){std::unique_lock lock(*db_mutex_);if(owns_db_)sqlite3_close(db_);}db_=nullptr;db_mutex_=nullptr;owns_db_=false;}
bool SqliteAgendaStore::is_open()const{std::shared_lock l(state_mutex_);return db_!=nullptr;}
IntentionId SqliteAgendaStore::create(AgendaItem i){
    std::shared_lock state(state_mutex_);
    if(!db_){last_error_="db not open";return 0;}
    if(!valid(i)){last_error_="invalid agenda item";return 0;}
    std::unique_lock lock(*db_mutex_);
    if(!exec(db_,"BEGIN IMMEDIATE")){last_error_=std::string("BEGIN IMMEDIATE: ")+sqlite3_errmsg(db_);return 0;}
    auto next=next_id(db_);
    if(i.id==0)i.id=next;
    bool ok=put(db_,i,false);
    if(!ok)last_error_=std::string("put(id=")+std::to_string(i.id)+"): "+sqlite3_errmsg(db_);
    if(ok){ok=save_next(db_,std::max(next,i.id+1));if(!ok)last_error_=std::string("save_next: ")+sqlite3_errmsg(db_);}
    if(ok){ok=exec(db_,"COMMIT");if(!ok)last_error_=std::string("COMMIT: ")+sqlite3_errmsg(db_);}
    if(!ok)exec(db_,"ROLLBACK");
    else last_error_.clear();
    return ok?i.id:0;
}
bool SqliteAgendaStore::update(const AgendaItem&i){std::shared_lock state(state_mutex_);if(!db_||!valid(i)||i.id<=0)return false;std::unique_lock lock(*db_mutex_);if(!exec(db_,"BEGIN IMMEDIATE"))return false;bool ok=put(db_,i,true);if(ok)ok=exec(db_,"COMMIT");if(!ok)exec(db_,"ROLLBACK");return ok;}
bool SqliteAgendaStore::create_batch(const std::vector<AgendaBatchEntry>&es,std::vector<IntentionId>*out){std::shared_lock state(state_mutex_);if(!db_)return false;std::unique_lock lock(*db_mutex_);if(!exec(db_,"BEGIN IMMEDIATE"))return false;auto existing=load(db_);std::unordered_set<IntentionId> used;IntentionId next=next_id(db_);for(auto&i:existing)used.insert(i.id);std::vector<AgendaItem> rows;std::vector<IntentionId> ids;bool ok=resolve(es,used,next,rows,ids);for(auto&i:rows)if(ok){ok=put(db_,i,false);next=std::max(next,i.id+1);}if(ok)ok=save_next(db_,next);if(ok)ok=exec(db_,"COMMIT");if(!ok)exec(db_,"ROLLBACK");if(ok&&out)*out=std::move(ids);return ok;}
std::optional<AgendaItem> SqliteAgendaStore::get(IntentionId id)const{std::shared_lock state(state_mutex_);if(!db_)return{};std::unique_lock lock(*db_mutex_);const std::string sql=std::string("SELECT ")+item_columns+" FROM voluntas_items WHERE id=?1";Statement st(db_,sql.c_str());if(!st)return{};sqlite3_bind_int64(st.p,1,id);if(sqlite3_step(st.p)!=SQLITE_ROW)return{};auto i=read_item(st.p);if(!dependencies(db_,i))return{};return i;}
std::vector<AgendaItem> SqliteAgendaStore::list(const AgendaFilter&f)const{std::shared_lock state(state_mutex_);if(!db_)return{};std::unique_lock lock(*db_mutex_);auto all=load(db_);all.erase(std::remove_if(all.begin(),all.end(),[&](const auto&i){return !matches(i,f);}),all.end());sort_items(all);return all;}
int64_t SqliteAgendaStore::add_revision(WorkRevision r){std::shared_lock state(state_mutex_);if(!db_||r.item_id<=0)return 0;std::unique_lock lock(*db_mutex_);Statement st(db_,"INSERT INTO voluntas_revisions(item_id,session_id,note,created_at_ms) SELECT ?1,?2,?3,?4 WHERE EXISTS(SELECT 1 FROM voluntas_items WHERE id=?1)");if(!st)return 0;sqlite3_bind_int64(st.p,1,r.item_id);bind(st.p,2,r.session_id);bind(st.p,3,r.note);sqlite3_bind_int64(st.p,4,r.created_at_ms);if(sqlite3_step(st.p)!=SQLITE_DONE||sqlite3_changes(db_)!=1)return 0;return sqlite3_last_insert_rowid(db_);}
std::vector<WorkRevision> SqliteAgendaStore::list_revisions(IntentionId id)const{std::shared_lock state(state_mutex_);std::vector<WorkRevision> v;if(!db_)return v;std::unique_lock lock(*db_mutex_);Statement st(db_,"SELECT revision_id,item_id,session_id,note,created_at_ms FROM voluntas_revisions WHERE ?1<=0 OR item_id=?1 ORDER BY revision_id");if(!st)return v;sqlite3_bind_int64(st.p,1,id);while(sqlite3_step(st.p)==SQLITE_ROW){WorkRevision r;r.revision_id=sqlite3_column_int64(st.p,0);r.item_id=sqlite3_column_int64(st.p,1);r.session_id=text(st.p,2);r.note=text(st.p,3);r.created_at_ms=sqlite3_column_int64(st.p,4);v.push_back(std::move(r));}return v;}
PruneResult SqliteAgendaStore::prune_closed(const PruneOptions&o){std::shared_lock state(state_mutex_);PruneResult r;if(!db_)return r;std::unique_lock lock(*db_mutex_);if(!exec(db_,"BEGIN IMMEDIATE"))return r;auto rows=load(db_);std::unordered_set<IntentionId> refs;if(o.keep_open_dependencies)for(const auto&i:rows)if(is_open_status(i.status)){if(i.parent_id>0)refs.insert(i.parent_id);for(auto d:i.depends_on)refs.insert(d);}std::sort(rows.begin(),rows.end(),[](const auto&a,const auto&b){auto ta=a.updated_at_ms>0?a.updated_at_ms:a.created_at_ms;auto tb=b.updated_at_ms>0?b.updated_at_ms:b.created_at_ms;return ta==tb?a.id<b.id:ta<tb;});bool ok=true;for(const auto&i:rows){bool eligible=(i.status==IntentionStatus::Completed&&o.include_completed)||(i.status==IntentionStatus::Cancelled&&o.include_cancelled);auto ts=i.updated_at_ms>0?i.updated_at_ms:i.created_at_ms;if(!eligible||(o.min_age_ms>0&&(o.now_ms<=0||ts>o.now_ms-o.min_age_ms)))continue;if(refs.count(i.id)){++r.skipped_referenced;continue;}if(o.max_items&&r.pruned_items>=o.max_items)break;Statement del(db_,"DELETE FROM voluntas_items WHERE id=?1");Statement deps(db_,"DELETE FROM voluntas_item_deps WHERE item_id=?1");Statement rev(db_,"DELETE FROM voluntas_revisions WHERE item_id=?1");if(!del||!deps||!rev){ok=false;break;}for(auto*p:{del.p,deps.p,rev.p}){sqlite3_bind_int64(p,1,i.id);if(sqlite3_step(p)!=SQLITE_DONE)ok=false;}if(!ok)break;++r.pruned_items;}if(ok)ok=exec(db_,"COMMIT");if(!ok){exec(db_,"ROLLBACK");return{};}return r;}
void SqliteAgendaStore::clear(){std::shared_lock state(state_mutex_);if(!db_)return;std::unique_lock lock(*db_mutex_);if(!exec(db_,"BEGIN IMMEDIATE"))return;if(exec(db_,"DELETE FROM voluntas_revisions;DELETE FROM voluntas_item_deps;DELETE FROM voluntas_items;")&&save_next(db_,1))exec(db_,"COMMIT");else exec(db_,"ROLLBACK");}
}
