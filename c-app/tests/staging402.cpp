// This test uses the actual production staging code, without codec libraries.
// g++ -std=c++17 -O2 -Wall -Wextra -Werror tests/staging402.cpp -pthread -o staging402
#include "../staging.hpp"
#include <cassert>
#include <fstream>
#include <future>
#include <set>
#include <vector>
#include <iterator>
using namespace rngstage;

static void put(const fs::path& p, const std::string& value) {
    std::ofstream f(p, std::ios::binary);
    f << value;
    f.close();
    assert(f);
}
static std::string get(const fs::path& p) {
    std::ifstream f(p, std::ios::binary);
    return std::string(std::istreambuf_iterator<char>(f), {});
}
int main() {
    Stage root(fs::temp_directory_path());
    auto base = root.dir;
    auto stale = base / ".rngseed-tmp-old-run";
    fs::create_directory(stale);
    put(stale / "data", "old run");
    auto original = base / "original file.bin";
    put(original, "original");
    auto dest = base / "seed.rngseed";
    for (int n = 0; n < 50; ++n) {
        Stage winner(base);
        put(winner.path, "initial");
        auto initial = winner.dir;
        {
            Stage candidate(winner.parent());
            put(candidate.path, "winner");
            const auto selected = candidate.path;
            winner.select(candidate);
            assert(winner.path == selected && get(winner.path) == "winner");
            assert(get(candidate.path) == "initial"); // no replacement
        }
        assert(!fs::exists(initial));
        winner.publish(dest);
        assert(get(dest) == "winner");
        fs::remove(dest);
        assert(get(original) == "original" && get(stale / "data") == "old run");
    }
    // A final output collision must be harmless, including the original.
    {
        Stage a(base);
        put(a.path, "new");
        bool blocked = false;
        try { a.publish(original); } catch (const std::exception&) { blocked = true; }
        assert(blocked && get(original) == "original" && get(a.path) == "new");
    }
    // Race two publishers; exactly one succeeds, and the output is intact.
    auto publish = [&](std::string value) {
        Stage a(base); put(a.path, value);
        try { a.publish(dest); return true; }
        catch (const std::exception&) { return false; }
    };
    auto a = std::async(std::launch::async, publish, "first");
    auto b = std::async(std::launch::async, publish, "second");
    const bool first = a.get(), second = b.get();
    assert(first != second);
    assert(get(dest) == (first ? "first" : "second"));
    fs::remove(dest);
    // Stress 20 simultaneous private stage allocations.
    std::vector<std::future<fs::path>> jobs;
    for (int n = 0; n < 20; ++n) jobs.push_back(std::async(std::launch::async, [&]{
        Stage a(base); put(a.path, "private"); return a.dir;
    }));
    std::set<fs::path> paths;
    for (auto& job : jobs) assert(paths.insert(job.get()).second);
    for (auto& entry : fs::directory_iterator(base))
        assert(entry.path() == stale || entry.path() == original);
    std::cout << "PASS: 50 repeated selections/publications, stale directory isolation, "
                 "original protection, concurrent no-clobber publication, 20 unique concurrent stages, cleanup\n";
}
