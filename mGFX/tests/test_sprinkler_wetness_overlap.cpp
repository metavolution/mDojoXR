// Actual dispatcher implementation linked to an in-order, controllable OpenCL sink.
#define CL_TARGET_OPENCL_VERSION 120
#include <CL/cl.h>
#include <CL/cl_ext.h>
#include <algorithm>
#include <array>
#include <cstdint>
#include <cstring>
#include <functional>
#include <iostream>
#include <memory>
#include <stdexcept>
#include <string>
#include <string_view>
#include <vector>
#define private public
#define protected public
#include "ExperimentGroundWetnessOpenClDispatcher.h"
#undef private
#undef protected

#define CHECK(x) do { if (!(x)) { std::cerr << "FAIL " << __LINE__ << ": " #x "\n"; std::abort(); } } while (false)
struct _cl_mem { int value = 0; };
struct _cl_kernel { int kind; std::array<cl_mem, 8> mem{}; };
struct _cl_event { int id; };
struct _cl_command_queue {};
static _cl_command_queue queue;
static std::vector<std::function<void()>> work;
static int waits, finishes, flushes, reads, events, releases, enqueueCalls, setCalls;
static int failEnqueue, failSet, failFlush, failFinish, failWait, failQuery, status;
static int nextEvent, eventReleases, sourceReads;
static bool releasedWhileQueued;
static void resetSink() {
    CHECK(work.empty() && events == 0);
    waits = finishes = flushes = reads = releases = enqueueCalls = setCalls = 0;
    failEnqueue = failSet = failFlush = failFinish = failWait = failQuery = 0;
    status = CL_COMPLETE; nextEvent = eventReleases = sourceReads = 0; releasedWhileQueued = false;
}
static void runQueue() { auto pending = std::move(work); work.clear(); for (auto& f : pending) f(); }
extern "C" {
CL_API_ENTRY cl_int CL_API_CALL clSetKernelArg(cl_kernel k, cl_uint index, size_t n, const void* value) {
    if (++setCalls == failSet) return CL_INVALID_ARG_VALUE;
    if (n == sizeof(cl_mem) && index < k->mem.size()) std::memcpy(&k->mem[index], value, n);
    return CL_SUCCESS;
}
CL_API_ENTRY cl_int CL_API_CALL clEnqueueNDRangeKernel(cl_command_queue, cl_kernel k, cl_uint, const size_t*, const size_t*, const size_t*, cl_uint, const cl_event*, cl_event* event) {
    if (++enqueueCalls == failEnqueue) return CL_OUT_OF_RESOURCES;
    const auto args = k->mem; const int kind = k->kind;
    work.push_back([=] {
        if (kind == 1) args[2]->value += 10;
        if (kind == 2) { args[0]->value -= 1; args[2]->value += 1; }
        if (kind == 3) args[1]->value = args[0]->value + 100;
        if (kind == 4) args[0]->value = 0;
    });
    if (event) { *event = new _cl_event{++nextEvent}; ++events; }
    return CL_SUCCESS;
}
CL_API_ENTRY cl_int CL_API_CALL clFlush(cl_command_queue) { ++flushes; return failFlush ? CL_OUT_OF_RESOURCES : CL_SUCCESS; }
CL_API_ENTRY cl_int CL_API_CALL clFinish(cl_command_queue) { ++finishes; if (failFinish) return CL_OUT_OF_RESOURCES; runQueue(); return CL_SUCCESS; }
CL_API_ENTRY cl_int CL_API_CALL clWaitForEvents(cl_uint, const cl_event*) { ++waits; if (failWait) return CL_OUT_OF_RESOURCES; runQueue(); return CL_SUCCESS; }
CL_API_ENTRY cl_int CL_API_CALL clGetEventInfo(cl_event, cl_event_info param, size_t, void* output, size_t*) {
    CHECK(param == CL_EVENT_COMMAND_EXECUTION_STATUS); if (failQuery) return CL_OUT_OF_RESOURCES;
    *static_cast<cl_int*>(output) = status; return CL_SUCCESS;
}
CL_API_ENTRY cl_int CL_API_CALL clReleaseEvent(cl_event event) { CHECK(event); --events; ++eventReleases; delete event; return CL_SUCCESS; }
CL_API_ENTRY cl_int CL_API_CALL clEnqueueCopyBuffer(cl_command_queue, cl_mem src, cl_mem dst, size_t, size_t, size_t, cl_uint, const cl_event*, cl_event*) { work.push_back([=] { dst->value = src->value; }); return CL_SUCCESS; }
CL_API_ENTRY cl_int CL_API_CALL clEnqueueReadBuffer(cl_command_queue, cl_mem mem, cl_bool blocking, size_t, size_t size, void* out, cl_uint, const cl_event*, cl_event*) {
    CHECK(blocking == CL_TRUE); ++reads; runQueue(); std::memset(out, 0, size); std::memcpy(out, &mem->value, std::min(size, sizeof(mem->value))); return CL_SUCCESS;
}
CL_API_ENTRY cl_int CL_API_CALL clEnqueueWriteBuffer(cl_command_queue, cl_mem mem, cl_bool blocking, size_t, size_t size, const void* in, cl_uint, const cl_event*, cl_event*) {
    CHECK(blocking == CL_TRUE); runQueue(); std::memcpy(&mem->value, in, std::min(size, sizeof(mem->value))); return CL_SUCCESS;
}
CL_API_ENTRY cl_int CL_API_CALL clReleaseMemObject(cl_mem mem) { if (!work.empty()) releasedWhileQueued = true; ++releases; delete mem; return CL_SUCCESS; }
CL_API_ENTRY cl_int CL_API_CALL clReleaseKernel(cl_kernel k) { delete k; return CL_SUCCESS; }
CL_API_ENTRY cl_int CL_API_CALL clReleaseProgram(cl_program) { return CL_SUCCESS; }
}
namespace epi_sculpt {
CoreOpenClDispatcherBase::CoreOpenClDispatcherBase(cl_context c, cl_device_id d) : context_(c), device_(d), queue_(&queue) {}
CoreOpenClDispatcherBase::~CoreOpenClDispatcherBase() = default;
void CoreOpenClDispatcherBase::check(cl_int e, const char*) const { if (e != CL_SUCCESS) throw std::runtime_error("fake OpenCL failure"); }
std::string CoreOpenClDispatcherBase::readTextFile(const std::string&) const { ++sourceReads; throw std::runtime_error("unexpected program load"); }
CoreOpenClDispatcherBase::ProgramCandidate CoreOpenClDispatcherBase::buildProgramCandidate(const std::string&, const std::string&, std::string_view) const { return {}; }
CoreOpenClDispatcherBase::ProgramCandidate::~ProgramCandidate() = default;
CoreOpenClDispatcherBase::ProgramCandidate::ProgramCandidate(ProgramCandidate&&) noexcept = default;
CoreOpenClDispatcherBase::ProgramCandidate& CoreOpenClDispatcherBase::ProgramCandidate::operator=(ProgramCandidate&&) noexcept = default;
cl_kernel CoreOpenClDispatcherBase::ProgramCandidate::createKernel(const char*) { throw std::runtime_error("unexpected kernel creation"); }
void CoreOpenClDispatcherBase::releaseExternalBuffers() noexcept {}
bool CoreOpenClDispatcherBase::clearExternalOutputsChecked() noexcept { return true; }
}
// Compile the producer's verbatim commit method against observable sinks.
namespace epi_sculpt {
struct CommitSink {
    enum class State { Good, Pending, Failed } state = State::Good;
    int commits = 0;
    bool canCommitKernel() const noexcept { return state == State::Good; }
    void commitKernel(int&&) noexcept { ++commits; }
};
class ExperimentSprinklerProducer {
public:
    struct PreparedKernelReload { int particle = 1, mist = 2, wetness = 3; };
    std::unique_ptr<CommitSink> particleDispatcher_ = std::make_unique<CommitSink>();
    std::unique_ptr<CommitSink> mistDispatcher_ = std::make_unique<CommitSink>();
    std::unique_ptr<CommitSink> groundWetnessDispatcher_ = std::make_unique<CommitSink>();
    std::string lastOpenClError_;
    bool mistSamplingSupportCertified_ = true;
    bool commitKernelReload(PreparedKernelReload&& prepared) noexcept;
};
#include "sprinkler_commit.inc"
}
using Dispatcher = epi_sculpt::ExperimentGroundWetnessOpenClDispatcher;
static void initialize(Dispatcher& d, unsigned canopy = 1) {
    d.program_ = reinterpret_cast<cl_program>(std::uintptr_t{1});
    d.depositKernel_ = new _cl_kernel{1, {}}; d.releaseCanopyDripsKernel_ = new _cl_kernel{2, {}};
    d.evolveKernel_ = new _cl_kernel{3, {}}; d.clearKernel_ = new _cl_kernel{4, {}};
    d.fieldBuffer_ = new _cl_mem{5}; d.fieldScratchBuffer_ = new _cl_mem{-1};
    d.canopyBuffer_ = new _cl_mem{}; d.canopyStorageBuffer_ = new _cl_mem{3};
    d.checkpointFieldBuffer_ = new _cl_mem{}; d.checkpointCanopyStorageBuffer_ = new _cl_mem{};
    d.particlesBuffer_ = new _cl_mem{}; d.cellCount_ = 1; d.particleCapacity_ = 2; d.canopyCount_ = canopy;
}
static const std::array<float, 4> wind{};
template<class F> static bool failed(F f) { try { return !f(); } catch (const std::exception&) { return true; } }
template<class F> static bool threw(F f) { try { f(); return false; } catch (const std::exception&) { return true; } }
int main() {
    {
        using Producer = epi_sculpt::ExperimentSprinklerProducer;
        using State = epi_sculpt::CommitSink::State;
        Producer producer;
        for (auto state : {State::Pending, State::Failed}) {
            producer.groundWetnessDispatcher_->state = state;
            CHECK(!producer.commitKernelReload(Producer::PreparedKernelReload{}));
            CHECK(producer.particleDispatcher_->commits == 0 && producer.mistDispatcher_->commits == 0
                  && producer.groundWetnessDispatcher_->commits == 0 && producer.mistSamplingSupportCertified_);
        }
        producer.groundWetnessDispatcher_->state = State::Good;
        CHECK(producer.commitKernelReload(Producer::PreparedKernelReload{}));
        CHECK(producer.particleDispatcher_->commits == 1 && producer.mistDispatcher_->commits == 1
              && producer.groundWetnessDispatcher_->commits == 1 && !producer.mistSamplingSupportCertified_);
    }
    {
        resetSink(); Dispatcher d(nullptr, nullptr); initialize(d); cl_mem impact = d.particlesBuffer_;
        const auto before = d.fieldBuffer_; const auto scratch = d.fieldScratchBuffer_;
        CHECK(d.beginScientificStepCheckpoint());
        CHECK(d.enqueueUpdate(impact, 1, wind));
        CHECK(flushes == 1 && waits == 0 && finishes == 0 && reads == 0 && events == 1);
        CHECK(d.fieldBuffer_ == before && d.fieldScratchBuffer_ == scratch);
        CHECK(!d.enqueueUpdate(impact, 1, wind));
        std::vector<epi_sculpt::experiment_ground_wetness_gpu_abi::GroundWetnessCellGpu> cells;
        std::vector<float> canopy;
        CHECK(threw([&] { d.readback(cells); })); CHECK(threw([&] { d.readbackCanopyStorage(canopy); }));
        CHECK(reads == 0 && d.completeUpdate());
        CHECK(waits == 1 && events == 0 && d.fieldBuffer_ == scratch && d.fieldScratchBuffer_ == before);
        CHECK(d.fieldBuffer_->value == 116 && d.canopyStorageBuffer_->value == 2);
        d.readback(cells); d.readbackCanopyStorage(canopy); CHECK(reads == 2);
        d.commitScientificStep(); CHECK(!d.scientificCheckpointActive_);
    }
    for (unsigned canopy : {0U, 1U}) {
        resetSink(); Dispatcher d(nullptr, nullptr); initialize(d, canopy);
        CHECK(!d.enqueueUpdate(nullptr, 1, wind)); CHECK(!d.enqueueUpdate(d.particlesBuffer_, 3, wind));
        CHECK(d.enqueueUpdate(nullptr, 0, wind)); CHECK(enqueueCalls == (canopy ? 2 : 1));
        CHECK(d.completeUpdate()); CHECK(d.fieldBuffer_->value == (canopy ? 106 : 105));
    }
    // Failures before and after work is queued, including after an event exists.
    for (int which = 0; which < 7; ++which) {
        resetSink(); Dispatcher d(nullptr, nullptr); initialize(d); const auto original = d.fieldBuffer_;
        CHECK(d.beginScientificStepCheckpoint());
        if (which == 0) failSet = 1;
        if (which == 1) failSet = 8;
        if (which == 2) failEnqueue = 1;
        if (which == 3) failEnqueue = 2;
        if (which == 4) failEnqueue = 3;
        if (which == 5) failFlush = 1;
        if (which == 6) failSet = 15;
        CHECK(failed([&] { return d.enqueueUpdate(d.particlesBuffer_, 1, wind); }));
        CHECK(d.fieldBuffer_ == original);
        failSet = failEnqueue = failFlush = 0;
        CHECK(d.rollbackScientificStep());
        CHECK(work.empty() && events == 0 && d.fieldBuffer_ == original);
        CHECK(d.fieldBuffer_->value == 5 && d.canopyStorageBuffer_->value == 3);
        d.clear(); CHECK(d.fieldBuffer_->value == 0 && d.canopyStorageBuffer_->value == 0);
        CHECK(d.enqueueUpdate(nullptr, 0, wind) && d.completeUpdate());
    }
    // The legacy blocking wrapper drains a partially submitted update before
    // propagating its enqueue exception to its caller.
    {
        resetSink(); Dispatcher d(nullptr, nullptr); initialize(d);
        CHECK(d.beginScientificStepCheckpoint()); failEnqueue = 2;
        CHECK(threw([&] { static_cast<void>(d.update(d.particlesBuffer_, 1, wind)); }));
        CHECK(work.empty() && finishes > 0 && !d.canCommitKernel());
        failEnqueue = 0; CHECK(d.rollbackScientificStep());
        CHECK(d.fieldBuffer_->value == 5 && d.canopyStorageBuffer_->value == 3);
    }
    // A waited event can still carry an execution error. No error path publishes.
    for (int which = 0; which < 4; ++which) {
        resetSink(); Dispatcher d(nullptr, nullptr); initialize(d); const auto original = d.fieldBuffer_;
        CHECK(d.beginScientificStepCheckpoint()); CHECK(d.enqueueUpdate(d.particlesBuffer_, 1, wind));
        if (which == 0) failWait = 1;
        if (which == 1) failQuery = 1;
        if (which == 2) status = -7;
        if (which == 3) status = CL_RUNNING;
        CHECK(!d.completeUpdate()); CHECK(d.fieldBuffer_ == original && !d.canCommitKernel());
        std::vector<epi_sculpt::experiment_ground_wetness_gpu_abi::GroundWetnessCellGpu> cells;
        CHECK(threw([&] { d.readback(cells); }));
        failWait = failQuery = 0; status = CL_COMPLETE;
        CHECK(!d.rollbackScientificStep());
        CHECK(events == 0 && work.empty() && d.fieldBuffer_->value == 5 && d.canopyStorageBuffer_->value == 3);
        d.clear(); CHECK(d.enqueueUpdate(nullptr, 0, wind) && d.completeUpdate());
    }
    // A failed finish plus nonterminal event cannot prove that queued work is
    // finished. Retain the event and forbid readback, reset and publication.
    {
        resetSink(); Dispatcher d(nullptr, nullptr); initialize(d); const auto original = d.fieldBuffer_;
        CHECK(d.beginScientificStepCheckpoint()); CHECK(d.enqueueUpdate(d.particlesBuffer_, 1, wind));
        failFinish = 1; status = CL_RUNNING;
        CHECK(!d.completeUpdate()); CHECK(waits == 0 && events == 1 && d.fieldBuffer_ == original);
        CHECK(!work.empty() && !d.rollbackScientificStep());
        CHECK(threw([&] { d.clear(); })); CHECK(events == 1 && !work.empty());
        failFinish = 0; status = CL_COMPLETE;
        CHECK(!d.rollbackScientificStep()); CHECK(events == 0 && work.empty());
        CHECK(d.fieldBuffer_->value == 5 && d.canopyStorageBuffer_->value == 3);
        d.clear();
    }
    // A terminal error is also a proof of lifetime completion, but never a
    // successful generation, even when clFinish itself reports failure.
    {
        resetSink(); Dispatcher d(nullptr, nullptr); initialize(d); const auto original = d.fieldBuffer_;
        CHECK(d.beginScientificStepCheckpoint()); CHECK(d.enqueueUpdate(d.particlesBuffer_, 1, wind));
        runQueue(); failFinish = 1; status = -7;
        CHECK(!d.completeUpdate()); CHECK(events == 0 && d.fieldBuffer_ == original);
        failFinish = 0; status = CL_COMPLETE;
        CHECK(!d.rollbackScientificStep()); CHECK(d.fieldBuffer_->value == 5 && d.canopyStorageBuffer_->value == 3);
        d.clear();
    }
    // Cancelling after in-place deposits cannot make the old field safe to
    // consume; rollback must restore the checkpoint before use or re-enqueue.
    {
        resetSink(); Dispatcher d(nullptr, nullptr); initialize(d); const auto original = d.fieldBuffer_;
        CHECK(d.beginScientificStepCheckpoint()); CHECK(d.enqueueUpdate(d.particlesBuffer_, 1, wind));
        CHECK(d.finishPendingWork()); CHECK(events == 0 && work.empty() && d.fieldBuffer_ == original && !d.canCommitKernel());
        CHECK(!d.enqueueUpdate(d.particlesBuffer_, 1, wind));
        std::vector<epi_sculpt::experiment_ground_wetness_gpu_abi::GroundWetnessCellGpu> cells;
        CHECK(threw([&] { d.readback(cells); }));
        CHECK(d.rollbackScientificStep()); CHECK(d.fieldBuffer_->value == 5 && d.canopyStorageBuffer_->value == 3);
        CHECK(d.enqueueUpdate(d.particlesBuffer_, 1, wind) && d.completeUpdate());
    }
    // Preparing a replacement kernel during work cannot implicitly complete or
    // publish that work, even when program loading would otherwise fail.
    {
        resetSink(); Dispatcher d(nullptr, nullptr); initialize(d); const auto original = d.fieldBuffer_;
        CHECK(d.canCommitKernel()); CHECK(d.enqueueUpdate(d.particlesBuffer_, 1, wind));
        CHECK(!d.canCommitKernel());
        CHECK(threw([&] { auto prepared = d.prepareKernel("unused"); (void)prepared; }));
        CHECK(sourceReads == 0 && waits == 0 && finishes == 0 && events == 1 && d.fieldBuffer_ == original);
        CHECK(d.completeUpdate() && d.canCommitKernel());
    }
    // Even if the queue cannot be drained, the destructor owns and releases its
    // event reference. The fake leaves the command queued without executing it.
    {
        resetSink();
        {
            Dispatcher d(nullptr, nullptr); initialize(d); CHECK(d.enqueueUpdate(d.particlesBuffer_, 1, wind));
            failFinish = 1; status = CL_RUNNING;
        }
        CHECK(events == 0 && eventReleases == 1 && !work.empty());
        work.clear(); failFinish = 0;
    }
    // Once a drain error or cancellation is latched, a later completion must
    // never publish the scratch field, even if the driver can drain it now.
    for (bool cancel : {false, true}) {
        resetSink(); Dispatcher d(nullptr, nullptr); initialize(d); const auto original = d.fieldBuffer_;
        CHECK(d.beginScientificStepCheckpoint()); CHECK(d.enqueueUpdate(d.particlesBuffer_, 1, wind));
        failFinish = 1; status = CL_RUNNING;
        if (cancel) CHECK(!d.finishPendingWork()); else CHECK(!d.completeUpdate());
        CHECK(events == 1 && d.fieldBuffer_ == original);
        failFinish = 0; status = CL_COMPLETE;
        CHECK(!d.completeUpdate()); CHECK(d.fieldBuffer_ == original && !d.canCommitKernel());
        CHECK(!d.rollbackScientificStep());
        CHECK(work.empty() && events == 0 && d.fieldBuffer_->value == 5 && d.canopyStorageBuffer_->value == 3);
        d.clear(); CHECK(d.canCommitKernel());
    }
    // With no checkpoint, draining cannot undo a full or partial update.
    for (bool partial : {false, true}) {
        resetSink(); Dispatcher d(nullptr, nullptr); initialize(d); const auto original = d.fieldBuffer_;
        if (partial) {
            failEnqueue = 2;
            CHECK(threw([&] { static_cast<void>(d.enqueueUpdate(d.particlesBuffer_, 1, wind)); }));
            failEnqueue = 0;
        } else CHECK(d.enqueueUpdate(d.particlesBuffer_, 1, wind));
        CHECK(!d.rollbackScientificStep()); CHECK(events == 0 && work.empty());
        CHECK(d.fieldBuffer_ == original && !d.canCommitKernel());
        CHECK(!d.enqueueUpdate(d.particlesBuffer_, 1, wind));
        std::vector<epi_sculpt::experiment_ground_wetness_gpu_abi::GroundWetnessCellGpu> cells;
        CHECK(threw([&] { d.readback(cells); }));
        d.clear(); CHECK(d.canCommitKernel() && d.fieldBuffer_->value == 0);
    }
    {
        resetSink(); Dispatcher d(nullptr, nullptr); initialize(d);
        CHECK(d.enqueueUpdate(d.particlesBuffer_, 1, wind)); CHECK(d.finishPendingWork());
        CHECK(!d.rollbackScientificStep() && !d.canCommitKernel()); d.clear();
    }
    // Reset and destruction settle outstanding work before releasing resources.
    {
        resetSink(); Dispatcher d(nullptr, nullptr); initialize(d); CHECK(d.enqueueUpdate(d.particlesBuffer_, 1, wind));
        d.clear(); CHECK(events == 0 && work.empty() && d.fieldBuffer_->value == 0);
    }
    {
        resetSink(); { Dispatcher d(nullptr, nullptr); initialize(d); CHECK(d.enqueueUpdate(d.particlesBuffer_, 1, wind)); }
        CHECK(events == 0 && work.empty() && !releasedWhileQueued && releases == 7);
    }
    std::cout << "ground wetness overlap and rollback checks passed\n";
}
