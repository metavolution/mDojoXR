// Isolated filesystem/digest contracts; no Android, Vulkan or app loop.
#include "platform/android/QuestRuntimeContent.h"

#include <cstdio>
#include <fstream>
#include <iterator>
#include <utility>

namespace {
namespace fs = std::filesystem;
using namespace mdojo;
using namespace mdojo::android;
std::size_t checks = 0, sequence = 0, skipped = 0;

void require(bool good, const char* message) {
    ++checks;
    if (!good) throw std::runtime_error(message);
}

template <typename Action>
void rejects(Action&& action) {
    bool rejected = false;
    try { action(); } catch (const std::runtime_error&) { rejected = true; }
    require(rejected, "invalid content transaction must reject");
}

void write(const fs::path& path, std::string_view bytes) {
    fs::create_directories(path.parent_path());
    std::ofstream out(path, std::ios::binary);
    out.write(bytes.data(), static_cast<std::streamsize>(bytes.size()));
    out.close();
    require(static_cast<bool>(out), "fixture write failed");
}

std::string read(const fs::path& path) {
    std::ifstream in(path, std::ios::binary);
    require(static_cast<bool>(in), "fixture read failed");
    return {std::istreambuf_iterator<char>(in), {}};
}

struct Fixture {
    fs::path base, privateBase, root;
    // Expected aggregate independently computed with Python hashlib over the
    // exact two payloads, using the unchanged CMake manifest algorithm.
    QuestRuntimeManifest manifest = parseQuestRuntimeManifest(
        "mdojoxr-runtime-v1\n"
        "id c4d29199265ed0516de3bd51a8fb25218d36de270546b9fdf9b426e6016c8706\n"
        "assets/room.glb\nshaders/main.spv\n");

    explicit Fixture(const fs::path& output) {
        base = output / ("case-" + std::to_string(++sequence));
        require(fs::create_directory(base), "fixture directory must be exclusive");
        privateBase = base / "runtime";
        fs::create_directory(privateBase);
        root = privateBase / manifest.id;
    }
    ~Fixture() { std::error_code ec; fs::remove_all(base, ec); }

