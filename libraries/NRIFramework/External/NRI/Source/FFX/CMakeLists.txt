# Build just the FSR 3.1.4 upscaler and its Vulkan shader permutations.
find_program(FFX_GLSLANG_VALIDATOR glslangValidator REQUIRED)
set(FFX_API_BACKEND VK_X64)
set(FFX_FSR3UPSCALER ON)
set(CMAKE_CXX_STANDARD 20)
add_subdirectory("${ffx_SOURCE_DIR}/sdk" sdk EXCLUDE_FROM_ALL)

# Add the SDK's high-level upscaling provider to the Vulkan backend. NRI uses
# the same three FFX API entry points on both platforms.
set(api "${ffx_SOURCE_DIR}/ffx-api")
target_sources(ffx_backend_vk_x64 PRIVATE
    "${api}/src/backends.cpp"
    "${api}/src/ffx_provider_fsr3upscale.cpp"
    "${api}/src/validation.cpp"
    "${CMAKE_CURRENT_SOURCE_DIR}/Fsr3Provider.cpp")
target_compile_definitions(ffx_backend_vk_x64 PRIVATE FFX_BACKEND_VK)
target_include_directories(ffx_backend_vk_x64 PRIVATE "${api}/include" "${api}/src")
# The upstream provider uses placement new without including its declaration.
target_compile_options(ffx_backend_vk_x64 PRIVATE -include new)
target_link_options(ffx_backend_vk_x64 PRIVATE -Wl,-z,defs)
set_target_properties(ffx_backend_vk_x64 PROPERTIES
    OUTPUT_NAME duke_fsr3_vk
    LIBRARY_OUTPUT_DIRECTORY "$<TARGET_FILE_DIR:NRI>")
