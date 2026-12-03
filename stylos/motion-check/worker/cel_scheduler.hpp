#include "../../background-tasks/render_pool.hpp"
#pragma once

#include "retas/score_motion_check.hpp"
#include <array>
#include <condition_variable>
#include <exception>
#include <map>
#include <mutex>
#include <optional>
#include <thread>

class CelSchedule {
public:
    using Digest = std::array<unsigned char,32>;

private:
    struct Cel {
        std::filesystem::path path;
        std::vector<std::size_t> users;
        std::size_t remaining_users{};
        std::optional<Digest> digest;
        std::shared_ptr<const retas::PreparedMotionCel> drawing;
        std::exception_ptr error;
    };
    struct Exposure {
        std::vector<std::size_t> inputs;
        std::size_t pending{};
    };
    const retas::ScoreMotionCheckSession& plan_;
    std::map<std::filesystem::path,std::size_t> index_;
    std::vector<Cel> cels_;
    std::vector<Exposure> exposures_;
    std::vector<std::size_t> ready_;
    std::size_t placements_{};

public:
    CelSchedule(const retas::ScoreMotionCheckSession& plan,std::span<const std::size_t> pending):plan_(plan){
        const auto frames=plan.unique_frames();
        exposures_.resize(pending.size());
        ready_.reserve(pending.size());
        for(std::size_t i=0;i<pending.size();++i){
            auto& exposure=exposures_[i];
            for(const auto& path:plan.cel_paths(frames[pending[i]])){
                ++placements_;
                auto [it,inserted]=index_.try_emplace(path,cels_.size());
                if(inserted)cels_.push_back(Cel{path});
                auto& cel=cels_[it->second];
                // A drawing can occupy multiple columns in the same exposure.
                // It is one scheduling dependency but is blended for every column.
                if(!cel.users.empty()&&cel.users.back()==i)continue;
                cel.users.push_back(i);
                ++cel.remaining_users;
                exposure.inputs.push_back(it->second);
            }
            exposure.pending=exposure.inputs.size();
            if(!exposure.pending)ready_.push_back(i);
        }
    }

    std::size_t cel_count()const{return cels_.size();}
    std::size_t placements()const{return placements_;}

    // render_frame walks columns in paint order. Append the digest at each lookup
    // so a held cel and a repeated cel produce the same cache key as a direct read.
    const retas::PreparedMotionCel& lookup(const std::filesystem::path& path,std::vector<Digest>& inputs,
                                            std::size_t max_inputs)const{
        const auto& cel=cels_.at(index_.at(path));
        if(cel.error)std::rethrow_exception(cel.error);
        if(cel.digest){
            if(inputs.size()>=max_inputs)throw std::length_error("Too many frame inputs");
            inputs.push_back(*cel.digest);
        }
        return *cel.drawing;
    }

    template<class Prepare,class Render>
    void run(RenderPool& pool,Prepare prepare,Render render){
        std::mutex mutex;
        const auto compose=[&](size_t n){
            render(n);
            std::lock_guard guard(mutex);
            for(auto id:exposures_[n].inputs){
                auto& cel=cels_[id];
                if(--cel.remaining_users==0)cel.drawing.reset();
            }
        };
        pool.parallel(ready_.size(),[&](size_t i){compose(ready_[i]);});
        pool.parallel(cels_.size(),[&](size_t i){
            auto& cel=cels_[i];
            try{cel.drawing=prepare(cel.path,cel.digest);}
            catch(...){cel.error=std::current_exception();}
            size_t ready=0;
            {
                std::lock_guard guard(mutex);
                for(auto n:cel.users)if(--exposures_[n].pending==0)cel.users[ready++]=n;
            }
            pool.parallel(ready,[&](size_t j){compose(cel.users[j]);});
        });
    }
};
