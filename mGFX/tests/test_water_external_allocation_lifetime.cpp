// Renderer-free check for the real WaterProducer allocation-owner contract.
#include "water/WaterFieldContract.h"

#include <iostream>
#include <memory>
#include <string_view>
#include <vector>

namespace {
using namespace epi_sculpt::water;

struct Allocation final : WaterExternalResourceOwner {
    explicit Allocation(std::vector<std::string_view>& events) : events(events) {}
    ~Allocation() { events.push_back("export released"); }
    std::vector<std::string_view>& events;
};

struct Producer final : WaterProducer {
    Producer(std::weak_ptr<Allocation> allocation, std::vector<std::string_view>& events)
        : allocation(std::move(allocation)), events(events) {}
    ~Producer() override {
        events.push_back(allocation.expired() ? "imports outlived export" : "imports released");
    }
    void advance(double) override {}
    void requestPublication() override {}
    std::optional<WaterPublication> pollPublication() override { return {}; }
    std::weak_ptr<Allocation> allocation;
    std::vector<std::string_view>& events;
};

bool check(bool negative) {
    std::vector<std::string_view> events;
    auto allocation=std::make_shared<Allocation>(events);
    auto bodyProducer=std::make_shared<Producer>(allocation,events);
    // Model the channel's independent copies of the producer and its backing.
    auto channelProducer=bodyProducer;
    auto channelAllocation=allocation;
    if (!bodyProducer->attachExternalAllocationOwner(allocation) ||
        bodyProducer->attachExternalAllocationOwner(allocation)) return false;
    allocation.reset();
    channelProducer.reset();
    channelAllocation.reset();
    if (negative) bodyProducer->releaseExternalAllocationOwner();
    bodyProducer.reset();
    return events==std::vector<std::string_view>{"imports released", "export released"};
}
}

int main(int argc, char** argv) {
    const bool negative=argc==2 && std::string_view(argv[1])=="--drop-owner-early";
    if (!check(negative)) {
        std::cerr << "external allocation released before producer imports\n";
        return 1;
    }
    return 0;
}
