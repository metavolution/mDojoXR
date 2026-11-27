// Pure Math/Persistence contract. Native fault injection stays at link time.
#include "RecursiveHopfTorusPersistence.h"

#include <cerrno>
#include <cstdarg>
#include <csignal>
#include <cstdio>
#include <fstream>
#include <iterator>
#include <set>
#include <stdexcept>
#include <string>
#include <system_error>
#include <sys/resource.h>
#include <sys/syscall.h>
#include <sys/wait.h>
#include <unistd.h>

namespace fs = std::filesystem;
using namespace epi_sculpt::recursive_hopf;

namespace {
enum class Fault { None, SecondFileOpen, Commit, Unsupported, DestinationRace };
Fault fault = Fault::None;

void require(bool condition, const char* message) {
    if (!condition) throw std::runtime_error(message);
}

std::string read(const fs::path& path) {
    std::ifstream input(path, std::ios::binary);
    require(input.good(), "missing expected file");
    return {std::istreambuf_iterator<char>(input), std::istreambuf_iterator<char>()};
}

void write(const fs::path& path, std::string_view text) {
    std::ofstream output(path, std::ios::binary);
    output << text;
    output.close();
    require(output.good(), "fixture write failed");
}

void noStaging(const fs::path& parent) {
    for (const auto& entry : fs::directory_iterator(parent)) {
        require(!entry.path().filename().string().starts_with("."), "attempt staging leaked");
    }
}

struct Fixture {
    Grammar grammar = Grammar::prepare(Recipe{}, 0.25);
    TraversalBudget budget{};
    TraversalResult traversal = grammar.traverse(budget);
    CaptureObservationMetadata metadata{
        .generation = 17, .producerDevice = "CPU-reference",
        .submissionSerial = 29, .presetName = "contract", .paletteName = "neutral"};

    void publish(const fs::path& path) const {
        writeCaptureBundle(path, grammar, budget, traversal, metadata);
    }
};

template<class F> void expectFailure(F operation) {
    bool failed = false;
    try { operation(); }
    catch (const std::exception&) { failed = true; }
    require(failed, "expected publication failure");
}

// Delayed stream writes must fail even when an unprivileged permission test
// would be bypassed by the execution user. Restore the process limit/signal.
struct FileSizeLimit {
    rlimit previous{};
    using SignalHandler = void (*)(int);
    SignalHandler previousSignal = SIG_DFL;

    FileSizeLimit() {
        require(::getrlimit(RLIMIT_FSIZE, &previous) == 0, "getrlimit failed");
        auto limited = previous;
        limited.rlim_cur = 32;
        require(::setrlimit(RLIMIT_FSIZE, &limited) == 0, "setrlimit failed");
        previousSignal = std::signal(SIGXFSZ, SIG_IGN);
    }
    ~FileSizeLimit() {
        ::setrlimit(RLIMIT_FSIZE, &previous);
        std::signal(SIGXFSZ, previousSignal);
    }
};
} // namespace

extern "C" char* __real_mkdtemp(char*);
extern "C" long __real_syscall(long, ...);

extern "C" char* __wrap_mkdtemp(char* pattern) {
    char* created = __real_mkdtemp(pattern);
    if (created && fault == Fault::SecondFileOpen) {
        fs::create_directory(fs::path(created) / "grammar.json");
    }
    return created;
}

extern "C" long __wrap_syscall(long number, ...) {
    // Only the persistence unit's direct renameat2 call is wrapped. libc's
    // internal syscalls and the math implementation are not interposed.
    if (number != SYS_renameat2) { errno = ENOSYS; return -1; }
    va_list args;
    va_start(args, number);
    const int sourceFd = va_arg(args, int);
    const char* source = va_arg(args, const char*);
    const int targetFd = va_arg(args, int);
    const char* target = va_arg(args, const char*);
    const int flags = va_arg(args, int);
    va_end(args);
    if (fault == Fault::Commit || fault == Fault::Unsupported) {
        errno = fault == Fault::Commit ? EIO : ENOSYS;
        return -1;
    }
    if (fault == Fault::DestinationRace) fs::create_directory(target);
    return __real_syscall(number, sourceFd, source, targetFd, target, flags);
}

