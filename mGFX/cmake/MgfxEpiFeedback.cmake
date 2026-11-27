# Renderer-neutral canonical compute and a flat Vulkan consumer. Neither target
# depends on SculptureProgram, a scene/camera, or the flagship application.
# Included inside the existing epiC/backend integration gate, after OpenCL discovery.
include_guard(GLOBAL)
get_filename_component(_mgfx_feedback_root "${CMAKE_CURRENT_LIST_DIR}/../.." ABSOLUTE)
set(_mgfx_feedback_epi "${_mgfx_feedback_root}/epiC")

include("${CMAKE_CURRENT_LIST_DIR}/MgfxEpiFeedbackCompute.cmake")
mgfx_add_epi_feedback_compute("${_mgfx_feedback_epi}")
include("${CMAKE_CURRENT_LIST_DIR}/MgfxEpiFeedbackPresentation.cmake")
mgfx_add_epi_feedback_presentation("${_mgfx_feedback_epi}")

# The current epiC native frontends own a different runtime. Do not register
# the absent historical examples/06_vulkan_feedback launcher as a substitute.
