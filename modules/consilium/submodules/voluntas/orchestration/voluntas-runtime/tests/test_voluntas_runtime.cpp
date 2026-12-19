#include "consilium/voluntas/voluntas_engine.hpp"
#include <cmath>
#include <iostream>
#include <stdexcept>
using namespace simulacrum::consilium::voluntas;
static void check(bool v,const char*m){if(!v)throw std::runtime_error(m);}
static void cancellation(){VoluntasEngine e(std::make_shared<InMemoryAgendaStore>());AgendaItem a;auto x=e.add(a);AgendaItem b;b.depends_on={x};auto y=e.add(b);AgendaItem c;c.depends_on={y};auto z=e.add(c);check(e.set_status(x,IntentionStatus::Cancelled),"cancel root");check(e.get(y)->status==IntentionStatus::Cancelled&&e.get(z)->status==IntentionStatus::Cancelled,"cancel dependency descendants");}
static void overlays(){VoluntasEngine e(std::make_shared<InMemoryAgendaStore>());UrgencyProfile p;p.weights.urgency_weight=2;p.weights.importance_weight=.25f;e.set_base_urgency_profile(p);UrgencyOverlay a;a.topic_bias_delta["t"]=.2f;UrgencyOverlay b;b.topic_bias_delta["t"]=.3f;e.set_urgency_overlay("a",a);e.set_urgency_overlay("b",b);auto q=e.effective_urgency_profile();check(std::abs(q.weights.urgency_weight-2)<1e-6&&std::abs(q.topic_bias["t"]-.5f)<1e-6,"base plus additive overlays");}
static void deferred(){VoluntasEngine e(std::make_shared<InMemoryAgendaStore>());AgendaItem a;a.status=IntentionStatus::Deferred;a.defer_until_ms=50;auto id=e.add(a);auto r=e.select_next(10);check(!r.has_selection&&r.earliest_wake_ms==50,"deferred doesn't spin wake calculations");AgendaItem b;b.paused=true;b.defer_until_ms=5;b.status=IntentionStatus::Deferred;e.add(b);check(!e.select_next(10).has_selection,"paused deferred excluded");(void)id;}
static void scheduling(){VoluntasEngine e(std::make_shared<InMemoryAgendaStore>());AgendaItem dep;dep.status=IntentionStatus::Pending;dep.urgency=.1f;auto d=e.add(dep);AgendaItem waiter;waiter.depends_on={d};waiter.urgency=1;auto w=e.add(waiter);check(e.select_next(100).item.id==d,"strict dependency");check(e.set_status(d,IntentionStatus::Completed),"complete dependency");check(e.select_next(100).item.id==w,"completed prerequisite ready");AgendaItem later;later.status=IntentionStatus::Deferred;later.defer_until_ms=200;later.urgency=2;auto id=e.add(later);check(e.select_next(100).earliest_wake_ms==200,"eligible wake");check(e.select_next(200).item.id==id&&e.select_next(200).forced_by_timeout,"deferred forced selection");}
static void isolation(){VoluntasEngine e(std::make_shared<InMemoryAgendaStore>());AgendaItem a;a.session_id="a";auto id=e.add(a);AgendaItem b;b.session_id="b";auto bid=e.add(b);DirectiveRequest q;q.target_id=id;q.session_id="b";q.directive=WorkDirective::Cancel;check(!e.apply_directive(q).accepted,"target cross-session rejected");check(e.snapshot(0,"b").open_items_count==1,"snapshot session isolation");check(e.set_status(bid,IntentionStatus::Completed),"close b");check(e.snapshot(0,"b").closed_items_count==1&&e.snapshot(0,"a").closed_items_count==0,"closed snapshot isolated");}
static void rollup(){VoluntasEngine e(std::make_shared<InMemoryAgendaStore>());AgendaItem p;p.status=IntentionStatus::WaitingChildren;auto pid=e.add(p);AgendaItem child;child.parent_id=pid;auto cid=e.add(child);check(e.set_status(cid,IntentionStatus::Completed),"complete child");check(e.get(pid)->status==IntentionStatus::Pending,"parent rollup");}
static void parent_cascade(){VoluntasEngine e(std::make_shared<InMemoryAgendaStore>());AgendaItem p;auto root=e.add(p);AgendaItem c;c.parent_id=root;auto child=e.add(c);AgendaItem dependent;dependent.depends_on={child};auto d=e.add(dependent);check(e.set_status(root,IntentionStatus::Cancelled),"cancel parent");check(e.get(child)->status==IntentionStatus::Cancelled&&e.get(d)->status==IntentionStatus::Cancelled,"transitive child and dependent cancellation");}
static void noise_and_aging(){VoluntasEngine e(std::make_shared<InMemoryAgendaStore>());UrgencyProfile p;p.weights.aging_rate_per_hour=1;p.weights.aging_cap=.5f;p.noise.amplitude=.02f;p.noise.window_ms=100;e.set_base_urgency_profile(p);AgendaItem old;old.created_at_ms=1;old.urgency=.3f;auto o=e.add(old);AgendaItem fresh;fresh.created_at_ms=3600001;fresh.urgency=.4f;e.add(fresh);check(e.select_next(3600001).item.id==o,"aging capped but effective");check(e.select_next(3600010).item.id==e.select_next(3600020).item.id,"noise window stable");}
static void overlay_order(){VoluntasEngine a(std::make_shared<InMemoryAgendaStore>()),b(std::make_shared<InMemoryAgendaStore>());UrgencyOverlay x,y;x.noise_window_ms_delta=500;y.noise_window_ms_delta=200;a.set_urgency_overlay("a",x);a.set_urgency_overlay("z",y);b.set_urgency_overlay("a",y);b.set_urgency_overlay("z",x);check(a.effective_urgency_profile().noise.window_ms==60700&&b.effective_urgency_profile().noise.window_ms==60700,"overlay merge order independent");}
static void snapshot_priority(){VoluntasEngine e(std::make_shared<InMemoryAgendaStore>());AgendaItem low;low.urgency=.9f;low.importance=0; e.add(low);AgendaItem high;high.urgency=.1f;high.importance=1;auto id=e.add(high);UrgencyProfile p;p.weights.importance_weight=2;e.set_base_urgency_profile(p);check(e.snapshot(100).active_item_id==id,"snapshot selects highest effective urgency");}
static void scheduler_contract(){
    VoluntasEngine e(std::make_shared<InMemoryAgendaStore>());
    UrgencyProfile p;p.weights.social_weight=10;e.set_base_urgency_profile(p);
    AgendaItem goal;goal.urgency=1;auto gid=e.add(goal);
    AgendaItem other;other.urgency=0;other.social_expectation=1;e.add(other);
    check(e.select_next(100).item.id==gid,"social weight only applies to replies");
    AgendaItem reply=other;reply.kind=IntentionKind::Reply;auto rid=e.add(reply);
    check(e.select_next(100).item.id==rid,"reply social weight applies");
    AgendaItem parent;parent.paused=true;auto pid=e.add(parent);
    AgendaItem child;child.parent_id=pid;child.status=IntentionStatus::Deferred;
    child.defer_until_ms=50;child.urgency=100;auto cid=e.add(child);
    check(e.select_next(100).item.id==rid && e.snapshot(100).active_item_id==rid,"paused ancestor suppresses child");
    parent=*e.get(pid);parent.paused=false;e.update(parent);
    check(e.select_next(100).item.id==cid && e.select_next(100).forced_by_timeout,"eligible timeout wins");
    check(e.snapshot(100).active_item_id==cid,"snapshot respects forced timeout");
    child=*e.get(cid);child.defer_until_ms=500;e.update(child);
    parent=*e.get(pid);parent.paused=true;e.update(parent);
    check(e.select_next(100).earliest_wake_ms==0 && e.snapshot(100).next_wake_ms==0,"suppressed wake excluded");
    AgendaItem waiting;waiting.status=IntentionStatus::WaitingChildren;auto wid=e.add(waiting);
    AgendaItem cancelled;cancelled.parent_id=wid;auto id=e.add(cancelled);
    e.set_status(id,IntentionStatus::Cancelled);
    check(e.get(wid)->status==IntentionStatus::Blocked && e.get(wid)->blocked_reason=="children_cancelled","cancelled children block parent");
}
static void scoped_cancel(){
    auto store=std::make_shared<InMemoryAgendaStore>();
    VoluntasEngine e(store);
    AgendaItem a;a.session_id="A";auto root=e.add(a);
    AgendaItem b;b.session_id="B";b.depends_on={root};
    check(!e.add(b),"foreign dependency rejected");
    auto legacy=store->create_item(b);
    b.depends_on.clear();b.parent_id=root;
    check(!e.add(b),"foreign parent rejected");
    AgendaBatchEntry x,y;x.ref="x";x.item=a;y.ref="y";y.item.session_id="B";y.parent_ref="x";
    check(e.add_batch({x,y}).empty(),"foreign batch parent rejected");
    a.parent_id=root;auto child=e.add(a);
    DirectiveRequest q;q.target_id=root;q.session_id="A";q.directive=WorkDirective::Cancel;
    check(e.apply_directive(q).accepted&&e.get(child)->status==IntentionStatus::Cancelled,"local cascade");
    check(e.get(legacy)->status==IntentionStatus::Pending,"legacy foreign dependency isolated");
    a.parent_id=0;a.horizon=GoalHorizon::Persistent;q.target_id=e.add(a);
    b.parent_id=q.target_id;auto other=e.add(b);
    check(other&&e.apply_directive(q).accepted&&e.get(other)->status==IntentionStatus::Pending,"persistent cascade scoped");
}
static void update_contract(){
    VoluntasEngine e(std::make_shared<InMemoryAgendaStore>());
    AgendaItem root;
    root.id=e.add(root);
    AgendaItem child;
    child.parent_id=root.id;
    auto id=e.add(child);
    root.status=IntentionStatus::Cancelled;
    root.summary="cancelled by update";
    check(e.update(root)&&e.get(id)->status==IntentionStatus::Cancelled,"update cascades cancellation");
    check(e.get(root.id)->summary==root.summary,"update preserves other changes");
    root.id=0;
    root.status=IntentionStatus::WaitingChildren;
    root.id=e.add(root);
    child.parent_id=root.id;
    child.id=e.add(child);
    child.status=IntentionStatus::Completed;
    check(e.update(child)&&e.get(root.id)->status==IntentionStatus::Pending,"update rolls up parent");
    check(e.snapshot(100).active_item_id==e.select_next(100).item.id,"schedule parity");
}
int main(){update_contract();scoped_cancel();scheduler_contract();cancellation();overlays();deferred();scheduling();isolation();rollup();parent_cascade();noise_and_aging();overlay_order();snapshot_priority();std::cout<<"runtime tests passed\n";}