int main(int argc, char** argv) {
    if (argc != 2) return 2;
    const fs::path root(argv[1]);
    bool ownsRoot = false;
    try {
        fs::create_directories(root.parent_path());
        ownsRoot = fs::create_directory(root);
        require(ownsRoot, "test root must not already exist");
        const Fixture fixture;
        const auto destination = root / "capture";
        const auto foreign = root / "capture.tmp";
        fs::create_directory(foreign);
        write(foreign / "sentinel", "foreign staging");

        try {
            fixture.publish(destination);
        } catch (const fs::filesystem_error& error) {
            if (error.code() != std::errc::invalid_argument &&
                error.code() != std::errc::operation_not_supported &&
                error.code() != std::errc::function_not_supported) throw;
            require(!fs::exists(destination), "unsupported commit published output");
            require(read(foreign / "sentinel") == "foreign staging", "foreign staging changed");
            noStaging(root);
            fs::remove_all(root);
            std::puts("Hopf capture publication: filesystem lacks atomic no-replace rename; fail-closed cleanup passed, publication cases skipped");
            return 77;
        }
        std::set<std::string> files;
        for (const auto& entry : fs::directory_iterator(destination)) {
            files.insert(entry.path().filename().string());
        }
        require(files == std::set<std::string>{"recipe.epihopf", "grammar.json", "observation.txt"},
                "bundle is not exactly the three complete files");
        require(read(destination / "recipe.epihopf") == serializeRecipeText(fixture.grammar.recipe(), "contract"),
                "recipe bytes differ");
        require(loadRecipeFile(destination / "recipe.epihopf").childScale == fixture.grammar.recipe().childScale,
                "recipe does not parse");
        require(read(destination / "grammar.json") == serializeGrammarJson(fixture.grammar), "grammar bytes differ");
        const auto observation = read(destination / "observation.txt");
        require(observation == serializeObservationReport(fixture.grammar, fixture.budget,
                                                         fixture.traversal, fixture.metadata),
                "observation bytes differ");
        require(observation.find("generation = 17\n") != std::string::npos &&
                observation.find("submission_serial = 29\n") != std::string::npos, "identity lost");
        expectFailure([&] { fixture.publish(destination); });
        require(read(destination / "observation.txt") == observation, "existing capture changed");

        const auto empty = root / "empty";
        fs::create_directory(empty);
        expectFailure([&] { fixture.publish(empty); });
        require(fs::is_empty(empty), "existing empty directory replaced");
        const auto file = root / "file";
        write(file, "prior file");
        expectFailure([&] { fixture.publish(file); });
        require(read(file) == "prior file", "existing file changed");
        const auto symlink = root / "link";
        fs::create_symlink("missing", symlink);
        expectFailure([&] { fixture.publish(symlink); });
        require(fs::is_symlink(symlink) && fs::read_symlink(symlink) == "missing", "dangling link replaced");
        noStaging(root);

        const auto retry = root / "retry";
        for (auto injected : {Fault::SecondFileOpen, Fault::Commit, Fault::Unsupported}) {
            fault = injected;
            expectFailure([&] { fixture.publish(retry); });
            fault = Fault::None;
            require(!fs::exists(retry), "failed write/commit published output");
            noStaging(root);
        }
        {
            FileSizeLimit limit;
            expectFailure([&] { fixture.publish(retry); });
        }
        require(!fs::exists(retry), "failed flush published output");
        noStaging(root);
        fixture.publish(retry);

        const auto raced = root / "raced";
        fault = Fault::DestinationRace;
        expectFailure([&] { fixture.publish(raced); });
        fault = Fault::None;
        require(fs::is_empty(raced), "destination created at commit was overwritten");
        noStaging(root);

        const auto shared = root / "concurrent";
        pid_t children[4]{};
        int gate[2];
        require(::pipe(gate) == 0, "pipe failed");
        for (auto& child : children) {
            child = ::fork();
            require(child >= 0, "fork failed");
            if (child == 0) {
                ::close(gate[1]);
                char token;
                if (::read(gate[0], &token, 1) != 1) ::_exit(30);
                try { fixture.publish(shared); ::_exit(0); }
                catch (const fs::filesystem_error& error) {
                    ::_exit(error.code() == std::errc::file_exists ? 10 : 20);
                } catch (...) { ::_exit(21); }
            }
        }
        ::close(gate[0]);
        require(::write(gate[1], "go!!", 4) == 4, "release writers failed");
        ::close(gate[1]);
        int winners = 0;
        for (auto child : children) {
            int status = 0;
            require(::waitpid(child, &status, 0) == child && WIFEXITED(status), "writer child failed");
            const int code = WEXITSTATUS(status);
            require(code == 0 || code == 10, "unexpected concurrent publication error");
            winners += code == 0;
        }
        require(winners == 1, "concurrent publication must have exactly one winner");
        require(read(shared / "observation.txt") == observation, "concurrent winner incomplete");
        require(read(foreign / "sentinel") == "foreign staging", "foreign staging was changed");
        noStaging(root);
        for (const auto& invalid : {fs::path{}, root / ".", root / ".."}) {
            expectFailure([&] { fixture.publish(invalid); });
        }
        fs::remove_all(root);
        std::puts("Hopf capture publication: complete bundle, no replacement, failure cleanup, retry, race and concurrency passed");
        return 0;
    } catch (const std::exception& error) {
        if (ownsRoot) { std::error_code ignored; fs::remove_all(root, ignored); }
        std::fprintf(stderr, "Hopf capture publication test failed: %s\n", error.what());
        return 1;
    }
}
