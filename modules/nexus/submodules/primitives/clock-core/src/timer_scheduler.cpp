#include "nexus/clock/timer_scheduler.hpp"

#include <algorithm>
#include <atomic>
#include <chrono>
#include <condition_variable>
#include <limits>
#include <mutex>
#include <thread>
#include <unordered_map>
#include <utility>
#include <vector>

namespace simulacrum::nexus {
namespace {
int64_t floor_div_local(int64_t a, int64_t b) noexcept {
    int64_t q = a / b, r = a % b;
    if (r != 0 && ((r < 0) != (b < 0))) --q;
    return q;
}
int64_t ms_until_next_daypart_boundary(const IClock& clock, int64_t wall_ms) {
    const LocalCalendar cal = clock.local_calendar(wall_ms);
    const int64_t sec = floor_div_local(wall_ms, 1000);
    const int64_t ms_sub = wall_ms - sec * 1000;
    const int64_t sod_ms = (static_cast<int64_t>(cal.hour) * 3600 + static_cast<int64_t>(cal.minute) * 60 + cal.second) * 1000 + ms_sub;
    static constexpr int64_t boundaries[] = {5LL*3600*1000,7LL*3600*1000,12LL*3600*1000,18LL*3600*1000,24LL*3600*1000};
    for (int64_t boundary : boundaries) if (boundary > sod_ms) return boundary - sod_ms;
    return 1000;
}
}
struct TimerScheduler::Impl {
    enum class Kind : uint8_t { OneMono, Periodic, OneWall, Idle, DayPart };
    struct Entry {
        TimerId id=0; Kind kind=Kind::OneMono; ClockCallback cb; std::string tag, session;
        int64_t interval=0,due=0,last_fired=0,last_activity=0;
        bool coalesce=true,repeat=false,has_due=true,is_idle=false;
        DayPart last_part=DayPart::Night; uint64_t created_gen=0;
    };
    struct Fire { int64_t due; TimerId id; ClockCallback cb; ClockEvent ev; };
    explicit Impl(IClock::Ptr c): clock(c?std::move(c):std::make_shared<SystemClock>()) {}
    std::optional<int64_t> next_due(const ClockStamp& now) const {
        bool found=false; int64_t best=std::numeric_limits<int64_t>::max();
        for (const auto& pair: entries) { const auto& e=pair.second; int64_t wait=0;
            switch(e.kind) {
            case Kind::OneMono: case Kind::Periodic: wait=std::max<int64_t>(0,e.due-now.monotonic_ms); break;
            case Kind::OneWall: wait=std::max<int64_t>(0,e.due-now.wall_ms); break;
            case Kind::Idle: if(!e.has_due) continue; wait=std::max<int64_t>(0,e.due-now.monotonic_ms); break;
            case Kind::DayPart: wait=clock->local_calendar(now.wall_ms).day_part!=e.last_part?0:ms_until_next_daypart_boundary(*clock,now.wall_ms); break;
            }
            if(!found||wait<best){best=wait;found=true;}
        }
        return found?std::optional<int64_t>(best):std::nullopt;
    }
    size_t poll_once(const ClockStamp& now,uint64_t gen) {
        std::vector<Fire> ready; std::vector<TimerId> erase;
        {
            std::lock_guard<std::mutex> lock(mutex);
            const DayPart current=clock->local_calendar(now.wall_ms).day_part;
            for(auto& pair:entries){auto& e=pair.second; const TimerId id=pair.first; if(e.created_gen>=gen)continue;
                if(e.kind==Kind::OneMono||e.kind==Kind::OneWall){const int64_t t=e.kind==Kind::OneMono?now.monotonic_ms:now.wall_ms;if(t<e.due)continue;
                    ClockEvent ev;ev.kind=ClockEventKind::TimerFired;ev.stamp=now;ev.seq=++seq;ev.delta_ms=now.monotonic_ms-e.last_fired;ev.timer_id=e.id;ev.tag=e.tag;ev.session_id=e.session;
                    ready.push_back({e.due,e.id,e.cb,std::move(ev)});erase.push_back(id);
                } else if(e.kind==Kind::Periodic){if(now.monotonic_ms<e.due)continue;const int64_t due=e.due;ClockEvent ev;ev.kind=ClockEventKind::Tick;ev.stamp=now;ev.seq=++seq;ev.delta_ms=now.monotonic_ms-e.last_fired;ev.timer_id=e.id;ev.tag=e.tag;ev.session_id=e.session;
                    e.last_fired=now.monotonic_ms;if(e.coalesce){const int64_t behind=now.monotonic_ms-e.due;e.due+=(behind/e.interval+1)*e.interval;}else e.due+=e.interval;
                    ready.push_back({due,e.id,e.cb,std::move(ev)});
                } else if(e.kind==Kind::Idle){if(!e.has_due||now.monotonic_ms<e.due)continue;const int64_t due=e.due;ClockEvent ev;ev.kind=ClockEventKind::IdleReached;ev.stamp=now;ev.seq=++seq;ev.delta_ms=now.monotonic_ms-e.last_fired;ev.timer_id=e.id;ev.tag=e.tag;ev.session_id=e.session;ev.idle_duration_ms=std::max<int64_t>(0,now.monotonic_ms-e.last_activity);
                    e.last_fired=now.monotonic_ms;e.is_idle=true;if(e.repeat)e.due=now.monotonic_ms+e.interval;else e.has_due=false;ready.push_back({due,e.id,e.cb,std::move(ev)});
                } else if(e.kind==Kind::DayPart&&current!=e.last_part){ClockEvent ev;ev.kind=ClockEventKind::DayPartChanged;ev.stamp=now;ev.seq=++seq;ev.delta_ms=now.monotonic_ms-e.last_fired;ev.timer_id=e.id;ev.tag=e.tag;ev.prev_day_part=e.last_part;ev.current_day_part=current;e.last_part=current;e.last_fired=now.monotonic_ms;ready.push_back({now.monotonic_ms,e.id,e.cb,std::move(ev)});}
            }
            for(TimerId id:erase)entries.erase(id);
        }
        std::sort(ready.begin(),ready.end(),[](const Fire&a,const Fire&b){return a.due!=b.due?a.due<b.due:a.id<b.id;});
        for(const auto& f:ready)if(f.cb)f.cb(f.ev);
        return ready.size();
    }
    IClock::Ptr clock; mutable std::mutex mutex; std::condition_variable cv;
    std::unordered_map<TimerId,Entry> entries; std::unordered_map<std::string,int64_t> activity;
    TimerId next_id=1; uint64_t seq=0, generation=0; std::atomic<bool> running{false}; bool stop_requested=false; std::thread thread;
};
TimerScheduler::TimerScheduler(IClock::Ptr c):impl_(std::make_unique<Impl>(std::move(c))){}
TimerScheduler::~TimerScheduler(){stop();}
IClock::Ptr TimerScheduler::clock()const noexcept{return impl_->clock;}
TimerId TimerScheduler::schedule_after(int64_t delay,ClockCallback cb,TimerOptions o){if(!cb||delay<0)return 0;auto now=impl_->clock->now();std::lock_guard<std::mutex>l(impl_->mutex);auto id=impl_->next_id++;Impl::Entry e;e.id=id;e.kind=Impl::Kind::OneMono;e.cb=std::move(cb);e.tag=std::move(o.tag);e.session=std::move(o.session_id);e.due=now.monotonic_ms+delay;e.last_fired=now.monotonic_ms;e.created_gen=impl_->generation;impl_->entries.emplace(id,std::move(e));impl_->cv.notify_all();return id;}
TimerId TimerScheduler::schedule_every(int64_t n,ClockCallback cb,TimerOptions o){if(!cb||n<=0)return 0;auto now=impl_->clock->now();std::lock_guard<std::mutex>l(impl_->mutex);auto id=impl_->next_id++;Impl::Entry e;e.id=id;e.kind=Impl::Kind::Periodic;e.cb=std::move(cb);e.tag=std::move(o.tag);e.session=std::move(o.session_id);e.interval=n;e.due=now.monotonic_ms+n;e.last_fired=now.monotonic_ms;e.coalesce=o.coalesce_missed;e.created_gen=impl_->generation;impl_->entries.emplace(id,std::move(e));impl_->cv.notify_all();return id;}
TimerId TimerScheduler::schedule_at_wall(int64_t t,ClockCallback cb,TimerOptions o){if(!cb)return 0;auto now=impl_->clock->now();std::lock_guard<std::mutex>l(impl_->mutex);auto id=impl_->next_id++;Impl::Entry e;e.id=id;e.kind=Impl::Kind::OneWall;e.cb=std::move(cb);e.tag=std::move(o.tag);e.session=std::move(o.session_id);e.due=t;e.last_fired=now.monotonic_ms;e.created_gen=impl_->generation;impl_->entries.emplace(id,std::move(e));impl_->cv.notify_all();return id;}
TimerId TimerScheduler::watch_idle(const IdleWatchConfig& c,ClockCallback cb){if(!cb||c.threshold_ms<=0)return 0;auto now=impl_->clock->now();std::lock_guard<std::mutex>l(impl_->mutex);int64_t base=now.monotonic_ms;auto it=impl_->activity.find(c.session_id);if(it!=impl_->activity.end())base=std::min(base,it->second);auto id=impl_->next_id++;Impl::Entry e;e.id=id;e.kind=Impl::Kind::Idle;e.cb=std::move(cb);e.tag=c.tag;e.session=c.session_id;e.interval=c.threshold_ms;e.last_activity=base;e.due=base+c.threshold_ms;e.last_fired=base;e.repeat=c.repeat;e.created_gen=impl_->generation;impl_->entries.emplace(id,std::move(e));impl_->cv.notify_all();return id;}
void TimerScheduler::notify_activity(const std::string& session){auto now=impl_->clock->now();std::vector<std::pair<ClockCallback,ClockEvent>> calls;{std::lock_guard<std::mutex>l(impl_->mutex);impl_->activity[session]=now.monotonic_ms;if(!session.empty())impl_->activity[""]=now.monotonic_ms;for(auto&p:impl_->entries){auto&e=p.second;if(e.kind!=Impl::Kind::Idle||(!e.session.empty()&&e.session!=session))continue;auto prev=e.last_activity;e.last_activity=now.monotonic_ms;e.due=now.monotonic_ms+e.interval;e.has_due=true;if(e.is_idle){e.is_idle=false;ClockEvent ev;ev.kind=ClockEventKind::ActivityResumed;ev.stamp=now;ev.seq=++impl_->seq;ev.delta_ms=now.monotonic_ms-e.last_fired;ev.timer_id=e.id;ev.tag=e.tag;ev.session_id=e.session.empty()?session:e.session;ev.idle_duration_ms=std::max<int64_t>(0,now.monotonic_ms-prev);e.last_fired=now.monotonic_ms;calls.emplace_back(e.cb,std::move(ev));}}}impl_->cv.notify_all();for(auto&x:calls)if(x.first)x.first(x.second);}
TimerId TimerScheduler::watch_daypart_change(ClockCallback cb,std::string tag){if(!cb)return 0;auto now=impl_->clock->now();auto dp=impl_->clock->local_calendar(now.wall_ms).day_part;std::lock_guard<std::mutex>l(impl_->mutex);auto id=impl_->next_id++;Impl::Entry e;e.id=id;e.kind=Impl::Kind::DayPart;e.cb=std::move(cb);e.tag=std::move(tag);e.last_part=dp;e.last_fired=now.monotonic_ms;e.created_gen=impl_->generation;impl_->entries.emplace(id,std::move(e));impl_->cv.notify_all();return id;}
bool TimerScheduler::cancel(TimerId id){std::lock_guard<std::mutex>l(impl_->mutex);bool r=impl_->entries.erase(id)>0;if(r)impl_->cv.notify_all();return r;}
void TimerScheduler::clear_all(){{std::lock_guard<std::mutex>l(impl_->mutex);impl_->entries.clear();}impl_->cv.notify_all();}
size_t TimerScheduler::active_timer_count()const{std::lock_guard<std::mutex>l(impl_->mutex);return impl_->entries.size();}
size_t TimerScheduler::poll_due(){auto now=impl_->clock->now();uint64_t gen;{std::lock_guard<std::mutex>l(impl_->mutex);gen=++impl_->generation;}size_t total=0;for(size_t i=0;i<10000;++i){auto n=impl_->poll_once(now,gen);total+=n;if(!n)break;}return total;}
std::optional<int64_t> TimerScheduler::ms_until_next_due()const{auto now=impl_->clock->now();std::lock_guard<std::mutex>l(impl_->mutex);return impl_->next_due(now);}
bool TimerScheduler::start(){std::lock_guard<std::mutex>l(impl_->mutex);if(impl_->running)return false;if(impl_->thread.joinable())impl_->thread.join();impl_->stop_requested=false;impl_->running=true;impl_->thread=std::thread([this]{for(;;){std::optional<int64_t>w;{std::unique_lock<std::mutex>lk(impl_->mutex);if(impl_->stop_requested)break;w=impl_->next_due(impl_->clock->now());if(!w){impl_->cv.wait(lk,[this]{return impl_->stop_requested||!impl_->entries.empty();});continue;}if(*w>0)impl_->cv.wait_for(lk,std::chrono::milliseconds(*w),[this]{return impl_->stop_requested;});if(impl_->stop_requested)break;}(void)poll_due();}impl_->running=false;});return true;}
void TimerScheduler::stop(){std::thread join;{std::lock_guard<std::mutex>l(impl_->mutex);impl_->stop_requested=true;if(impl_->thread.joinable()&&impl_->thread.get_id()!=std::this_thread::get_id())join=std::move(impl_->thread);}impl_->cv.notify_all();if(join.joinable())join.join();impl_->running=false;}
bool TimerScheduler::is_running()const noexcept{return impl_->running.load();}
} // namespace simulacrum::nexus
