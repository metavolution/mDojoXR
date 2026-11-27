#include "../../3dEpiSculpTMorph/SculptureOpenClHotSwap.h"
#include <cassert>
#include <chrono>
#include <condition_variable>
#include <memory>
#include <stdexcept>
#include <vector>

struct _cl_program { std::string source; int kernels = 0; };
struct _cl_kernel { cl_program program; };
static std::atomic<int> programs{0}, kernels{0};
enum class Failure { None, Program, Build, Kernel, Exception, NullProgram, NullKernel };
static Failure failure = Failure::None;
static std::mutex gateMutex;
static std::condition_variable gateCv;
static std::vector<std::pair<std::string, std::string>> builds;
static bool blockBuild = false, entered = false, resumeBuild = false;
extern "C" {
CL_API_ENTRY cl_program CL_API_CALL clCreateProgramWithSource(cl_context, cl_uint, const char** source, const size_t* lengths, cl_int* error) {
    *error = failure == Failure::Program ? CL_INVALID_VALUE : CL_SUCCESS;
    if (failure == Failure::NullProgram) return nullptr;
    ++programs; return new _cl_program{std::string(source[0], lengths[0])};
}
CL_API_ENTRY cl_int CL_API_CALL clBuildProgram(cl_program program, cl_uint, const cl_device_id*, const char* options, void(CL_CALLBACK*)(cl_program,void*), void*) {
    {
        std::unique_lock lock(gateMutex);
        builds.emplace_back(program->source, options);
        if (blockBuild) { entered = true; gateCv.notify_all(); gateCv.wait(lock, [] { return resumeBuild; }); }
    }
    if (failure == Failure::Exception) throw std::bad_alloc();
    return (failure == Failure::Build || program->source == "reject blocked") ? CL_BUILD_PROGRAM_FAILURE : CL_SUCCESS;
}
CL_API_ENTRY cl_kernel CL_API_CALL clCreateKernel(cl_program program, const char*, cl_int* error) {
    *error = failure == Failure::Kernel ? CL_INVALID_KERNEL_NAME : CL_SUCCESS;
    if (failure == Failure::NullKernel) return nullptr;
    ++kernels; ++program->kernels; return new _cl_kernel{program};
}
CL_API_ENTRY cl_int CL_API_CALL clGetProgramBuildInfo(cl_program, cl_device_id, cl_program_build_info, size_t, void*, size_t*) {
    // Failed diagnostics must be safe even without initializing the output size.
    return CL_INVALID_VALUE;
}
CL_API_ENTRY cl_int CL_API_CALL clReleaseKernel(cl_kernel kernel) {
    assert(kernel && kernel->program->kernels > 0);
    --kernel->program->kernels; --kernels; delete kernel; return CL_SUCCESS;
}
CL_API_ENTRY cl_int CL_API_CALL clReleaseProgram(cl_program program) {
    assert(program && program->kernels == 0); // Kernel must retire first.
    --programs; delete program; return CL_SUCCESS;
}
}
static void wait(epi_sculpt::SculptureOpenClHotSwap& swap) {
    auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(3);
    while (swap.isCompiling()) {
        assert(std::chrono::steady_clock::now() < deadline);
        std::this_thread::yield();
    }
}
int main() {
    using epi_sculpt::SculptureOpenClHotSwap;
    {
        SculptureOpenClHotSwap swap(nullptr,nullptr,"probe");
        assert(!swap.acquireActiveKernel());
        swap.requestAsyncCompile("A"); wait(swap);
        assert(programs == 1 && kernels == 1);
        swap.requestAsyncCompile("B"); wait(swap); // Replace before first acquire.
        assert(programs == 1 && kernels == 1);
        auto active = swap.acquireActiveKernel(); assert(active);
        for (auto f : {Failure::Program, Failure::Build, Failure::Kernel,
                       Failure::Exception, Failure::NullProgram, Failure::NullKernel}) {
            failure = f;
            swap.requestAsyncCompile("invalid"); wait(swap);
            assert(programs == 1 && kernels == 1);
            assert(swap.acquireActiveKernel() == active);
        }
        failure = Failure::None;
        swap.requestAsyncCompile("C"); wait(swap);
        assert(programs == 2 && kernels == 2);
        // Failed next build also preserves the already-successful pending result.
        failure = Failure::Build;
        swap.requestAsyncCompile("invalid after pending"); wait(swap);
        assert(programs == 2 && kernels == 2);
        auto next = swap.acquireActiveKernel(); assert(next && next != active);
        assert(programs == 1 && kernels == 1);
        failure = Failure::None;
        swap.requestAsyncCompile("unconsumed at shutdown"); wait(swap);
        assert(programs == 2 && kernels == 2);
    }
    assert(programs == 0 && kernels == 0);
    // A blocked driver build cannot consume queued requests until released:
    // intermediate B is replaced by C, with C's exact options and owned source.
    for (const auto* first : {"blocked", "reject blocked"}) {
        SculptureOpenClHotSwap swap(nullptr,nullptr,"probe");
        {
            std::lock_guard lock(gateMutex);
            builds.clear(); blockBuild=true; entered=false; resumeBuild=false;
        }
        swap.requestAsyncCompile(first, "first-options");
        {
            std::unique_lock lock(gateMutex);
            assert(gateCv.wait_for(lock,std::chrono::seconds(3),[] { return entered; }));
        }
        swap.requestAsyncCompile("B", "discarded-options");
        std::string latest="C", options="latest-options";
        swap.requestAsyncCompile(latest, options);
        latest="mutated"; options="mutated";
        assert(swap.isCompiling());
        {
            std::lock_guard lock(gateMutex); resumeBuild=true; gateCv.notify_all();
        }
        wait(swap);
        {
            std::lock_guard lock(gateMutex);
            assert(builds.size()==2 && builds[0].first==first);
            assert(builds[1].first=="C" && builds[1].second=="latest-options");
            blockBuild=false;
        }
        auto active=swap.acquireActiveKernel();
        assert(active && active->program->source=="C");
        // The idle worker accepts later requests without recreation/join.
        swap.requestAsyncCompile("D"); wait(swap);
        assert(swap.acquireActiveKernel()->program->source=="D");
    }
    assert(programs == 0 && kernels == 0);
    // Destruction joins an in-progress build before retiring its pending result.
    {
        auto swap = std::make_unique<SculptureOpenClHotSwap>(nullptr,nullptr,"probe");
        { std::lock_guard lock(gateMutex); blockBuild = true; entered = false; resumeBuild = false; }
        swap->requestAsyncCompile("blocked");
        {
            std::unique_lock lock(gateMutex);
            assert(gateCv.wait_for(lock,std::chrono::seconds(3),[] { return entered; }));
        }
        swap->requestAsyncCompile("queued during shutdown");
        std::thread release([] {
            std::lock_guard lock(gateMutex); resumeBuild = true; gateCv.notify_all();
        });
        swap.reset(); release.join();
    }
    assert(programs == 0 && kernels == 0);
}
