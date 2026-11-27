#include "../../3dEpiSculpTMorph/SculptureKernelSourceWatch.h"
#include <array>
#include <cassert>
#include <iostream>
#include <stdexcept>
#include <unistd.h>

namespace fs = std::filesystem;
using Watch = epi_sculpt::SculptureKernelSourceWatch;
int main() {
    fs::path root = fs::current_path() / ("watch-test-" + std::to_string(getpid()));
    assert(fs::create_directory(root));
    struct Cleanup { fs::path p; ~Cleanup() { fs::remove_all(p); } } cleanup{root};
    auto write = [](const fs::path& p, const std::string& text) {
        std::ofstream out(p, std::ios::binary); out << text; out.close(); assert(out);
    };
    auto kernel = root / "main.cl";
    write(kernel, "initial");
    auto scan = [&] { return Watch::scan(kernel); };
    assert(scan());
    Watch watch;
    watch.initialize(scan());
    int requests = 0;
    bool active = true;
    std::array<unsigned, 6> ids{1, 2, 3, 4, 5, 6}, received{};
    auto enqueue = [&] { if (!active) return false; received = ids; ++requests; return true; };
    auto changed = [&] { assert(watch.poll(scan, enqueue)); assert(!watch.poll(scan, enqueue)); };
    assert(!watch.poll(scan, enqueue));
    fs::create_directories(root / "components/reduction/nested");
    auto component = root / "components/reduction/nested/fold.cl";
    write(component, "aaaa"); changed();
    auto timestamp = fs::last_write_time(component);
    write(component, "bbbb"); fs::last_write_time(component, timestamp); changed();
    write(component, "cccc"); fs::last_write_time(component, timestamp - std::chrono::hours(1)); changed();
    auto renamed = component.parent_path() / "other.cl";
    fs::rename(component, renamed); changed();
    fs::remove(renamed); changed();
    write(kernel, "updated"); changed();
    write(root / "header.clh", "header"); changed();
    write(root / "ignored.txt", "ignore");
    fs::create_directories(root / "build"); write(root / "build/generated.cl", "ignore");
    fs::create_directory_symlink(root / "build", root / "components/link");
    fs::create_symlink(root / "header.clh", root / "components/link.clh");
    assert(!watch.poll(scan, enqueue));
    write(component, "pending"); active = false;
    assert(!watch.poll(scan, enqueue)); active = true; changed();
    assert(received == ids);
    write(component, "retry");
    assert(!watch.poll([] { return std::optional<Watch::Snapshot>{}; }, enqueue));
    try { watch.poll(scan, []() -> bool { throw std::runtime_error("enqueue"); }); assert(false); }
    catch (const std::runtime_error&) {}
    changed();
    write(component, "false retry");
    assert(!watch.poll(scan, [] { return false; })); changed();
    // A failed initial scan must not acknowledge changes before a queue exists.
    Watch uninitialized;
    active = false; assert(!uninitialized.poll(scan, enqueue));
    active = true; assert(uninitialized.poll(scan, enqueue));
    assert(!uninitialized.poll(scan, enqueue));
    // Failed real scans (missing tree or bounded-byte rejection) preserve identity.
    assert(!Watch::scan(root / "absent/main.cl"));
    write(component, std::string(16 * 1024 * 1024 + 1, 'x'));
    assert(!watch.poll(scan, enqueue));
    write(component, "recovered"); changed();
    fs::remove(kernel); changed();
    write(kernel, "restored"); changed();
    fs::remove_all(root / "components"); changed();
    assert(requests > 10);
    std::cout << "source-watch filesystem and request-policy checks passed\n";
}
