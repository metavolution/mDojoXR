#include "SculptureProgramBinaryCache.h"
#include "SculptureKernelAssembler.h"
#include "SculptureCompactBuild.h"
#include <array>
#include <fstream>
#include <atomic>
#include <cstring>
#include <cstdlib>
#include <iostream>
#include <thread>
#include <stdexcept>
using namespace epi_sculpt;
#define CHECK(x) do { if (!(x)) { std::cerr << "failed " << __LINE__ << ": " #x "\n"; std::abort(); } } while(false)

// Link-time OpenCL doubles exercise the production cache helper without a GPU.
struct _cl_program { bool binary; };
static int live = 0, sourceCreates = 0;
static bool rejectBinary = false, failSourceBuild = false, failExtraction = false, failSourceCreate = false;
static std::function<void()> afterBinaryRead;
static const cl_device_id device = reinterpret_cast<cl_device_id>(std::uintptr_t{1});
static const std::array<std::uint8_t, 4> compiled{1,2,3,4};
extern "C" {
CL_API_ENTRY cl_int CL_API_CALL clGetDeviceInfo(cl_device_id, cl_device_info param, size_t n, void* out, size_t* size) {
#ifdef CL_DEVICE_UUID_KHR
    if (param == CL_DEVICE_UUID_KHR) return CL_INVALID_VALUE;
#else
    (void)param;
#endif
    constexpr char name[] = "fixture";
    if (size) *size = sizeof(name);
    if (out) { CHECK(n >= sizeof(name)); std::memcpy(out,name,sizeof(name)); }
    return CL_SUCCESS;
}
CL_API_ENTRY cl_program CL_API_CALL clCreateProgramWithBinary(cl_context, cl_uint, const cl_device_id*,
    const size_t*, const unsigned char**, cl_int* binaryStatus, cl_int* error) {
    if (afterBinaryRead) afterBinaryRead();
    *binaryStatus = rejectBinary ? CL_INVALID_BINARY : CL_SUCCESS; *error = CL_SUCCESS;
    ++live; return new _cl_program{true};
}
CL_API_ENTRY cl_program CL_API_CALL clCreateProgramWithSource(cl_context, cl_uint, const char**, const size_t*, cl_int* error) {
    ++sourceCreates; ++live; *error = failSourceCreate ? CL_INVALID_VALUE : CL_SUCCESS;
    return new _cl_program{false};
}
CL_API_ENTRY cl_int CL_API_CALL clBuildProgram(cl_program p, cl_uint, const cl_device_id*, const char*,
    void (CL_CALLBACK *)(cl_program, void*), void*) {
    return !p->binary && failSourceBuild ? CL_BUILD_PROGRAM_FAILURE : CL_SUCCESS;
}
CL_API_ENTRY cl_int CL_API_CALL clReleaseProgram(cl_program p) { --live; delete p; return CL_SUCCESS; }
CL_API_ENTRY cl_int CL_API_CALL clGetProgramInfo(cl_program, cl_program_info param, size_t, void* out, size_t*) {
    if (failExtraction) throw std::bad_alloc();
    switch(param) {
    case CL_PROGRAM_NUM_DEVICES: *static_cast<cl_uint*>(out)=1; break;
    case CL_PROGRAM_DEVICES: *static_cast<cl_device_id*>(out)=device; break;
    case CL_PROGRAM_BINARY_SIZES: *static_cast<size_t*>(out)=compiled.size(); break;
    case CL_PROGRAM_BINARIES: std::memcpy(*static_cast<unsigned char**>(out),compiled.data(),compiled.size()); break;
    default: return CL_INVALID_VALUE;
    }
    return CL_SUCCESS;
}
}
int main(int argc, char** argv) {
    CHECK(argc==2); const std::filesystem::path root(argv[1]);
    std::filesystem::create_directories(root);
    const auto headers = root / "include-tree";
    std::filesystem::create_directories(headers / "nested");
    const auto writeHeader = [](const auto& path, const char* text) {
        std::ofstream out(path); out << text; out.close(); CHECK(out.good());
    };
    writeHeader(headers / "nested/outer.clh", "#include \"leaf.clh\"\n");
    writeHeader(headers / "leaf.clh", "root-shadow\n");
    writeHeader(headers / "nested/leaf.clh", "nested-one\n");
    const std::string headerSource = "#include \"nested/outer.clh\"\n";
    const auto dependencies = SculptureProgramBinaryCache::resolveIncludedHeaders(headerSource, "", headers);
    CHECK(dependencies.size() == 2);
    CHECK(dependencies[1] == headers / "nested/leaf.clh");
    const auto fingerprint = SculptureProgramBinaryCache::computeSourceHash(headerSource, "", "", headers);
    writeHeader(headers / "leaf.clh", "changed-unused-shadow\n");
    CHECK(SculptureProgramBinaryCache::computeSourceHash(headerSource, "", "", headers) == fingerprint);
    writeHeader(headers / "nested/leaf.clh", "nested-two\n");
    CHECK(SculptureProgramBinaryCache::computeSourceHash(headerSource, "", "", headers) != fingerprint);
    const auto context = reinterpret_cast<cl_context>(std::uintptr_t{1});
    auto keyFor = [&](const std::string& source) {
        return ProgramBinaryKey{SculptureProgramBinaryCache::queryDeviceSignature(device).formatDescriptor(),
            "", "fixture", SculptureProgramBinaryCache::computeSourceHash(source)};
    };
    auto build = [&](const std::string& source, cl_int& result) {
        return SculptureProgramBinaryCache::buildOrLoadProgram(context,device,source,"","fixture",root,"",&result);
    };
    cl_int result=0;
    auto key=keyFor("cached");
    CHECK(SculptureProgramBinaryCache::saveBinaryToDisk(root,key,compiled));
    auto program=build("cached",result);
    CHECK(result==CL_SUCCESS && program && live==1 && sourceCreates==0); clReleaseProgram(program);
    rejectBinary=true; program=build("cached",result);
    CHECK(result==CL_SUCCESS && program && live==1 && sourceCreates==1); clReleaseProgram(program);
    // A later publisher replaces the bytes after our read; failed fallback must
    // not delete its valid publication by looking up the pathname again.
    const std::array<std::uint8_t,3> replacement{9,8,7};
    afterBinaryRead=[&] { CHECK(SculptureProgramBinaryCache::saveBinaryToDisk(root,key,replacement)); };
    failSourceBuild=true; program=build("cached",result);
    CHECK(result==CL_BUILD_PROGRAM_FAILURE && program && live==1); clReleaseProgram(program);
    CHECK(SculptureProgramBinaryCache::loadBinaryFromDisk(root,key)==std::vector<std::uint8_t>(replacement.begin(),replacement.end()));
    afterBinaryRead={}; rejectBinary=false; failSourceBuild=false;
    // Extraction exception must not discard a successful source program.
    std::filesystem::remove(keyFor("extract").resolvePath(root));
    failExtraction=true; program=build("extract",result);
    CHECK(result==CL_SUCCESS && program && live==1); clReleaseProgram(program); failExtraction=false;
    std::filesystem::remove(keyFor("create-error").resolvePath(root));
    failSourceCreate=true; program=build("create-error",result);
    CHECK(result==CL_INVALID_VALUE && !program && live==0); failSourceCreate=false;
    // Rename failure must clean only its scratch and leave the target intact.
    auto blocked=keyFor("blocked"); std::filesystem::create_directories(blocked.resolvePath(root));
    CHECK(!SculptureProgramBinaryCache::saveBinaryToDisk(root,blocked,compiled));
    CHECK(std::filesystem::is_directory(blocked.resolvePath(root)));
    // Successful source execution also survives an unusable publication target.
    program=build("blocked",result); CHECK(result==CL_SUCCESS && program && live==1); clReleaseProgram(program);
    // Warmup and reload use the same six-ID compact build description.
    const auto tree = root / "build-tree";
    std::filesystem::create_directories(tree / "components/color");
    SculptureProgramParams authored{};
    authored.colorEffect = ColorEffectType::DistanceHSV;
    authored.hueSpeed = 7.0f; authored.enable4D = true;
    SculptureProgramParams liveRequest{}; liveRequest.colorEffect = authored.colorEffect;
    const std::string compactSource = "#include \"leaf.clh\"\n__kernel void generate_sculpture() {}";
    writeHeader(tree / "leaf.clh", "// initial header\n");
    const auto warm = SculptureCompactBuild::describe(authored, tree);
    auto runtime = SculptureCompactBuild::describe(liveRequest, tree);
    CHECK(warm.prefix == runtime.prefix && warm.options == runtime.options);
    auto compactBuild = [&](const SculptureCompactBuild& description) {
        cl_int status = CL_SUCCESS;
        auto value = SculptureProgramBinaryCache::buildOrLoadProgram(context, device,
            compactSource, description.options, SculptureCompactBuild::kernelTag, root,
            description.prefix, &status, tree);
        CHECK(status == CL_SUCCESS && value); clReleaseProgram(value);
    };
    const int beforeWarm = sourceCreates;
    compactBuild(warm); CHECK(sourceCreates == beforeWarm + 1);
    compactBuild(runtime); CHECK(sourceCreates == beforeWarm + 1); // Disk binary hit.
    writeHeader(tree / "leaf.clh", "// edited header\n");
    compactBuild(runtime); CHECK(sourceCreates == beforeWarm + 2);
    writeHeader(tree / "components/color/distance_hsv.cl", "return rgb.zyx;\n");
    const auto strictWarm = SculptureCompactBuild::describe(authored, tree);
    runtime = SculptureCompactBuild::describe(liveRequest, tree);
    CHECK(strictWarm.prefix == runtime.prefix && strictWarm.options == runtime.options);
    CHECK(runtime.options.find("fast-relaxed") == std::string::npos);
    CHECK(warm.options.find("fast-relaxed") != std::string::npos);
    compactBuild(strictWarm); CHECK(sourceCreates == beforeWarm + 3);
    compactBuild(runtime); CHECK(sourceCreates == beforeWarm + 3);
    std::filesystem::remove(tree / "components/color/distance_hsv.cl");
    runtime = SculptureCompactBuild::describe(liveRequest, tree);
    CHECK(runtime.prefix == warm.prefix && runtime.options == warm.options);
    compactBuild(runtime); CHECK(sourceCreates == beforeWarm + 3);
    auto parallel=keyFor("parallel");
    CHECK(SculptureProgramBinaryCache::saveBinaryToDisk(root,parallel,compiled));
    std::atomic<bool> done{false};
    std::atomic<unsigned> readMisses{0};
    std::thread reader([&] {
        while(!done.load()) {
            const auto data=SculptureProgramBinaryCache::loadBinaryFromDisk(root,parallel);
            // This API is explicitly best-effort: transient IO failures are
            // cache misses, not execution failures. Any bytes returned must be
            // one complete publication, never a mixture or partial payload.
            if (data.empty()) { ++readMisses; continue; }
            CHECK(data==std::vector<std::uint8_t>(compiled.begin(),compiled.end()) || data==std::vector<std::uint8_t>(replacement.begin(),replacement.end()));
        }
    });
    std::array<std::thread,4> writers;
    for (std::size_t i=0;i<writers.size();++i) writers[i]=std::thread([&,i] {
        for(int j=0;j<10;++j) CHECK(SculptureProgramBinaryCache::saveBinaryToDisk(root,parallel,
            i%2 ? std::span<const std::uint8_t>(compiled) : std::span<const std::uint8_t>(replacement)));
    });
    for (auto& writer : writers) writer.join();
    done = true;
    reader.join();
    for(const auto& entry:std::filesystem::directory_iterator(root)) CHECK(!entry.path().filename().string().starts_with(".clbin-tmp-"));
    CHECK(live==0); std::cout << "OpenCL cache transaction checks passed; concurrent read misses=" << readMisses << "\n";
}
