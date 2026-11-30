# Backport SDL a9469ec04f4170e8a99b3dee0bf2ccf4df227994 to the pinned SDL 3.4.10.
# Restore the copied-from image and buffer for command buffers recorded before the move.
set(vulkan_source "${DECOMP_DEPENDENCY_SOURCE_DIR}/src/gpu/vulkan/SDL_gpu_vulkan.c")
set(pristine_sha256 "c1bd7422338abac65a32290e9a235d3484716385eb6e0927f4d87adae0250a0c")
set(patched_sha256 "d50e7fb45ad2ed4dc1340e3efbe653baea17ed11c89e2790b8ff477ce0c50506")

if(NOT DECOMP_DEPENDENCY_SOURCE_DIR OR NOT EXISTS "${vulkan_source}")
  message(FATAL_ERROR "The pinned SDL 3.4.10 Vulkan source was not extracted")
endif()
file(SHA256 "${vulkan_source}" current_sha256)
if(current_sha256 STREQUAL patched_sha256)
  return()
endif()
if(NOT current_sha256 STREQUAL pristine_sha256)
  message(FATAL_ERROR "Unexpected SDL 3.4.10 Vulkan source SHA256: ${current_sha256}")
endif()

file(READ "${vulkan_source}" source)
string(REPLACE
  "                VULKAN_INTERNAL_TrackBuffer(commandBuffer, currentRegion->vulkanBuffer);"
  [=[                VULKAN_INTERNAL_BufferTransitionToDefaultUsage(
                    renderer,
                    commandBuffer,
                    VULKAN_BUFFER_USAGE_MODE_COPY_SOURCE,
                    currentRegion->vulkanBuffer);

                VULKAN_INTERNAL_TrackBuffer(commandBuffer, currentRegion->vulkanBuffer);]=]
  source "${source}")
string(REPLACE
  "            // re-point original container to new texture"
  [=[            VULKAN_INTERNAL_TextureTransitionToDefaultUsage(
                renderer,
                commandBuffer,
                VULKAN_TEXTURE_USAGE_MODE_COPY_SOURCE,
                currentRegion->vulkanTexture);

            // re-point original container to new texture]=]
  source "${source}")

string(RANDOM LENGTH 16 ALPHABET 0123456789abcdef temporary_suffix)
set(pending "${vulkan_source}.decomp-${temporary_suffix}")
# Keep the pinned archive's LF bytes on Windows as well as Unix.
file(CONFIGURE OUTPUT "${pending}" CONTENT "${source}" @ONLY NEWLINE_STYLE LF)
file(SHA256 "${pending}" result_sha256)
if(NOT result_sha256 STREQUAL patched_sha256)
  file(REMOVE "${pending}")
  message(FATAL_ERROR "SDL Vulkan defrag patch produced unexpected SHA256: ${result_sha256}")
endif()
file(RENAME "${pending}" "${vulkan_source}" RESULT rename_result)
if(NOT rename_result STREQUAL "0")
  file(REMOVE "${pending}")
  message(FATAL_ERROR "Could not write the verified SDL Vulkan defrag patch: ${rename_result}")
endif()
