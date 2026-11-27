#include "../../3dEpiSculpTMorph/SculptureCaptureIntegrity.h"
#include <cassert>
#include <filesystem>
#include <fstream>
#include <iostream>
using namespace epi_sculpt;
static std::string record(std::string_view role,std::string_view name,std::string_view data) {
    return "attachment="+std::string(role)+"|"+std::string(name)+"|"+std::to_string(data.size())+"|"+captureV2Hex(captureV2Hash(data))+"\n";
}
static void write(const std::filesystem::path& p,std::string_view data){std::ofstream f(p,std::ios::binary); f.write(data.data(),data.size()); assert(f.good());}
int main(int argc,char** argv) {
    assert(argc==2);
    assert(captureV2Hex(captureV2Hash("abc"))=="ba7816bf8f01cfea414140de5dae2223b00361a396177a9cb410ff61f20015ad");
    assert(captureV2Hex(captureV2Hash(""))=="e3b0c44298fc1c149afbf4c8996fb92427ae41e4649b934ca495991b7852b855");
    assert(captureV2Hex(captureV2Hash("abcdbcdecdefdefgefghfghighijhijkijkljklmklmnlmnomnopnopq"))=="248d6a61d20638b8e5c026930c3e6039a33ce45964ff2167f6ecedd419db06c1");
    assert(captureV2Hex(captureV2Hash(
        "abcdefghbcdefghicdefghijdefghijkefghijklfghijklmghijklmnhijklmno"
        "ijklmnopjklmnopqklmnopqrlmnopqrsmnopqrstnopqrstu"))==
        "cf5b16a778af8380036ce59e7b0492370b249b11e8f07a51afac45037afee9d1");
    const auto folder=std::filesystem::path(argv[1]); std::filesystem::create_directories(folder);
    write(folder/"gen1.png","pixels"); write(folder/"gen1.world","state");
    const auto prefix=std::string("format=epic-capture-bundle-v2\ncapture_generation=gen1\ncapture_width=1\ncapture_height=1\npng=gen1.png\nworld=gen1.world\nepimode=none\nvolmem=none\n");
    const auto docs=prefix+record("png","gen1.png","pixels")+record("world","gen1.world","state");
    auto document=parseCaptureV2(docs); assert(document && document->width==1 && document->height==1);
    assert(!parseCaptureV2(docs+"capture_width=1\n"));
    assert(!parseCaptureV2(docs+"capture_height=1\n"));
    for (const auto value : {"0", "-1", "1tail", "4294967296", "67108865"}) {
        auto invalid = docs;
        invalid.replace(invalid.find("capture_width=1"), 15, std::string("capture_width=")+value);
        assert(!parseCaptureV2(invalid));
    }
    auto missing = docs;
    missing.erase(missing.find("capture_height=1\n"), 17);
    assert(!parseCaptureV2(missing));
    auto retained=acquireCaptureV2(*document,folder); assert(retained && retained->get(CaptureV2Role::World)=="state");
    write(folder/"gen1.world","other"); assert(!acquireCaptureV2(*document,folder));
    assert(retained->get(CaptureV2Role::World)=="state");
    assert(!parseCaptureV2(docs+record("world","gen1.world","state")));
    assert(!parseCaptureV2(docs+"world=another.world\n"));
    assert(!parseCaptureV2(prefix+record("png","gen1.png","pixels")+record("world","../a.world","state")));
    assert(!parseCaptureV2(prefix+record("png","gen1.png","pixels")+record("world","gen1.png","state")));
    assert(!parseCaptureV2(docs+"capture_generation=gen2\n"));
    assert(!parseCaptureV2(docs+"volmem=elsewhere\n"));
    assert(!parseCaptureV2(prefix+record("png","gen1.png","pixels")));
    assert(!parseCaptureV2(prefix+record("png","gen1.png","pixels")+record("world","gen1.world","state")+"epimode=other.epimode\n"));
    std::filesystem::remove(folder/"gen1.png"); assert(!acquireCaptureV2(*document,folder));
    std::cout << "capture-v2 integrity PASS\n";
}
