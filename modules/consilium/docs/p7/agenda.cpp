#include "consilium/voluntas/agenda_json.hpp"
#include "consilium/voluntas/voluntas_engine.hpp"
#include <iostream>
#include <filesystem>
#include <chrono>
#include <stdexcept>

using namespace simulacrum::consilium::voluntas;

void check(bool ok,const char* reason){
    if(!ok)throw std::runtime_error(reason);
}
void probe(const char* name, std::shared_ptr<IAgendaStore> store) {
    VoluntasEngine engine(store);
    AgendaItem prerequisite;
    prerequisite.session_id = "A";
    prerequisite.payload = std::string("A\0B", 3);
    const auto root = engine.add(prerequisite);
    AgendaItem parent;
    parent.session_id = "A";
    parent.status = IntentionStatus::WaitingChildren;
    const auto parent_id = engine.add(parent);
    AgendaItem child;
    child.session_id = "A";
    child.parent_id = parent_id;
    child.depends_on = {root};
    const auto child_id = engine.add(child);
    check(engine.get(root).value().payload==prerequisite.payload,"truncated payload");
    bool listed=false;
    for(const auto& row:engine.list({}))if(row.id==root)listed=row.payload==prerequisite.payload;
    check(listed,"list payload");
    check(engine.set_status(root,IntentionStatus::Cancelled),"cancel");
    check(engine.get(child_id).value().status==IntentionStatus::Cancelled,"cascade");
    auto rolled=engine.get(parent_id).value();
    check(rolled.status==IntentionStatus::Blocked&&rolled.blocked_reason=="children_cancelled","rollup");
    // A completed sibling changes the rollup of the other affected parent.
    const auto next=engine.add(prerequisite);
    const auto mixed=engine.add(parent);
    child.parent_id=mixed;
    child.depends_on.clear();
    check(engine.set_status(engine.add(child),IntentionStatus::Completed),"complete sibling");
    child.depends_on={next};
    const auto last=engine.add(child);
    check(engine.set_status(mixed,IntentionStatus::WaitingChildren),"wait again");
    check(engine.set_status(next,IntentionStatus::Cancelled)&&
          engine.get(last).value().status==IntentionStatus::Cancelled&&
          engine.get(mixed).value().status==IntentionStatus::Pending,"mixed rollup");
    AgendaItem other;
    other.session_id="B";
    auto id=engine.add(other);
    auto item=engine.get(id).value();
    item.depends_on={id};
    check(!engine.update(item),"self dependency");
    other.depends_on={id};
    const auto dependent=engine.add(other);
    item.depends_on={dependent};
    check(!engine.update(item),"indirect cycle");
    AgendaBatchEntry first,second;
    first.ref="first";
    second.ref="second";
    first.parent_ref=second.ref;
    second.depends_on_refs={first.ref};
    const auto before=engine.list({}).size();
    check(engine.add_batch({first,second}).empty()&&engine.list({}).size()==before,"cyclic batch");
    std::cout<<"[PASS] "<<name<<std::endl;
}

int main() {
    std::vector<AgendaBatchEntry> rows;
    const auto input = R"({"schema_version":4294967297,"items":[]})";
    check(!parse_agenda_batch_json(input, rows, nullptr),"version overflow");
    probe("memory", std::make_shared<InMemoryAgendaStore>());
    auto sqlite = std::make_shared<SqliteAgendaStore>();
    if (!sqlite->open(":memory:")) return 2;
    probe("sqlite", sqlite);
    auto path=std::filesystem::temp_directory_path()/("agenda-p7-"+std::to_string(
        std::chrono::steady_clock::now().time_since_epoch().count())+".sqlite");
    check(sqlite->open(path.string()),"file open");
    AgendaItem row;
    row.payload=std::string("A\0B",3);
    const auto id=sqlite->create(row);
    sqlite->close();
    check(sqlite->open(path.string())&&sqlite->get(id).value().payload==row.payload,"file roundtrip");
    sqlite->close();
    std::filesystem::remove(path);
}
