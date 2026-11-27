#pragma once

#include "mgfx/vk/FrameLoop.h"
#include <vector>
#include <string>

namespace mgfx {

// IRenderPass provides a uniform interface for all rendering passes, allowing
// the Engine to abstract over different pass implementations, paving the way
// for a Dynamic Render Graph.
class IRenderPass {
public:
    virtual ~IRenderPass() = default;

    // Called once during Engine initialization or when the render graph is built.
    virtual void prepare() = 0;

    // Called during the frame loop. Records commands into fc.cmd.
    virtual void execute(const vk::FrameContext& fc) = 0;

    // Called during Engine shutdown or when the pass is removed.
    virtual void cleanup() = 0;

    // Called after Engine finishes all initializations to validate the pass state.
    virtual void validate(std::vector<std::string>& /*failures*/) const {}
};

} // namespace mgfx
