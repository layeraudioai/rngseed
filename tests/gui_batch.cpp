#include "../gui_batch.hpp"
#include <algorithm>
#include <cassert>
#include <cwctype>
#include <iostream>
#include <vector>
using namespace batch_gui;

int main(){
    std::vector<std::wstring> names={L"TRACK.MP3.rngseed",L"track.mp3 (2).rngseed"};
    auto folded=[](std::wstring s){
        std::transform(s.begin(),s.end(),s.begin(),[](wchar_t c){return std::towlower(c);});
        return s;
    };
    auto occupied=[&](const std::wstring& s){
        return std::any_of(names.begin(),names.end(),[&](const auto& n){return folded(n)==folded(s);});
    };
    assert(choose_seed_name(L"track.mp3",occupied)==L"track.mp3 (3).rngseed");
    assert(choose_seed_name(L"échantillon.wav",occupied)==L"échantillon.wav.rngseed");
    auto name=choose_seed_name(L"track.mp3",occupied);
    names.push_back(name);
    assert(choose_seed_name(L"track.mp3",occupied)==L"track.mp3 (4).rngseed");
    bool rejected=false;
    try{choose_seed_name(L"",occupied);}catch(const std::invalid_argument&){rejected=true;}
    assert(rejected);

    Queue q;
    assert(q.take()==nullptr);
    std::vector<Job> jobs={{L"encode 1",L"first",L""},{L"encode 2",L"second",L""},{L"encode 3",L"third",L""},{L"encode 4",L"fourth",L""}};
    q.start(jobs);
    assert(q.active&&q.remaining()==4);
    assert(q.take()->label==L"first");
    assert(q.take()==nullptr); // Never start two at once.
    q.complete(true);
    assert(q.take()->label==L"second");
    q.complete(false); // ordinary child failure; queue continues.
    assert(q.take()->label==L"third");
    q.complete(false,true); // cancel current file
    q.end();
    assert(!q.active&&q.succeeded==1&&q.failed==1&&q.interrupted==1&&q.remaining()==1);
    assert(q.take()==nullptr); // no further jobs after cancel.
    q.start({{L"restore 1",L"one",L"C:\\restore folder"},{L"restore 2",L"two",L"C:\\restore folder"}});
    assert(q.take()->workingDirectory==L"C:\\restore folder");
    q.complete(true);
    assert(q.take()->label==L"two");
    q.complete(true);
    assert(q.take()==nullptr&&q.remaining()==0);
    q.end();
    assert(q.succeeded==2&&q.failed==0&&q.interrupted==0);
    std::cout<<"PASS unique seed names, case-insensitive collision handling, sequential jobs, failure continuation, cancellation, restart and restore working directory\n";
}
