#pragma once
#include <cstddef>
#include <stdexcept>
#include <string>
#include <vector>
#include <utility>

namespace batch_gui {
struct Job {
    std::wstring command, label, workingDirectory;
};

// The caller provides Windows-aware filename collision tests. Only the seed
// filename is changed; the original filename is still stored by rngenc.
template<class Unavailable>
std::wstring choose_seed_name(const std::wstring& filename, Unavailable unavailable) {
    if(filename.empty()) throw std::invalid_argument("Empty input filename");
    auto candidate=filename+L".rngseed";
    if(!unavailable(candidate)) return candidate;
    for(std::size_t i=2;i<=1000000;++i){
        candidate=filename+L" ("+std::to_wstring(i)+L").rngseed";
        if(!unavailable(candidate)) return candidate;
    }
    throw std::runtime_error("Cannot allocate unique seed filename");
}

struct Queue {
    std::vector<Job> jobs;
    std::size_t next=0, succeeded=0, failed=0, interrupted=0;
    bool active=false, inFlight=false;

    void start(std::vector<Job> list) {
        if(active||inFlight||list.empty()) throw std::logic_error("Invalid batch start");
        jobs=std::move(list);
        next=succeeded=failed=interrupted=0;
        active=true;
    }
    const Job* take() {
        if(!active||inFlight||next==jobs.size()) return nullptr;
        inFlight=true;
        return &jobs[next++];
    }
    void complete(bool success, bool cancelled=false) {
        if(!inFlight) throw std::logic_error("No running batch job");
        inFlight=false;
        if(cancelled) ++interrupted;
        else if(success) ++succeeded;
        else ++failed;
    }
    std::size_t remaining() const {return jobs.size()-next;}
    void end() {
        if(inFlight) throw std::logic_error("Running batch job");
        active=false;
    }
};
} // namespace batch_gui