    std::uint64_t extract(const std::string& relative, const fs::path& destination,
                          std::uint64_t budget) {
        const std::string_view bytes = relative == "assets/room.glb" ? "room" : "shader";
        require(bytes.size() <= budget, "fixture extractor must honor remaining budget");
        write(destination / relative, bytes);
        return bytes.size();
    }
    void populate(const fs::path& destination) {
        for (const auto& path : manifest.paths)
            (void)extract(path, destination, kQuestRuntimeContentMaxBytes);
    }
    auto extractor(std::size_t& calls) {
        return [this, &calls](const std::string& path, const fs::path& destination,
                              std::uint64_t budget) {
            ++calls;
            return extract(path, destination, budget);
        };
    }
};

void digestBudgets(const fs::path& output) {
    Fixture f(output);
    write(f.base / "payload", "room");
    require(assetSha256Hex(f.base / "payload", 4) == assetSha256Hex(f.base / "payload"),
            "bounded digest must preserve existing API bytes at exact limit");
    rejects([&] { (void)assetSha256Hex(f.base / "payload", 3); });
    rejects([&] { (void)assetSha256Hex(f.base / "payload", 0); });
    write(f.base / "empty", "");
    require(assetSha256Hex(f.base / "empty", 0) ==
            "e3b0c44298fc1c149afbf4c8996fb92427ae41e4649b934ca495991b7852b855",
            "empty file fits zero budget and retains standard SHA-256");
    rejects([&] { (void)assetSha256Hex(f.base / "missing", 1); });
}

void reuseAndRepair(const fs::path& output) {
    Fixture f(output);
    f.populate(f.root);
    std::size_t calls = 0;
    require(questRuntimeContentVerified(f.root, f.manifest), "known byte aggregate must verify");
    ensureQuestRuntimeContent(f.root, f.manifest, f.extractor(calls));
    require(calls == 0, "unchanged tree cannot be extracted again");
    for (int corruption = 0; corruption < 4; ++corruption) {
        const auto room = f.root / "assets/room.glb";
        if (corruption == 0) write(room, "doom"); // same size, different truth
        if (corruption == 1) write(room, "r");
        if (corruption == 2) fs::remove(room);
        if (corruption == 3) { fs::remove(room); fs::create_directory(room); }
        require(!questRuntimeContentVerified(f.root, f.manifest), "damaged content cannot be reused");
        calls = 0;
        ensureQuestRuntimeContent(f.root, f.manifest, f.extractor(calls));
        require(calls == 2 && questRuntimeContentVerified(f.root, f.manifest),
                "one complete repair must restore verified bytes");
    }
}

void failedRepairRetainsOtherGenerations(const fs::path& output) {
    Fixture f(output);
    write(f.privateBase / "accepted-sibling/sentinel", "keep");
    const auto cwd = fs::current_path();
    std::size_t calls = 0;
    rejects([&] {
        ensureQuestRuntimeContent(f.root, f.manifest,
            [&](const std::string& path, const fs::path& destination, std::uint64_t budget) {
                ++calls;
                (void)f.extract(path, destination, budget);
                throw std::runtime_error("injected extraction failure");
                return std::uint64_t{0};
            });
    });
    require(calls == 1, "transport failure cannot restart extraction in the same launch");
    require(!questRuntimeContentVerified(f.root, f.manifest), "partial extraction cannot be accepted");
    require(read(f.privateBase / "accepted-sibling/sentinel") == "keep" && fs::current_path() == cwd,
            "failed preparation cannot activate cwd or prune accepted siblings");
    calls = 0;
    rejects([&] {
        ensureQuestRuntimeContent(f.root, f.manifest,
            [&](const std::string& path, const fs::path& destination, std::uint64_t budget) {
                ++calls;
                const auto copied = f.extract(path, destination, budget);
                if (path == "assets/room.glb") write(destination / path, "doom");
                return copied;
            });
    });
    require(calls == 2 && read(f.privateBase / "accepted-sibling/sentinel") == "keep",
            "completed but incorrect extraction must fail without a second repair/pruning");
    rejects([&] {
        ensureQuestRuntimeContent(f.root, f.manifest,
            [](const std::string&, const fs::path&, std::uint64_t budget) { return budget + 1; });
    });
    calls = 0;
    ensureQuestRuntimeContent(f.root, f.manifest, f.extractor(calls));
    require(calls == 2 && questRuntimeContentVerified(f.root, f.manifest),
            "a later launch can recover an incomplete generation");
}

void symlinkRejectionAndRepair(const fs::path& output) {
    for (int kind = 0; kind < 3; ++kind) {
        Fixture f(output);
        const auto outside = f.base / "outside";
        f.populate(outside);
        f.populate(f.root);
        if (kind == 0) {
            fs::remove(f.root / "assets/room.glb");
            fs::create_symlink(outside / "assets/room.glb", f.root / "assets/room.glb");
        } else if (kind == 1) {
            fs::remove_all(f.root / "assets");
            fs::create_directory_symlink(outside / "assets", f.root / "assets");
        } else {
            fs::remove_all(f.root);
            fs::create_directory_symlink(outside, f.root);
        }
        require(!questRuntimeContentVerified(f.root, f.manifest), "matching symlink bytes are not a private tree");
        std::size_t calls = 0;
        ensureQuestRuntimeContent(f.root, f.manifest, f.extractor(calls));
        require(calls == 2 && questRuntimeContentVerified(f.root, f.manifest), "symlink cache must repair locally");
        require(read(outside / "assets/room.glb") == "room" && read(outside / "shaders/main.spv") == "shader",
                "retirement must not remove or rewrite a symlink destination");
    }
    Fixture f(output);
    const auto outside = f.base / "outside";
    f.populate(outside / f.manifest.id);
    fs::remove(f.privateBase);
    fs::create_directory_symlink(outside, f.privateBase);
    require(!questRuntimeContentVerified(f.root, f.manifest), "substituted private base must reject");
    std::size_t calls = 0;
    rejects([&] { ensureQuestRuntimeContent(f.root, f.manifest, f.extractor(calls)); });
    require(calls == 0 && fs::exists(outside / f.manifest.id / "assets/room.glb"),
            "invalid base must fail before deletion/extraction");
}

void boundedTreeAndPrivateRoot(const fs::path& output) {
    Fixture f(output);
    f.populate(f.root);
    fs::resize_file(f.root / "assets/room.glb", kQuestRuntimeContentMaxBytes + 1);
    require(!questRuntimeContentVerified(f.root, f.manifest), "oversized sparse file must reject before hashing");
    fs::resize_file(f.root / "assets/room.glb", 300ull * 1024 * 1024);
    fs::resize_file(f.root / "shaders/main.spv", 300ull * 1024 * 1024);
    require(!questRuntimeContentVerified(f.root, f.manifest), "aggregate budget must admit all sizes before hashing");
    std::size_t calls = 0;
    ensureQuestRuntimeContent(f.root, f.manifest, f.extractor(calls));
    require(calls == 2 && questRuntimeContentVerified(f.root, f.manifest), "oversized cache can be replaced within budget");
    write(f.privateBase / "wrong-generation/sentinel", "keep");
    rejects([&] { ensureQuestRuntimeContent(f.privateBase / "wrong-generation", f.manifest, f.extractor(calls)); });
    require(read(f.privateBase / "wrong-generation/sentinel") == "keep", "unclaimed generation cannot be removed");
}

void malformedManifestCannotRetire(const fs::path& output) {
    Fixture f(output);
    write(f.root / "sentinel", "keep");
    std::size_t calls = 0;
    auto check = [&](const QuestRuntimeManifest& invalid) {
        require(!questRuntimeContentVerified(f.root, invalid), "invalid public manifest cannot verify");
        rejects([&] { ensureQuestRuntimeContent(f.root, invalid, f.extractor(calls)); });
        require(calls == 0 && read(f.root / "sentinel") == "keep",
                "invalid manifest must reject before retirement and extraction");
    };
    auto invalid = f.manifest;
    invalid.paths = {"../sentinel"};
    check(invalid);
    invalid.paths.assign(kQuestRuntimeManifestMaxFiles + 1, "a");
    check(invalid);
    invalid = f.manifest;
    invalid.id = ".";
    check(invalid);
}

void unreadableCache(const fs::path& output) {
    Fixture f(output);
    f.populate(f.root);
    const auto path = f.root / "assets/room.glb";
    const auto original = fs::status(path).permissions();
    fs::permissions(path, fs::perms::none);
    const bool processCanRead = static_cast<bool>(std::ifstream(path, std::ios::binary));
    const bool verified = questRuntimeContentVerified(f.root, f.manifest);
    fs::permissions(path, original);
    if (processCanRead) {
        ++skipped; // Elevated users bypass mode bits; do not claim this case passed.
    } else {
        require(!verified, "unreadable cache must not be accepted");
        std::size_t calls = 0;
        ensureQuestRuntimeContent(f.root, f.manifest, f.extractor(calls));
        require(calls == 0, "restoring access to correct bytes permits verified reuse");
    }
}
}  // namespace

int main(int argc, char** argv) {
    try {
        require(argc == 2 || argc == 4, "usage: fixture OUTPUT [WRITER_TREE MANIFEST]");
        const fs::path output = fs::absolute(argv[1]);
        fs::create_directories(output);
        digestBudgets(output);
        reuseAndRepair(output);
        failedRepairRetainsOtherGenerations(output);
        symlinkRejectionAndRepair(output);
        boundedTreeAndPrivateRoot(output);
        malformedManifestCannotRetire(output);
        unreadableCache(output);
        if (argc == 4) {
            const auto manifest = parseQuestRuntimeManifest(read(argv[3]));
            require(questRuntimeContentVerified(fs::absolute(argv[2]), manifest),
                    "native aggregate must agree with unchanged CMake writer");
        }
        std::printf("Quest runtime content: %zu checks passed; %zu permission cases skipped\n", checks, skipped);
        return 0;
    } catch (const std::exception& error) {
        std::fprintf(stderr, "Quest runtime content contract failed: %s\n", error.what());
        return 1;
    }
}
