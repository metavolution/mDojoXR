#include "app/QuestAutomationIdentity.h"

#include <cstdio>
#include <fstream>
#include <iterator>

namespace {
namespace fs = std::filesystem;
using namespace mdojo;
std::size_t checks = 0;
void require(bool good, const char* why) {
    ++checks;
    if (!good) throw std::runtime_error(why);
}
template <typename Action> void rejects(Action&& action) {
    bool rejected = false;
    try { action(); } catch (const std::runtime_error&) { rejected = true; }
    require(rejected, "invalid/reused diagnostic identity must reject");
}
struct Fixture {
    fs::path root;
    explicit Fixture(const fs::path& output) : root(output / "identity-fixture") {
        fs::create_directories(output);
        require(fs::create_directory(root), "fixture must reserve its own directory");
    }
    ~Fixture() { std::error_code ec; fs::remove_all(root, ec); }
};
} // namespace

int main(int argc, char** argv) {
    try {
        require(argc == 2, "provide a repository-local fixture output directory");
        Fixture f(fs::absolute(argv[1]));
        const std::string token = "0123456789abcdef0123456789abcdef";
        QuestAutomationRunToken copied{};
        require(tryCopyQuestAutomationRunToken(token, copied) && copied[32] == '\0' &&
                std::string_view(copied.data()) == token, "bounded copy must own exact ASCII token");
        const auto accepted = copied;
        const auto sessions = f.root / "sessions";
        fs::create_directory(sessions);
        for (const auto& invalid : {std::string{}, std::string(31, 'a'), std::string(33, 'a'),
                                   std::string(32, 'A'), std::string(32, 'g'),
                                   std::string("../") + std::string(29, 'a'),
                                   std::string(31, 'a') + '\0', std::string(31, 'a') + '\n'}) {
            require(!isQuestAutomationRunToken(invalid), "invalid token passed admission");
            require(!tryCopyQuestAutomationRunToken(invalid, copied) && copied == accepted,
                    "rejected copy cannot replace an accepted token");
            rejects([&] { (void)claimQuestAutomationOutputDirectory(sessions, invalid); });
            require(!fs::exists(sessions / "automation"), "invalid token performed filesystem IO");
        }
        require(questAutomationRelativeDirectory(token) == "automation/" + token,
                "relative output receipt must agree with namespace");
        const auto first = claimQuestAutomationOutputDirectory(sessions, token);
        require(first == sessions / "automation" / token && fs::is_empty(first),
                "new invocation must claim an empty private namespace");
        rejects([&] { (void)claimQuestAutomationOutputDirectory(sessions, token); });
        { std::ofstream out(first / "completed.json"); out << "accepted evidence"; }
        rejects([&] { (void)claimQuestAutomationOutputDirectory(sessions, token); });
        std::ifstream in(first / "completed.json");
        const std::string retained{std::istreambuf_iterator<char>(in), {}};
        require(retained == "accepted evidence", "reused token cannot overwrite previous output");
        const auto second = claimQuestAutomationOutputDirectory(sessions, std::string(32, 'b'));
        require(second != first && fs::is_empty(second), "consecutive invocations must be independent");

        fs::create_directory_symlink(sessions, f.root / "linked-sessions");
        rejects([&] { (void)claimQuestAutomationOutputDirectory(f.root / "linked-sessions", std::string(32, 'c')); });
        const auto otherSessions = f.root / "other-sessions";
        fs::create_directory(otherSessions);
        fs::create_directory_symlink(sessions / "automation", otherSessions / "automation");
        rejects([&] { (void)claimQuestAutomationOutputDirectory(otherSessions, std::string(32, 'c')); });
        require(!fs::exists(sessions / "automation" / std::string(32, 'c')),
                "substituted namespace base cannot create outputs at its destination");
        rejects([&] { (void)claimQuestAutomationOutputDirectory(f.root / "missing-sessions", token); });
        std::printf("Quest automation identity: %zu checks passed\n", checks);
        return 0;
    } catch (const std::exception& error) {
        std::fprintf(stderr, "Quest automation identity contract failed: %s\n", error.what());
        return 1;
    }
}
