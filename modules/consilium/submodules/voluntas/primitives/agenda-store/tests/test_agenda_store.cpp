#include "consilium/voluntas/agenda_store.hpp"
#include "consilium/voluntas/agenda_json.hpp"
#include <sqlite3.h>
#include <iostream>
#include <filesystem>
#include <cstdlib>
#include <shared_mutex>
#include <stdexcept>
#include <atomic>
#include <mutex>
#include <thread>
#include <vector>
#include <chrono>
#include <cmath>
using namespace simulacrum::consilium::voluntas;
static void check(bool b, const char* m) { if (!b) throw std::runtime_error(m); }
static void contract(IAgendaStore& s) {
    check(s.is_open(), "open");
    AgendaItem root; root.id=41; root.summary="root"; root.payload=R"({"x":1})";
    check(s.create_item(root)==41, "explicit id");
    check(s.create_item(root)==0, "duplicate explicit id rejected");
    AgendaBatchEntry a; a.ref="child"; a.parent_ref="parent"; a.depends_on_refs={"parent"}; a.item.summary="child";
    AgendaBatchEntry b; b.ref="parent"; b.item.summary="parent";
    std::vector<IntentionId> ids;
    check(s.create_batch({a,b}, &ids) && ids.size()==2, "forward batch references");
    check(s.get_item(ids[0])->parent_id==ids[1] && s.get_item(ids[0])->depends_on==std::vector<IntentionId>{ids[1]}, "resolved relations");
    const auto before=s.list_items().size();
    AgendaBatchEntry invalid; invalid.ref="bad"; invalid.parent_ref="missing";
    check(!s.create_batch({invalid}, &ids) && s.list_items().size()==before, "batch atomic failure");
    auto item=*s.get_item(41); item.summary="updated"; check(s.update_item(item), "update");
    check(s.get_item(41)->summary=="updated", "read update");
    WorkRevision rev; rev.item_id=41; rev.note="note"; check(s.add_revision(rev)>0, "revision");
    check(s.list_revisions(41).size()==1, "revision read");
    item.status=IntentionStatus::Completed; check(s.update_item(item), "close");
    PruneOptions p; p.keep_open_dependencies=false; check(s.prune(p).pruned_items==1, "prune");
    check(!s.get_item(41) && s.list_revisions(41).empty(), "prune revision cascade");
    AgendaItem highest; highest.id=900; highest.status=IntentionStatus::Completed;
    check(s.create_item(highest)==900,"high explicit id");
    check(s.prune(p).pruned_items==1,"prune high id");
    check(s.create_item(AgendaItem{})>900,"auto id not reused after pruning");
    s.clear(); AgendaItem newer; newer.status=IntentionStatus::Completed; newer.updated_at_ms=900;
    auto newer_id=s.create_item(newer); AgendaItem older=newer; older.updated_at_ms=100;
    auto older_id=s.create_item(older); PruneOptions oldest; oldest.max_items=1;
    check(s.prune(oldest).pruned_items==1 && s.get_item(newer_id).has_value() && !s.get_item(older_id),"oldest closed pruned first");
    s.clear(); check(s.list_items().empty(), "clear");
}
static void projection(sqlite3* raw, SqliteAgendaStore& store, std::shared_mutex& mutex) {
    sqlite3_stmt* schema_check=nullptr;
    check(sqlite3_prepare_v2(raw,"SELECT count(*) FROM pragma_foreign_key_list('voluntas_item_deps') WHERE on_delete='CASCADE'",-1,&schema_check,nullptr)==SQLITE_OK,"read cascade schema");
    check(sqlite3_step(schema_check)==SQLITE_ROW&&sqlite3_column_int(schema_check,0)==1,"cascade schema");
    sqlite3_finalize(schema_check);
    AgendaItem item; item.id=700; item.parent_id=18; item.kind=IntentionKind::Action;
    item.status=IntentionStatus::Deferred; item.session_id="projection"; item.summary="before";
    item.payload=R"({"opaque":true})"; item.depends_on={11,12};
    check(store.create_item(item)==700,"projected create");
    {
        std::unique_lock<std::shared_mutex> lock(mutex);
        sqlite3_stmt* stmt=nullptr;
        check(sqlite3_prepare_v2(raw,"SELECT parent_id,kind,status,session_id,summary,payload FROM voluntas_items WHERE id=700",-1,&stmt,nullptr)==SQLITE_OK,"explicit item columns");
        check(sqlite3_step(stmt)==SQLITE_ROW && sqlite3_column_int64(stmt,0)==18 && sqlite3_column_int(stmt,1)==static_cast<int>(IntentionKind::Action) && sqlite3_column_int(stmt,2)==static_cast<int>(IntentionStatus::Deferred) && std::string(reinterpret_cast<const char*>(sqlite3_column_text(stmt,3)))=="projection" && std::string(reinterpret_cast<const char*>(sqlite3_column_text(stmt,4)))=="before" && std::string(reinterpret_cast<const char*>(sqlite3_column_text(stmt,5)))==item.payload,"projected values");
        sqlite3_finalize(stmt);
        check(sqlite3_exec(raw,"UPDATE voluntas_items SET summary='after' WHERE id=700; DELETE FROM voluntas_item_deps WHERE item_id=700; INSERT INTO voluntas_item_deps(item_id,position,dependency_id) VALUES(700,0,99);",nullptr,nullptr,nullptr)==SQLITE_OK,"raw mutation");
    }
    check(store.get_item(700)->summary=="after" && store.get_item(700)->depends_on==std::vector<IntentionId>{99},"get reads projected fields and deps");
    AgendaFilter filter;filter.open_only=false;
    auto rows=store.list_items(filter);check(rows.size()==1&&rows[0].depends_on==std::vector<IntentionId>{99}&&rows[0].summary=="after","list reads deps table");
    store.clear();
}
static void transactional_failure(sqlite3* raw, SqliteAgendaStore& store, std::shared_mutex& mutex) {
    {
        std::unique_lock<std::shared_mutex> lock(mutex);
        check(sqlite3_exec(raw,"CREATE TRIGGER fail_dep BEFORE INSERT ON voluntas_item_deps WHEN NEW.dependency_id=12345 BEGIN SELECT RAISE(ABORT,'forced failure'); END;",nullptr,nullptr,nullptr)==SQLITE_OK,"install failure trigger");
    }
    AgendaBatchEntry first;first.ref="first";first.item.summary="must roll back";
    AgendaBatchEntry second;second.ref="second";second.item.depends_on={12345};
    std::vector<IntentionId> ids={777};
    check(!store.create_batch({first,second},&ids),"SQL failure aborts batch");
    check(ids==std::vector<IntentionId>{777}&&store.list_items().empty(),"failed batch leaves no rows and preserves ids output");
    check(store.create_item(AgendaItem{})==1,"failed batch does not consume id");
    auto row=*store.get_item(1);row.summary="must roll back update";row.depends_on={12345};
    check(!store.update_item(row),"SQL failure aborts update");
    check(store.get_item(1)->summary.empty()&&store.get_item(1)->depends_on.empty(),"failed update keeps old row and deps");
    {
        std::unique_lock<std::shared_mutex> lock(mutex);
        check(sqlite3_exec(raw,"DROP TRIGGER fail_dep",nullptr,nullptr,nullptr)==SQLITE_OK,"remove trigger");
    }
    store.clear();
}
static void full_fields(IAgendaStore& store) {
    store.clear();
    AgendaItem item;item.id=321;item.parent_id=17;item.kind=IntentionKind::Maintenance;
    item.status=IntentionStatus::Deferred;item.horizon=GoalHorizon::Persistent;
    item.session_id="session-z";item.topic_id="topic";item.summary="full fields";
    item.blocked_reason="reason";item.paused=true;item.sequence_order=42;
    item.depends_on={90,80,90};item.urgency=.75f;item.importance=.875f;
    item.social_expectation=.25f;item.defer_until_ms=789;
    item.batch_correlation_id="batch";item.external_emitted_id="emit";
    item.payload=R"({"nested":[1,true]})";item.created_at_ms=123;item.updated_at_ms=456;
    check(store.create_item(item)==321,"all fields create");
    auto got=store.get_item(321);
    check(got&&got->id==item.id&&got->parent_id==item.parent_id&&got->kind==item.kind&&
          got->status==item.status&&got->horizon==item.horizon&&got->session_id==item.session_id&&
          got->topic_id==item.topic_id&&got->summary==item.summary&&got->blocked_reason==item.blocked_reason&&
          got->paused==item.paused&&got->sequence_order==item.sequence_order&&got->depends_on==item.depends_on&&
          got->urgency==item.urgency&&got->importance==item.importance&&
          got->social_expectation==item.social_expectation&&got->defer_until_ms==item.defer_until_ms&&
          got->batch_correlation_id==item.batch_correlation_id&&got->external_emitted_id==item.external_emitted_id&&
          got->payload==item.payload&&got->created_at_ms==item.created_at_ms&&got->updated_at_ms==item.updated_at_ms,
          "all AgendaItem fields roundtrip");
    AgendaFilter filter;filter.open_only=false;filter.session_id="other";filter.include_persistent=true;
    check(store.list_items(filter).size()==1,"persistent session filter");
    filter.include_persistent=false;check(store.list_items(filter).empty(),"persistent opt-out filter");
    item.urgency=std::nanf("");
    check(!store.update_item(item),"nonfinite update rejected");
    store.clear();
}
static void stress(IAgendaStore& store) {
    store.clear();
    constexpr int workers=4, iterations=30;
    std::atomic<bool> okay{true};
    std::vector<std::thread> threads;
    for(int t=0;t<workers;++t)threads.emplace_back([&,t]{
        try {
            for(int n=0;n<iterations;++n){
                AgendaBatchEntry parent;parent.ref="p";parent.item.session_id=std::to_string(t);
                AgendaBatchEntry child;child.ref="c";child.parent_ref="p";child.depends_on_refs={"p"};child.item.payload="opaque";
                std::vector<IntentionId> ids;
                if(!store.create_batch({child,parent},&ids)||ids.size()!=2){okay=false;return;}
                auto got=store.get_item(ids[0]);
                if(!got||got->parent_id!=ids[1]||got->depends_on!=std::vector<IntentionId>{ids[1]}){okay=false;return;}
                got->summary="updated";
                if(!store.update_item(*got)||store.get_item(ids[0])->summary!="updated"){okay=false;return;}
                WorkRevision r;r.item_id=ids[0];r.note="revision";
                if(!store.add_revision(r)||store.list_revisions(ids[0]).size()!=1){okay=false;return;}
                if(store.list_items().size()<ids.size()){okay=false;return;}
            }
        }catch(const std::exception&){okay=false;}
    });
    for(auto& thread:threads)thread.join();
    check(okay.load(),"concurrent CRUD and batch operations");
    AgendaFilter all;all.open_only=false;
    check(store.list_items(all).size()==workers*iterations*2,"stress count without lost rows");
    check(store.list_revisions().size()==workers*iterations,"stress revisions without lost rows");
    store.clear();
}
int main() {
    try {
        InMemoryAgendaStore mem; contract(mem); full_fields(mem); stress(mem);
        SqliteAgendaStore db; std::string error; check(db.open(":memory:", &error), "sqlite memory open"); contract(db); full_fields(db); stress(db);
        const auto scratch=std::filesystem::temp_directory_path();
        const auto path=(std::filesystem::path(scratch)/"consilium-voluntas-vnext-parity.sqlite").string();
        std::filesystem::remove(path);
        { SqliteAgendaStore file; check(file.open(path,&error),"file open"); AgendaItem saved; saved.id=120; saved.parent_id=42; saved.depends_on={42}; saved.external_emitted_id="emit-120"; saved.payload=R"({"target":"tool"})"; check(file.create_item(saved)==120,"file write"); }
        { SqliteAgendaStore file; check(file.open(path,&error),"file reopen"); auto saved=file.get_item(120); check(saved&&saved->parent_id==42&&saved->depends_on==std::vector<IntentionId>{42}&&saved->external_emitted_id=="emit-120"&&saved->payload==R"({"target":"tool"})","file persistence"); full_fields(file); stress(file); }
        sqlite3* altered=nullptr; check(sqlite3_open(path.c_str(),&altered)==SQLITE_OK,"open version probe");
        check(sqlite3_exec(altered,"UPDATE voluntas_meta SET value='2' WHERE key='schema_version'",nullptr,nullptr,nullptr)==SQLITE_OK,"set unsupported schema");sqlite3_close(altered);
        { SqliteAgendaStore incompatible; check(!incompatible.open(path,&error),"reject unsupported schema version"); }
        std::filesystem::remove(path);
        sqlite3* raw=nullptr; check(sqlite3_open(":memory:", &raw)==SQLITE_OK, "raw open");
        std::shared_mutex mutex;
        check(sqlite3_exec(raw,"CREATE TABLE voluntas_item_deps(item_id INTEGER,position INTEGER,dependency_id INTEGER,PRIMARY KEY(item_id,position))",nullptr,nullptr,nullptr)==SQLITE_OK,"legacy fixture");
        { SqliteAgendaStore borrowed; check(borrowed.attach({raw,&mutex}, &error), "attach borrowed"); contract(borrowed); projection(raw,borrowed,mutex); transactional_failure(raw,borrowed,mutex); full_fields(borrowed); stress(borrowed); }
        {
            SqliteAgendaStore alternating;
            std::atomic<bool> ok{true};
            std::thread borrower([&]{
                for(int n=0;n<12;++n){
                    if(!alternating.attach({raw,&mutex}))ok=false;
                    alternating.list({});
                }
            });
            std::thread owner([&]{
                for(int n=0;n<12;++n){
                    if(!alternating.open(":memory:"))ok=false;
                    alternating.close();
                }
            });
            borrower.join();
            owner.join();
            check(ok.load(),"switch borrowed and owned handles");
        }
        check(sqlite3_exec(raw,"SELECT 1",nullptr,nullptr,nullptr)==SQLITE_OK,"borrowed survives destruction");
        sqlite3_close(raw);
        std::vector<AgendaBatchEntry> parsed;
        const std::string flat=R"({"schema_version":1,"items":[{"ref":"p","kind":"goal","status":"pending","horizon":"session","payload":{"x":1}},{"ref":"c","parent_ref":"p","depends_on_refs":["p"],"kind":"action","status":"pending","horizon":"session"}]})";
        check(parse_agenda_batch_json(flat,parsed,&error) && parsed.size()==2, "flat JSON parse");
        std::string encoded; AgendaItem export_item; export_item.id=99; export_item.payload=R"({"x":1})";
        check(serialize_agenda_json({export_item},encoded,&error), "serialize");
        check(parse_agenda_batch_json(encoded,parsed,&error) && parsed[0].item.id==99 && parsed[0].item.payload==export_item.payload,"export roundtrip");
        std::cout<<"[PASS] store parity and JSON\n";
    } catch(const std::exception& e) { std::cerr<<"[FAIL] "<<e.what()<<'\n'; return 1; }
}
