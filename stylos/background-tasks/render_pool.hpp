#pragma once
#include <algorithm>
#include <condition_variable>
#include <exception>
#include <functional>
#include <mutex>
#include <thread>
#include <vector>

// The dispatching thread participates. Nested groups (ready exposures or tile
// rows) use the same helpers; the caller can always finish its own group.
class RenderPool {
    struct Range {
        size_t count, next{}, active{};
        std::function<void(size_t)> task;
        std::exception_ptr error;
        Range* previous{};
    };
    std::mutex lock_;
    std::condition_variable changed_;
    Range* head_{};
    size_t limit_;
    bool stop_{};
    std::vector<std::jthread> helpers_;

    Range* available(size_t id) const {
        if(id>=limit_)return nullptr;
        for(auto* r=head_;r;r=r->previous)if(r->next<r->count)return r;
        return nullptr;
    }
    void step(Range& r,std::unique_lock<std::mutex>& guard){
        const auto i=r.next++;++r.active;
        guard.unlock();
        std::exception_ptr error;
        try{r.task(i);}catch(...){error=std::current_exception();}
        guard.lock();
        if(error){if(!r.error)r.error=error;r.next=r.count;}
        --r.active;changed_.notify_all();
    }
public:
    explicit RenderPool(size_t count):limit_(std::max<size_t>(1,count)){
        try{for(size_t id=1;id<count;++id)helpers_.emplace_back([this,id]{
            std::unique_lock guard(lock_);
            for(;;){
                changed_.wait(guard,[&]{return stop_||available(id);});
                if(stop_)return;
                step(*available(id),guard);
            }
        });}catch(...){shutdown();throw;}
    }
    void shutdown(){
        {std::lock_guard guard(lock_);stop_=true;}
        changed_.notify_all();helpers_.clear();
    }
    ~RenderPool(){shutdown();}
    void set_limit(size_t n){std::lock_guard guard(lock_);limit_=n;changed_.notify_all();}
    void parallel(size_t count,const std::function<void(size_t)>& task){
        if(count<=1){if(count)task(0);return;}
        Range range{count,0,0,task};
        std::unique_lock guard(lock_);range.previous=head_;head_=&range;
        changed_.notify_all();
        while(range.next<range.count)step(range,guard);
        changed_.wait(guard,[&]{return range.active==0;});
        auto** link=&head_;while(*link!=&range)link=&(*link)->previous;
        *link=range.previous;
        if(range.error)std::rethrow_exception(range.error);
    }
};
