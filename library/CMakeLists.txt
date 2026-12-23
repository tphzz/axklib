cmake_minimum_required(VERSION 3.22.1...3.28)

# These sources use headers, not C++ modules.
set(CMAKE_CXX_SCAN_FOR_MODULES OFF)

include("${CMAKE_CURRENT_SOURCE_DIR}/cmake/AxkVcpkgDefaults.cmake")

if(CMAKE_SOURCE_DIR STREQUAL CMAKE_CURRENT_SOURCE_DIR)
  get_filename_component(AXK_REPOSITORY_ROOT "${CMAKE_CURRENT_SOURCE_DIR}/.." ABSOLUTE)
  option(AXK_BUILD_SHARED_SDK "Build the public axklib shared SDK" ON)
  option(BUILD_TESTING "Build the native axklib tests" ON)
  option(AXK_ENABLE_SANITIZERS "Enable address and undefined-behavior sanitizers" OFF)
  option(AXK_ENABLE_THREAD_SANITIZER "Enable the thread sanitizer" OFF)
  option(AXK_ENABLE_COVERAGE "Enable native source coverage instrumentation" OFF)
  option(AXK_BUILD_FUZZERS "Build libFuzzer parser targets" OFF)
  option(AXK_BUILD_BENCHMARKS "Build native workflow benchmark tools" OFF)
  option(AXK_WARNINGS_AS_ERRORS "Treat native project warnings as errors" ON)
  set(AXK_FUZZ_SMOKE_SECONDS 5 CACHE STRING "Per-target duration for fuzz smoke tests")
  set(AXK_SBOM_FILE "" CACHE FILEPATH "Optional SPDX JSON document to install")
  set(AXK_BUILD_CLI OFF CACHE BOOL "Build the native axklib CLI" FORCE)
  set(VCPKG_MANIFEST_DIR "${AXK_REPOSITORY_ROOT}")
  set(_axk_vcpkg_features)
  if(BUILD_TESTING)
    list(APPEND _axk_vcpkg_features tests)
  endif()
  set(VCPKG_MANIFEST_FEATURES "${_axk_vcpkg_features}" CACHE STRING
      "axklib library vcpkg manifest features" FORCE)
  unset(_axk_vcpkg_features)

  include("${CMAKE_CURRENT_SOURCE_DIR}/cmake/AxkProjectVersion.cmake")
  axk_derive_project_version("${AXK_REPOSITORY_ROOT}")

  project(
    axklib_library
    VERSION ${AXK_PROJECT_VERSION}
    DESCRIPTION "Yamaha A-series disk image and sampler object library"
    LANGUAGES CXX
  )
  include(CTest)
  include(GNUInstallDirs)
endif()

include(CMakePackageConfigHelpers)

if(NOT DEFINED AXK_REPOSITORY_ROOT)
  get_filename_component(AXK_REPOSITORY_ROOT "${CMAKE_CURRENT_SOURCE_DIR}/.." ABSOLUTE)
endif()

list(PREPEND CMAKE_MODULE_PATH "${CMAKE_CURRENT_SOURCE_DIR}/cmake")

include(cmake/AxkSanitizers.cmake)
include(cmake/AxkCoverage.cmake)
include(cmake/AxkWarnings.cmake)

set(AXK_BUILD_INFO_CPP "${CMAKE_CURRENT_BINARY_DIR}/generated/src/build_info.cpp")
set(AXK_PACKAGE_BASENAME_FILE "${CMAKE_BINARY_DIR}/package_basename.txt")
set(AXK_BUILD_INFO_MODULE "${CMAKE_CURRENT_SOURCE_DIR}/cmake/AxkGitBuildInfo.cmake")
set(AXK_PROJECT_VERSION_MODULE "${CMAKE_CURRENT_SOURCE_DIR}/cmake/AxkProjectVersion.cmake")
set(AXK_BUILD_INFO_GENERATOR "${CMAKE_CURRENT_SOURCE_DIR}/cmake/GenerateBuildInfo.cmake")
set(AXK_BUILD_INFO_TEMPLATE "${CMAKE_CURRENT_SOURCE_DIR}/cmake/build_info.cpp.in")
set(AXK_VERSION_METADATA_FILE "${CMAKE_BINARY_DIR}/version_metadata.json")
set(_axk_build_info_command
  "${CMAKE_COMMAND}"
  "-DAXK_VERSION_SOURCE_DIR=${AXK_REPOSITORY_ROOT}"
  "-DAXK_VERSION_PRODUCT_NAME=axklib"
  "-DAXK_VERSION_MODULE=${AXK_BUILD_INFO_MODULE}"
  "-DAXK_VERSION_PROJECT_MODULE=${AXK_PROJECT_VERSION_MODULE}"
  "-DAXK_VERSION_TEMPLATE=${AXK_BUILD_INFO_TEMPLATE}"
  "-DAXK_VERSION_OUTPUT_CPP=${AXK_BUILD_INFO_CPP}"
  "-DAXK_VERSION_OUTPUT_PACKAGE=${AXK_PACKAGE_BASENAME_FILE}"
  "-DAXK_VERSION_OUTPUT_METADATA=${AXK_VERSION_METADATA_FILE}"
  "-DAXK_VERSION_EXPECTED_SEMANTIC=${AXK_SEMANTIC_VERSION}"
  "-DAXK_VERSION_EXPECTED_PROJECT=${AXK_PROJECT_VERSION}"
  -P "${AXK_BUILD_INFO_GENERATOR}"
)
execute_process(COMMAND ${_axk_build_info_command} RESULT_VARIABLE _axk_build_info_result)
if(NOT _axk_build_info_result EQUAL 0)
  message(FATAL_ERROR "failed to generate axklib build metadata")
endif()
add_custom_target(
  axk_generate_build_info ALL
  COMMAND ${_axk_build_info_command}
  BYPRODUCTS "${AXK_BUILD_INFO_CPP}" "${AXK_PACKAGE_BASENAME_FILE}"
             "${AXK_VERSION_METADATA_FILE}"
  VERBATIM
)
unset(_axk_build_info_command)
unset(_axk_build_info_result)

configure_file(
  include/axklib/sdk/version.hpp.in
  "${CMAKE_CURRENT_BINARY_DIR}/generated/include/axklib/sdk/version.hpp"
  @ONLY
)

add_library(
  axk_core
  STATIC
  src/audio.cpp
  src/audio_export.cpp
  src/audio_export_wav_source.cpp
  src/audio_export_support.cpp
  src/audio_sfz_export.cpp
  src/wav_sampler_mapping.cpp
  src/wav_stream.cpp
  src/bytes.cpp
  src/catalog.cpp
  src/volume_capacity.cpp
  src/volume_capacity_replay.cpp
  src/volume_capacity_scan.cpp
  src/capacity_admission.cpp
  src/planned_package_capacity.cpp
  src/capacity_filesystem.cpp
  src/error.cpp
  src/effects.cpp
  src/export_paths.cpp
  src/file_publication.cpp
  src/io.cpp
  src/media.cpp
  src/media_a3k_archive.cpp
  src/media_catalog.cpp
  src/media_fat12.cpp
  src/media_ex5.cpp
  src/media_fat_disk.cpp
  src/media_fat12_catalog.cpp
  src/media_floppy_catalog.cpp
  src/media_floppy_set_reader.cpp
  src/media_floppy_assembly.cpp
  src/media_object_directory_set.cpp
  src/media_iso9660.cpp
  src/media_object_directory.cpp
  src/media_smpl_segments.cpp
  src/media_yamaha.cpp
  src/su700.cpp
  src/object.cpp
  src/prog_codec.cpp
  src/program_storage.cpp
  src/program_format_conversion.cpp
  src/program_conversion_parameters.cpp
        src/program_parameter_codec.cpp
        src/program_effect_parameter_codec.cpp
        src/program_assignment_parameter_codec.cpp
  src/package.cpp
  src/package_archive.cpp
  src/package_build.cpp
  src/floppy_import.cpp
  src/floppy_import_recovery.cpp
  src/package_import.cpp
  src/package_import_fat12.cpp
  src/package_import_iso9660.cpp
  src/package_import_opaque_sequences.cpp
  src/package_import_plan.cpp
  src/package_import_program_slots.cpp
  src/package_program_adjustment.cpp
  src/package_import_sfs.cpp
  src/package_import_program_links.cpp
  src/package_import_sfs_capacity.cpp
  src/package_import_support.cpp
  src/package_manifest.cpp
  src/package_object.cpp
  src/package_parse.cpp
  src/package_relocation.cpp
  src/package_support.cpp
  src/relationship.cpp
  src/relationship_policy.cpp
  src/report.cpp
  src/semantic.cpp
  src/semantic_analysis.cpp
  src/media_semantics.cpp
  src/sequence.cpp
  src/sequence_diagnostics.cpp
  src/sfs.cpp
  src/sfs_allocation.cpp
  src/sfs_container.cpp
  src/sfs_directory.cpp
  src/sfs_files_edit.cpp
  src/sfs_files_import.cpp
  src/sfs_files_preparation.cpp
  src/filesystem_preparation.cpp
  src/fat_files_edit.cpp
  src/fat_files_move.cpp
  src/fat_files_import.cpp
  src/fat_files_state.cpp
  src/fat_files_preparation.cpp
  src/sfs_files_publication.cpp
  src/sfs_files_state.cpp
  src/sfs_geometry.cpp
  src/sfs_layout.cpp
  src/sfs_repair.cpp
  src/system_file.cpp
  src/system_file_patch.cpp
  src/sample_parameter_decode.cpp
  src/sample_storage.cpp
  src/sample_bank_storage.cpp
  src/sample_parameter_rules.cpp
  src/sample_format_conversion.cpp
  src/sample_bank_format_conversion.cpp
  src/sample_parameter_codec.cpp
  src/sample_bank_overrides.cpp
  src/system_registered_program.cpp
  src/system_registered_sample.cpp
  src/system_recording.cpp
  src/system_global.cpp
  src/system_global_write.cpp
  src/system_remix.cpp
  src/system_favorites.cpp
  src/system_panel.cpp
  src/system_mlan.cpp
  src/system_midi.cpp
  src/system_disk.cpp
  src/system_playback.cpp
  src/system_recording_write.cpp
  src/system_recording_configuration_write.cpp
  src/system_file_preparation.cpp
  src/system_file_publication.cpp
  src/utf8.cpp
  src/version.cpp
  "${AXK_BUILD_INFO_CPP}"
)
add_library(axklib::core ALIAS axk_core)
add_dependencies(axk_core axk_generate_build_info)

target_compile_features(axk_core PUBLIC cxx_std_23)

if(AXK_BUILD_BENCHMARKS)
  add_executable(axk_workflow_benchmark benchmarks/workflow_benchmark.cpp)
  target_compile_features(axk_workflow_benchmark PRIVATE cxx_std_23)
  target_include_directories(axk_workflow_benchmark PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}/internal")
  target_link_libraries(axk_workflow_benchmark PRIVATE axklib::audio nlohmann_json::nlohmann_json)
  axk_set_project_warnings(axk_workflow_benchmark)

  add_executable(axk_media_inventory_benchmark benchmarks/media_inventory_benchmark.cpp)
  target_compile_features(axk_media_inventory_benchmark PRIVATE cxx_std_23)
  target_link_libraries(axk_media_inventory_benchmark PRIVATE axklib::core nlohmann_json::nlohmann_json)
  axk_set_project_warnings(axk_media_inventory_benchmark)
endif()
target_include_directories(
  axk_core
  PRIVATE
    "${CMAKE_CURRENT_SOURCE_DIR}/internal"
    "${CMAKE_CURRENT_BINARY_DIR}/generated/include"
  PUBLIC
    $<BUILD_INTERFACE:${CMAKE_CURRENT_SOURCE_DIR}/include>
    $<INSTALL_INTERFACE:${CMAKE_INSTALL_INCLUDEDIR}>
)
set_target_properties(
  axk_core
  PROPERTIES
    CXX_EXTENSIONS OFF
    EXPORT_NAME core
    POSITION_INDEPENDENT_CODE ON
    VISIBILITY_INLINES_HIDDEN ON
    CXX_VISIBILITY_PRESET hidden
)
axk_set_project_warnings(axk_core)
axk_enable_sanitizers(axk_core)
axk_enable_coverage(axk_core)
find_package(nlohmann_json CONFIG REQUIRED)
find_package(utf8cpp CONFIG REQUIRED)
target_link_libraries(axk_core PRIVATE nlohmann_json::nlohmann_json utf8::cpp)
if(WIN32)
  target_link_libraries(axk_core PRIVATE ntdll)
endif()

add_library(axk_native STATIC src/native/source.cpp src/native/document.cpp src/native/registry.cpp
                              src/filesystems/fat/view.cpp)
add_library(axklib::native ALIAS axk_native)
target_compile_features(axk_native PUBLIC cxx_std_23)
target_link_libraries(axk_native PUBLIC axklib::core)
set_target_properties(axk_native PROPERTIES CXX_EXTENSIONS OFF POSITION_INDEPENDENT_CODE ON
  VISIBILITY_INLINES_HIDDEN ON CXX_VISIBILITY_PRESET hidden)
axk_set_project_warnings(axk_native)
axk_enable_sanitizers(axk_native)
axk_enable_coverage(axk_native)

add_library(axk_format_a_series STATIC src/formats/a_series/document.cpp src/formats/a_series/floppy_companions.cpp
                                       src/formats/a_series/native_document.cpp)
add_library(axklib::format_a_series ALIAS axk_format_a_series)
target_compile_features(axk_format_a_series PUBLIC cxx_std_23)
target_include_directories(axk_format_a_series PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}/internal")
target_link_libraries(axk_format_a_series PUBLIC axklib::native)
set_target_properties(axk_format_a_series PROPERTIES CXX_EXTENSIONS OFF POSITION_INDEPENDENT_CODE ON
                      CXX_VISIBILITY_PRESET hidden VISIBILITY_INLINES_HIDDEN ON)
axk_set_project_warnings(axk_format_a_series)
axk_enable_sanitizers(axk_format_a_series)
axk_enable_coverage(axk_format_a_series)

add_library(axk_format_tx16w STATIC src/formats/typhoon/wave.cpp src/formats/typhoon/document.cpp
  src/formats/typhoon/companions.cpp src/formats/typhoon/instrument.cpp src/formats/tx16w/codec.cpp src/formats/tx16w/document.cpp
                                  src/formats/tx16w/relationships.cpp src/formats/tx16w/dependencies.cpp
                                  src/formats/tx16w/discovery.cpp src/formats/tx16w/wave_writer.cpp)
add_library(axklib::format_tx16w ALIAS axk_format_tx16w)
target_compile_features(axk_format_tx16w PUBLIC cxx_std_23)
target_include_directories(axk_format_tx16w PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}/internal")
target_link_libraries(axk_format_tx16w PUBLIC axklib::native)
set_target_properties(axk_format_tx16w PROPERTIES CXX_EXTENSIONS OFF POSITION_INDEPENDENT_CODE ON
                       VISIBILITY_INLINES_HIDDEN ON CXX_VISIBILITY_PRESET hidden)
axk_set_project_warnings(axk_format_tx16w)
axk_enable_sanitizers(axk_format_tx16w)
axk_enable_coverage(axk_format_tx16w)

add_library(axk_disk_inspection STATIC src/inspection/disk_inspection.cpp src/inspection/disk_files.cpp
  src/inspection/sfs_disk_sources.cpp)
add_library(axklib::disk_inspection ALIAS axk_disk_inspection)
target_compile_features(axk_disk_inspection PUBLIC cxx_std_23)
target_include_directories(axk_disk_inspection PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}/internal")
target_link_libraries(axk_disk_inspection PUBLIC axklib::native nlohmann_json::nlohmann_json PRIVATE axklib::format_tx16w axklib::format_a_series)
set_target_properties(axk_disk_inspection PROPERTIES CXX_EXTENSIONS OFF POSITION_INDEPENDENT_CODE ON
                      CXX_VISIBILITY_PRESET hidden VISIBILITY_INLINES_HIDDEN ON)
axk_set_project_warnings(axk_disk_inspection)
axk_enable_sanitizers(axk_disk_inspection)
axk_enable_coverage(axk_disk_inspection)

add_library(axk_conversion_tx16w_to_a_series STATIC src/conversion/tx16w_to_a_series/source.cpp
                                                  src/conversion/tx16w_to_a_series/document.cpp
                                                  src/conversion/tx16w_to_a_series/plan.cpp)
add_library(axklib::conversion_tx16w_to_a_series ALIAS axk_conversion_tx16w_to_a_series)
target_compile_features(axk_conversion_tx16w_to_a_series PUBLIC cxx_std_23)
target_link_libraries(axk_conversion_tx16w_to_a_series PUBLIC axklib::format_tx16w)
set_target_properties(axk_conversion_tx16w_to_a_series PROPERTIES CXX_EXTENSIONS OFF POSITION_INDEPENDENT_CODE ON
                       VISIBILITY_INLINES_HIDDEN ON CXX_VISIBILITY_PRESET hidden)
axk_set_project_warnings(axk_conversion_tx16w_to_a_series)
axk_enable_sanitizers(axk_conversion_tx16w_to_a_series)
axk_enable_coverage(axk_conversion_tx16w_to_a_series)

add_library(
  axk_audio
  STATIC
  adapters/audio_channels.cpp
  adapters/audio_decode_sndfile.cpp
  adapters/audio_import.cpp
  adapters/audio_resample_soxr.cpp
  adapters/pcm16_quantizer.cpp
  adapters/terminal_loop_resample.cpp
  adapters/wav_sampler_metadata.cpp
  src/alteration.cpp
  src/formats/a_series/authoring/prepare.cpp
  src/alteration_manifest.cpp
  src/alteration_manifest_json.cpp
  src/alteration_manifest_template.cpp
  src/alteration_manifest_program.cpp
  src/alteration_manifest_sample_bank.cpp
  src/alteration_manifest_placement.cpp
  src/alteration_manifest_sequence.cpp
  src/alteration_operation.cpp
    src/alteration_package_flat.cpp
    src/alteration_package_adjustment.cpp
    src/alteration_package_sfs.cpp
  src/alteration_program.cpp
  src/alteration_program_assignment.cpp
  src/alteration_sample_bank_assignment.cpp
  src/alteration_sample_bank_parameters.cpp
  src/alteration_sample_bank_overrides.cpp
  src/alteration_manifest_bank_overrides.cpp
  src/alteration_wave_data_parameters.cpp
  src/alteration_manifest_program_replacement.cpp
  src/alteration_program_replacement.cpp
  src/alteration_sample_retarget.cpp
  src/alteration_manifest_sample_retarget.cpp
  src/prog_assignment_replacement_codec.cpp
  src/wave_data_parameter_update.cpp
  src/alteration_extent_normalization.cpp
  src/alteration_publication.cpp
  src/alteration_placement.cpp
  src/alteration_sample.cpp
  src/alteration_sample_update.cpp
  src/alteration_sample_format.cpp
  src/alteration_program_format.cpp
  src/alteration_manifest_program_format.cpp
  src/alteration_manifest_sample_format.cpp
  src/alteration_sample_duplicate.cpp
  src/alteration_manifest_duplicate.cpp
  src/alteration_program_parameters.cpp
  src/alteration_manifest_program_parameters.cpp
  src/alteration_sequence.cpp
  src/alteration_support.cpp
  src/alteration_record_layout.cpp
  src/alteration_validation.cpp
  src/alteration_volume.cpp
  src/deletion.cpp
  src/deletion_contract.cpp
  src/deletion_manifest.cpp
  src/media_build.cpp
  src/media_bundle_hds.cpp
  src/media_conversion.cpp
  src/media_floppy_set.cpp
  src/media_floppy_archive.cpp
  src/volume_floppy_export.cpp
  src/media_iso9660_layout.cpp
  src/media_format_fat12.cpp
  src/filesystems/fat/floppy_writer.cpp
  src/media_write_fat12.cpp
  src/media_write_iso9660.cpp
  src/object_write_codec.cpp
  src/prog_write_codec.cpp
  src/sample_parameter_json.cpp
  src/sample_parameter_serialize.cpp
  src/program_parameter_json.cpp
  src/program_assignment_parameter_json.cpp
  src/program_spec_json.cpp
  src/sample_bank_parameter_update.cpp
  src/sfs_write_codec.cpp
  src/writer.cpp
  src/writer_image.cpp
  src/writer_sfs_initialization.cpp
  src/writer_manifest_template.cpp
  src/writer_profiles.cpp
)
add_library(axklib::audio ALIAS axk_audio)
target_compile_features(axk_audio PUBLIC cxx_std_23)
target_include_directories(
  axk_audio
  PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}/internal"
  PUBLIC
    $<BUILD_INTERFACE:${CMAKE_CURRENT_SOURCE_DIR}/include>
    $<INSTALL_INTERFACE:${CMAKE_INSTALL_INCLUDEDIR}>
)
set_target_properties(
  axk_audio
  PROPERTIES
    CXX_EXTENSIONS OFF
    EXPORT_NAME audio
    POSITION_INDEPENDENT_CODE ON
    VISIBILITY_INLINES_HIDDEN ON
    CXX_VISIBILITY_PRESET hidden
)
find_package(SndFile CONFIG REQUIRED)
find_package(SOXR REQUIRED)
find_package(FatFs CONFIG REQUIRED)
target_link_libraries(
  axk_audio
  PUBLIC axklib::core
  PRIVATE SndFile::sndfile SOXR::soxr FatFs::FatFs
)
if(WIN32)
  target_compile_definitions(axk_audio PRIVATE NOMINMAX)
endif()
axk_set_project_warnings(axk_audio)
axk_enable_sanitizers(axk_audio)
axk_enable_coverage(axk_audio)

add_library(axk_conversion STATIC src/conversion/plan.cpp src/conversion/image_set.cpp src/conversion/image_set_publication.cpp)
if(WIN32)
  target_compile_definitions(axk_conversion PRIVATE NOMINMAX)
endif()
add_library(axklib::conversion ALIAS axk_conversion)
target_compile_features(axk_conversion PUBLIC cxx_std_23)
target_include_directories(axk_conversion PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}/internal")
target_link_libraries(axk_conversion PUBLIC axklib::native nlohmann_json::nlohmann_json)
set_target_properties(axk_conversion PROPERTIES CXX_EXTENSIONS OFF POSITION_INDEPENDENT_CODE ON
                       VISIBILITY_INLINES_HIDDEN ON CXX_VISIBILITY_PRESET hidden)
axk_set_project_warnings(axk_conversion)
axk_enable_sanitizers(axk_conversion)
axk_enable_coverage(axk_conversion)

add_library(axk_profile_tx16w_to_a_series STATIC src/conversion/tx16w_to_a_series/profile.cpp
  src/conversion/a_series_destination.cpp src/conversion/typhoon_to_a_series.cpp src/conversion/typhoon_instruments.cpp
                                                 src/conversion/tx16w_to_a_series/selection.cpp)
add_library(axklib::profile_tx16w_to_a_series ALIAS axk_profile_tx16w_to_a_series)
target_compile_features(axk_profile_tx16w_to_a_series PUBLIC cxx_std_23)
target_include_directories(axk_profile_tx16w_to_a_series PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}/internal")
target_link_libraries(axk_profile_tx16w_to_a_series PUBLIC axklib::conversion axklib::conversion_tx16w_to_a_series PRIVATE axklib::audio)
set_target_properties(axk_profile_tx16w_to_a_series PROPERTIES CXX_EXTENSIONS OFF POSITION_INDEPENDENT_CODE ON
  CXX_VISIBILITY_PRESET hidden VISIBILITY_INLINES_HIDDEN ON)
axk_set_project_warnings(axk_profile_tx16w_to_a_series)
axk_enable_sanitizers(axk_profile_tx16w_to_a_series)
axk_enable_coverage(axk_profile_tx16w_to_a_series)

add_library(axk_wave_reader_a_series STATIC src/conversion/a_series/wave_reader.cpp)
add_library(axklib::wave_reader_a_series ALIAS axk_wave_reader_a_series)
target_link_libraries(axk_wave_reader_a_series PUBLIC axklib::conversion PRIVATE axklib::format_a_series axklib::audio)
add_library(axk_wave_writer_tx16w STATIC src/conversion/tx16w/wave_mapping.cpp src/conversion/tx16w/wave_disk_writer.cpp)
add_library(axklib::wave_writer_tx16w ALIAS axk_wave_writer_tx16w)
target_link_libraries(axk_wave_writer_tx16w PUBLIC axklib::conversion PRIVATE axklib::format_tx16w axklib::audio)
foreach(target IN ITEMS axk_wave_reader_a_series axk_wave_writer_tx16w)
  target_include_directories(${target} PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}/internal")
  set_target_properties(${target} PROPERTIES CXX_EXTENSIONS OFF POSITION_INDEPENDENT_CODE ON
    CXX_VISIBILITY_PRESET hidden VISIBILITY_INLINES_HIDDEN ON)
  axk_set_project_warnings(${target})
  axk_enable_sanitizers(${target})
  axk_enable_coverage(${target})
endforeach()

add_library(axk_conversion_profiles STATIC src/conversion/builtin_profiles.cpp)
add_library(axklib::conversion_profiles ALIAS axk_conversion_profiles)
target_link_libraries(axk_conversion_profiles PUBLIC axklib::conversion PRIVATE axklib::profile_tx16w_to_a_series
  axklib::wave_reader_a_series axklib::wave_writer_tx16w)
set_target_properties(axk_conversion_profiles PROPERTIES CXX_EXTENSIONS OFF POSITION_INDEPENDENT_CODE ON
  CXX_VISIBILITY_PRESET hidden VISIBILITY_INLINES_HIDDEN ON)
axk_set_project_warnings(axk_conversion_profiles)
axk_enable_sanitizers(axk_conversion_profiles)
axk_enable_coverage(axk_conversion_profiles)

add_library(axk_conversion_files STATIC src/conversion/file_sources.cpp src/conversion/file_plan.cpp)
add_library(axklib::conversion_files ALIAS axk_conversion_files)
target_compile_features(axk_conversion_files PUBLIC cxx_std_23)
target_include_directories(axk_conversion_files PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}/internal")
target_link_libraries(axk_conversion_files PUBLIC axklib::conversion_profiles PRIVATE axklib::disk_inspection axklib::format_tx16w axklib::audio)
set_target_properties(axk_conversion_files PROPERTIES CXX_EXTENSIONS OFF POSITION_INDEPENDENT_CODE ON
  CXX_VISIBILITY_PRESET hidden VISIBILITY_INLINES_HIDDEN ON)
axk_set_project_warnings(axk_conversion_files)
axk_enable_sanitizers(axk_conversion_files)
axk_enable_coverage(axk_conversion_files)

include(cmake/AxkHeaderSelfContainment.cmake)
file(GLOB_RECURSE AXK_LIBRARY_PUBLIC_HEADERS CONFIGURE_DEPENDS
     "${CMAKE_CURRENT_SOURCE_DIR}/include/axklib/*.hpp")
axk_add_header_self_containment_target(
  axk_library_header_self_containment
  CXX_STANDARD 23
  HEADERS ${AXK_LIBRARY_PUBLIC_HEADERS}
  INCLUDE_DIRECTORIES
    "${CMAKE_CURRENT_SOURCE_DIR}/include"
    "${CMAKE_CURRENT_BINARY_DIR}/generated/include"
  LINK_LIBRARIES axklib::audio axklib::conversion
)

if(AXK_BUILD_SHARED_SDK)
  add_library(
    axklib_shared SHARED
    src/sdk.cpp
    src/sdk_image.cpp
    src/sdk_package.cpp
    src/sdk_conversion.cpp
    src/sdk_source_set.cpp
    src/sdk_writer.cpp
  )
  add_library(axklib::axklib ALIAS axklib_shared)
  target_compile_features(axklib_shared PRIVATE cxx_std_23)
  target_compile_definitions(axklib_shared PRIVATE AXK_SDK_EXPORTS)
  target_include_directories(
    axklib_shared
    PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}/internal"
    PUBLIC
      $<BUILD_INTERFACE:${CMAKE_CURRENT_SOURCE_DIR}/include>
      $<BUILD_INTERFACE:${CMAKE_CURRENT_BINARY_DIR}/generated/include>
      $<INSTALL_INTERFACE:${CMAKE_INSTALL_INCLUDEDIR}>
  )
  target_link_libraries(axklib_shared PRIVATE axklib::audio axklib::format_a_series axklib::conversion_files axklib::disk_inspection)
  if(NOT AXK_BUILD_DEVICES)
    target_sources(axklib_shared PRIVATE src/sdk_devices_stub.cpp)
  endif()
  if(APPLE)
    set(_axk_macos_exports "${CMAKE_CURRENT_BINARY_DIR}/axklib-macos-exports.txt")
    file(WRITE "${_axk_macos_exports}" "__Z*3axk*\n")
    target_link_options(axklib_shared PRIVATE
      "LINKER:-exported_symbols_list,${_axk_macos_exports}")
  elseif(UNIX)
    # Static codec archives are implementation details. Localize their global
    # symbols while retaining AXK_SDK_API facade symbols from sdk.cpp.
    target_link_options(axklib_shared PRIVATE "LINKER:--exclude-libs,ALL")
  endif()
  set_target_properties(
    axklib_shared
    PROPERTIES
      CXX_EXTENSIONS OFF
      EXPORT_NAME axklib
      OUTPUT_NAME axklib
      VERSION ${PROJECT_VERSION}
      SOVERSION ${PROJECT_VERSION_MAJOR}
      CXX_VISIBILITY_PRESET hidden
      VISIBILITY_INLINES_HIDDEN ON
  )
  axk_set_project_warnings(axklib_shared)
  axk_enable_sanitizers(axklib_shared)
  axk_enable_coverage(axklib_shared)

  # This is a compile contract rather than a runtime test. Keep it available
  # when BUILD_TESTING is off so cross-compiled release jobs still prove that
  # every installed SDK header is consumable as C++17.
  add_library(axk_sdk_header_tests OBJECT
    tests/sdk_header_test.cpp
    tests/sdk_devices_header_test.cpp
    tests/sdk_result_header_test.cpp
    tests/sdk_export_header_test.cpp
    tests/sdk_build_info_header_test.cpp
    tests/sdk_version_header_test.cpp
    tests/sdk_conversion_header_test.cpp
    tests/sdk_source_set_header_test.cpp
  )
  target_compile_features(axk_sdk_header_tests PRIVATE cxx_std_17)
  target_include_directories(axk_sdk_header_tests PRIVATE
    "${CMAKE_CURRENT_SOURCE_DIR}/include"
    "${CMAKE_CURRENT_BINARY_DIR}/generated/include"
  )
  set_target_properties(axk_sdk_header_tests PROPERTIES CXX_EXTENSIONS OFF)
  axk_set_project_warnings(axk_sdk_header_tests)
endif()

if(AXK_BUILD_FUZZERS)
  if(NOT CMAKE_CXX_COMPILER_ID MATCHES "Clang")
    message(FATAL_ERROR "AXK_BUILD_FUZZERS requires a Clang compiler with libFuzzer")
  endif()
  function(axk_add_fuzzer name source)
    set(options CORE_ONLY)
    cmake_parse_arguments(AXK_FUZZ "${options}" "" "" ${ARGN})
    add_executable(axk_${name}_fuzz fuzz/${source})
    set_property(GLOBAL APPEND PROPERTY AXK_FUZZ_TARGETS axk_${name}_fuzz)
    target_compile_features(axk_${name}_fuzz PRIVATE cxx_std_23)
    if(AXK_FUZZ_CORE_ONLY)
      target_link_libraries(axk_${name}_fuzz PRIVATE axklib::core)
    else()
      target_link_libraries(axk_${name}_fuzz PRIVATE axklib::audio)
    endif()
    target_compile_options(axk_${name}_fuzz PRIVATE -fsanitize=fuzzer,address,undefined)
    target_link_options(axk_${name}_fuzz PRIVATE -fsanitize=fuzzer,address,undefined)
    axk_set_project_warnings(axk_${name}_fuzz)
  endfunction()

  add_executable(axk_sfs_seed_builder fuzz/sfs_seed_builder.cpp)
  target_compile_features(axk_sfs_seed_builder PRIVATE cxx_std_23)
  target_link_libraries(axk_sfs_seed_builder PRIVATE axklib::audio)
  axk_set_project_warnings(axk_sfs_seed_builder)

  add_executable(axk_a3k_seed_builder fuzz/a3k_seed_builder.cpp)
  target_compile_features(axk_a3k_seed_builder PRIVATE cxx_std_23)
  axk_set_project_warnings(axk_a3k_seed_builder)

  axk_add_fuzzer(bytes bytes_fuzz.cpp)
  axk_add_fuzzer(a3k_archive a3k_archive_fuzz.cpp CORE_ONLY)
  axk_add_fuzzer(sfs_image sfs_image_fuzz.cpp)
  axk_add_fuzzer(object_header object_header_fuzz.cpp)
  foreach(object_type smpl sbnk sbac prog sequ prf3)
    string(TOUPPER "${object_type}" object_type_tag)
    axk_add_fuzzer(object_${object_type} typed_object_fuzz.cpp)
    target_compile_definitions(
      axk_object_${object_type}_fuzz PRIVATE AXK_FUZZ_OBJECT_TYPE="${object_type_tag}"
    )
  endforeach()
  axk_add_fuzzer(fat_record media_record_fuzz.cpp)
  target_compile_definitions(axk_fat_record_fuzz PRIVATE AXK_FUZZ_MEDIA_KIND=0)
  axk_add_fuzzer(fat_image fat_image_fuzz.cpp)
  axk_add_fuzzer(iso_record media_record_fuzz.cpp)
  target_compile_definitions(axk_iso_record_fuzz PRIVATE AXK_FUZZ_MEDIA_KIND=1)
  axk_add_fuzzer(build_manifest manifest_parser_fuzz.cpp)
  target_compile_definitions(axk_build_manifest_fuzz PRIVATE AXK_FUZZ_MANIFEST_KIND=0)
  axk_add_fuzzer(transaction manifest_parser_fuzz.cpp)
  target_compile_definitions(axk_transaction_fuzz PRIVATE AXK_FUZZ_MANIFEST_KIND=1)
  axk_add_fuzzer(package_archive package_archive_fuzz.cpp)

  add_custom_target(fuzz-local)
  get_property(fuzz_targets GLOBAL PROPERTY AXK_FUZZ_TARGETS)
  foreach(target IN LISTS fuzz_targets)
    string(REGEX REPLACE "^axk_(.*)_fuzz$" "\\1" corpus_name "${target}")
    set(working_corpus "${CMAKE_BINARY_DIR}/fuzz-corpus/${corpus_name}")
    set(seed_command)
    if(corpus_name STREQUAL "sfs_image")
      list(APPEND seed_command
           COMMAND "$<TARGET_FILE:axk_sfs_seed_builder>" "${working_corpus}/valid_minimal.hds")
    elseif(corpus_name STREQUAL "a3k_archive")
      list(APPEND seed_command
           COMMAND "$<TARGET_FILE:axk_a3k_seed_builder>" "${working_corpus}/valid_minimal.a3k")
    endif()
    add_custom_command(
      TARGET fuzz-local
      POST_BUILD
      COMMAND "${CMAKE_COMMAND}" -E rm -rf "${working_corpus}"
      COMMAND "${CMAKE_COMMAND}" -E copy_directory
              "${CMAKE_CURRENT_SOURCE_DIR}/fuzz/corpus/${corpus_name}" "${working_corpus}"
      ${seed_command}
      COMMAND "$<TARGET_FILE:${target}>" "${working_corpus}"
              "-max_total_time=${AXK_FUZZ_SMOKE_SECONDS}" -timeout=5 -rss_limit_mb=2048
              -max_len=4194304 -print_final_stats=1
      VERBATIM
    )
    add_dependencies(fuzz-local ${target})
  endforeach()
  add_dependencies(fuzz-local axk_sfs_seed_builder axk_a3k_seed_builder)
endif()

if(BUILD_TESTING)
  add_test(
    NAME Version.GitMetadata
    COMMAND
      "${CMAKE_COMMAND}"
      "-DAXK_BUILD_INFO_MODULE=${AXK_BUILD_INFO_MODULE}"
      "-DAXK_TEST_ROOT=${CMAKE_CURRENT_BINARY_DIR}/git-build-info-test"
      -P "${CMAKE_CURRENT_SOURCE_DIR}/cmake/TestGitBuildInfo.cmake"
  )
  add_test(
    NAME Version.GeneratedMetadata
    COMMAND
      "${CMAKE_COMMAND}"
      "-DAXK_BUILD_INFO_GENERATOR=${AXK_BUILD_INFO_GENERATOR}"
      "-DAXK_BUILD_INFO_MODULE=${AXK_BUILD_INFO_MODULE}"
      "-DAXK_BUILD_INFO_TEMPLATE=${AXK_BUILD_INFO_TEMPLATE}"
      "-DAXK_PROJECT_VERSION_MODULE=${AXK_PROJECT_VERSION_MODULE}"
      "-DAXK_TEST_ROOT=${CMAKE_CURRENT_BINARY_DIR}/generated-build-info-test"
      -P "${CMAKE_CURRENT_SOURCE_DIR}/cmake/TestBuildInfoGeneration.cmake"
  )
  add_test(
    NAME Version.ProjectVersion
    COMMAND
      "${CMAKE_COMMAND}"
      "-DAXK_PROJECT_VERSION_MODULE=${CMAKE_CURRENT_SOURCE_DIR}/cmake/AxkProjectVersion.cmake"
      "-DAXK_TEST_ROOT=${CMAKE_CURRENT_BINARY_DIR}/project-version-test"
      -P "${CMAKE_CURRENT_SOURCE_DIR}/cmake/TestProjectVersion.cmake"
  )
  file(READ "${CMAKE_CURRENT_SOURCE_DIR}/tests/contracts/baseline.json" _axk_contract_baseline)
  string(JSON _axk_fixture_count LENGTH "${_axk_contract_baseline}" fixtures)
  math(EXPR _axk_fixture_last "${_axk_fixture_count} - 1")
  foreach(index RANGE 0 ${_axk_fixture_last})
    string(JSON _axk_fixture_path GET "${_axk_contract_baseline}" fixtures ${index} path)
    string(JSON _axk_fixture_digest GET "${_axk_contract_baseline}" fixtures ${index} sha256)
    file(SHA256 "${AXK_REPOSITORY_ROOT}/${_axk_fixture_path}" _axk_fixture_actual)
    if(NOT _axk_fixture_actual STREQUAL _axk_fixture_digest AND
       _axk_fixture_path MATCHES "\\.json$")
      # Git attributes pin these files to LF, but an existing Windows checkout
      # can retain CRLF worktree bytes after the attribute is introduced.
      file(READ "${AXK_REPOSITORY_ROOT}/${_axk_fixture_path}" _axk_fixture_text)
      string(REPLACE "\r\n" "\n" _axk_fixture_text "${_axk_fixture_text}")
      string(SHA256 _axk_fixture_actual "${_axk_fixture_text}")
      unset(_axk_fixture_text)
    endif()
    if(NOT _axk_fixture_actual STREQUAL _axk_fixture_digest)
      message(FATAL_ERROR
        "native contract fixture digest mismatch for ${_axk_fixture_path}: "
        "expected ${_axk_fixture_digest}, found ${_axk_fixture_actual}")
    endif()
  endforeach()
  unset(_axk_contract_baseline)
  unset(_axk_fixture_count)
  unset(_axk_fixture_last)
  unset(_axk_fixture_path)
  unset(_axk_fixture_digest)
  unset(_axk_fixture_actual)
  find_package(GTest CONFIG REQUIRED)
  find_package(nlohmann_json CONFIG REQUIRED)
  include(GoogleTest)
  add_library(axk_test_support INTERFACE)
  target_link_libraries(axk_test_support INTERFACE nlohmann_json::nlohmann_json)
  target_compile_definitions(
    axk_test_support
    INTERFACE AXK_SOURCE_ROOT="${AXK_REPOSITORY_ROOT}"
  )
  add_executable(
    axk_core_tests
    tests/bytes_test.cpp
    tests/alteration_test.cpp
    tests/alteration_record_resize_test.cpp
    tests/program_parameter_alteration_test.cpp
    tests/audio_import_test.cpp
    tests/audio_import_contract_test.cpp
    tests/audio_test.cpp
    tests/wav_stream_test.cpp
    tests/audio_export_wav_source_test.cpp
    tests/audio_export_test.cpp
    tests/catalog_test.cpp
  tests/volume_capacity_test.cpp
  tests/volume_capacity_scan_test.cpp
    tests/deletion_test.cpp
    tests/effects_test.cpp
    tests/file_publication_test.cpp
    tests/formatted_floppy_test.cpp
    tests/io_test.cpp
    tests/hardening_test.cpp
    tests/media_a3k_archive_test.cpp
    tests/media_fat12_test.cpp
    tests/fat_floppy_writer_test.cpp
    tests/media_object_directory_set_test.cpp
    tests/su700_test.cpp
    tests/media_ex5_test.cpp
    tests/media_ex5_capacity_test.cpp
    tests/media_iso9660_test.cpp
    tests/media_semantics_test.cpp
    tests/media_conversion_test.cpp
    tests/media_floppy_catalog_test.cpp
    tests/floppy_companions_test.cpp
    tests/media_yamaha_test.cpp
    tests/object_test.cpp
    tests/prog_codec_test.cpp
    tests/program_format_conversion_test.cpp
    tests/program_format_alteration_test.cpp
    tests/program_parameters_test.cpp
    tests/program_effect_parameters_test.cpp
    tests/program_assignment_parameters_test.cpp
    tests/program_parameter_json_test.cpp
    tests/program_parameter_bounds_test.cpp
    tests/package_archive_test.cpp
    tests/package_program_slot_test.cpp
        tests/package_program_links_test.cpp
        tests/package_program_source_load_test.cpp
    tests/program_bitmap_integrity_test.cpp
    tests/package_test.cpp
    tests/package_graph_test.cpp
    tests/floppy_import_test.cpp
    tests/floppy_import_recovery_test.cpp
    tests/report_test.cpp
    tests/sequence_test.cpp
    tests/sfs_test.cpp
    tests/sfs_files_test.cpp
    tests/fat_files_test.cpp
    tests/sfs_geometry_test.cpp
    tests/sfs_write_codec_test.cpp
    tests/system_file_test.cpp
    tests/system_recording_test.cpp
    tests/system_global_test.cpp
    tests/system_global_write_test.cpp
    tests/system_favorites_test.cpp
    tests/system_panel_test.cpp
    tests/system_mlan_test.cpp
    tests/system_midi_test.cpp
    tests/system_disk_test.cpp
    tests/system_playback_test.cpp
    tests/system_remix_write_test.cpp
    tests/system_recording_write_test.cpp
    tests/system_registered_program_write_test.cpp
    tests/system_registered_sample_write_test.cpp
    tests/system_file_write_test.cpp
    tests/sample_parameter_decode_test.cpp
        tests/utf8_test.cpp
    tests/native_contract_test.cpp
    tests/version_test.cpp
    tests/writer_test.cpp
    tests/hds_initialization_test.cpp
    tests/hds_capacity_test.cpp
    tests/partition_name_test.cpp
    tests/fresh_object_graph_test.cpp
    tests/sample_bank_parameter_alteration_test.cpp
    tests/sample_parameter_edit_validation_test.cpp
    tests/sample_layout_upgrade_test.cpp
    tests/sample_bank_format_conversion_test.cpp
    tests/sample_bank_overrides_test.cpp
    tests/wave_data_parameter_alteration_test.cpp
    tests/program_assignment_replacement_test.cpp
    tests/sample_playback_window_test.cpp
    tests/sample_duplicate_test.cpp
    tests/sample_wave_data_retarget_test.cpp
    tests/sample_bank_member_growth_test.cpp
    tests/smpl_writer_test.cpp
    tests/sample_eq_test.cpp
  )
  target_compile_features(axk_core_tests PRIVATE cxx_std_23)
  target_compile_definitions(
    axk_core_tests
    PRIVATE AXK_TEST_EXPECTED_SEMANTIC_VERSION="${AXK_SEMANTIC_VERSION}"
  )
  target_include_directories(
    axk_core_tests
    PRIVATE
      "${CMAKE_CURRENT_SOURCE_DIR}/adapters"
      "${CMAKE_CURRENT_SOURCE_DIR}/fuzz"
      "${CMAKE_CURRENT_SOURCE_DIR}/internal"
  )
  target_link_libraries(
    axk_core_tests
    PRIVATE axklib::audio axklib::format_a_series axk_test_support GTest::gtest_main SndFile::sndfile
  )
  if(WIN32)
    target_compile_definitions(axk_core_tests PRIVATE NOMINMAX _WIN32_WINNT=0x0A00)
  endif()
  if(UNIX)
    find_program(AXK_TEST_ISOINFO NAMES isoinfo)
    find_program(AXK_TEST_XORRISO NAMES xorriso)
    if(AXK_TEST_ISOINFO)
      target_compile_definitions(axk_core_tests PRIVATE AXK_TEST_ISOINFO="${AXK_TEST_ISOINFO}")
    endif()
    if(AXK_TEST_XORRISO)
      target_compile_definitions(axk_core_tests PRIVATE AXK_TEST_XORRISO="${AXK_TEST_XORRISO}")
    endif()
  endif()
  if(AXK_BUILD_SHARED_SDK)
    target_sources(axk_core_tests PRIVATE tests/sdk_test.cpp tests/sdk_validation_test.cpp)
    target_link_libraries(axk_core_tests PRIVATE axklib::axklib)
  endif()
  axk_set_project_warnings(axk_core_tests)
  axk_enable_sanitizers(axk_core_tests)
  axk_enable_coverage(axk_core_tests)
  gtest_discover_tests(axk_core_tests DISCOVERY_TIMEOUT 30)
  add_executable(axk_conversion_tests tests/tx16w_test.cpp tests/tx16w_wave_writer_test.cpp tests/conversion/plan_test.cpp tests/conversion/tx16w_document_test.cpp tests/conversion/file_plan_test.cpp tests/conversion/tx16w_wave_mapping_test.cpp tests/conversion/tx16w_timbre_mapping_test.cpp tests/conversion/tx16w_piano_touch_test.cpp tests/conversion/tx16w_stereo_octave_test.cpp)
  target_include_directories(axk_conversion_tests PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}/internal")
  target_link_libraries(axk_conversion_tests PRIVATE axklib::profile_tx16w_to_a_series axklib::conversion_files axklib::audio GTest::gtest_main)
  if(TARGET axklib::axklib)
    target_link_libraries(axk_conversion_tests PRIVATE axklib::axklib)
    target_compile_definitions(axk_conversion_tests PRIVATE AXK_TEST_SHARED_SDK=1)
    if(WIN32)
      add_custom_command(TARGET axk_conversion_tests POST_BUILD
        COMMAND "${CMAKE_COMMAND}" -E copy -t "$<TARGET_FILE_DIR:axk_conversion_tests>" "$<TARGET_RUNTIME_DLLS:axk_conversion_tests>"
        COMMAND_EXPAND_LISTS)
    endif()
  endif()
  axk_set_project_warnings(axk_conversion_tests)
  axk_enable_sanitizers(axk_conversion_tests)
  axk_enable_coverage(axk_conversion_tests)
  gtest_discover_tests(axk_conversion_tests DISCOVERY_TIMEOUT 30)
  add_executable(axk_core_reader_tests tests/core_reader_test.cpp)
  target_link_libraries(axk_core_reader_tests PRIVATE axklib::core GTest::gtest_main)
  axk_set_project_warnings(axk_core_reader_tests)
  axk_enable_sanitizers(axk_core_reader_tests)
  axk_enable_coverage(axk_core_reader_tests)
  gtest_discover_tests(axk_core_reader_tests DISCOVERY_TIMEOUT 30)
  add_executable(axk_native_tests tests/native/source_test.cpp tests/native/registry_test.cpp tests/native/disk_inspection_test.cpp
                                 tests/native/a_series_document_test.cpp
                                 tests/native/tx16w_document_test.cpp tests/native/tx16w_performance_test.cpp
                                 tests/typhoon_wave_test.cpp tests/native/typhoon_document_test.cpp)
  target_compile_features(axk_native_tests PRIVATE cxx_std_23)
  target_link_libraries(axk_native_tests PRIVATE axklib::native axklib::disk_inspection axklib::format_tx16w axklib::format_a_series GTest::gtest_main)
  axk_set_project_warnings(axk_native_tests)
  axk_enable_sanitizers(axk_native_tests)
  axk_enable_coverage(axk_native_tests)
  gtest_discover_tests(axk_native_tests DISCOVERY_TIMEOUT 30)
  add_executable(axk_effect_dump tests/effect_dump.cpp)
  target_compile_features(axk_effect_dump PRIVATE cxx_std_23)
  target_link_libraries(axk_effect_dump PRIVATE axklib::core nlohmann_json::nlohmann_json)
  axk_set_project_warnings(axk_effect_dump)
  axk_enable_sanitizers(axk_effect_dump)
  add_executable(axk_sfs_semantic_dump tests/sfs_semantic_dump.cpp)
  target_compile_features(axk_sfs_semantic_dump PRIVATE cxx_std_23)
  target_link_libraries(axk_sfs_semantic_dump PRIVATE axklib::core nlohmann_json::nlohmann_json)
  axk_set_project_warnings(axk_sfs_semantic_dump)
  axk_enable_sanitizers(axk_sfs_semantic_dump)

  add_executable(axk_media_semantic_dump tests/media_semantic_dump.cpp)
  target_compile_features(axk_media_semantic_dump PRIVATE cxx_std_23)
  target_link_libraries(axk_media_semantic_dump PRIVATE axklib::core nlohmann_json::nlohmann_json)
  axk_set_project_warnings(axk_media_semantic_dump)
  axk_enable_sanitizers(axk_media_semantic_dump)
  if(UNIX AND NOT AXK_ENABLE_SANITIZERS AND NOT AXK_ENABLE_THREAD_SANITIZER)
    add_executable(axk_large_image_memory_test tests/large_image_memory_test.cpp)
    target_compile_features(axk_large_image_memory_test PRIVATE cxx_std_23)
    target_link_libraries(axk_large_image_memory_test PRIVATE axklib::audio)
    axk_set_project_warnings(axk_large_image_memory_test)
    add_test(NAME Hardening.LargeImageMemory COMMAND axk_large_image_memory_test)
    set_tests_properties(Hardening.LargeImageMemory PROPERTIES TIMEOUT 120)

    add_executable(axk_large_media_memory_test tests/large_media_memory_test.cpp)
    target_compile_features(axk_large_media_memory_test PRIVATE cxx_std_23)
    target_include_directories(axk_large_media_memory_test PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}/internal")
    target_link_libraries(axk_large_media_memory_test PRIVATE axklib::audio)
    axk_set_project_warnings(axk_large_media_memory_test)
    add_test(NAME Hardening.LargeMediaMemory COMMAND axk_large_media_memory_test)
    set_tests_properties(Hardening.LargeMediaMemory PROPERTIES TIMEOUT 120)
  endif()
  # A sanitizer-instrumented static archive requires sanitizer runtime flags in
  # downstream executables. Package consumption is covered by the normal build;
  # sanitizer jobs exercise the library and its native tests directly.
  if(AXK_BUILD_SHARED_SDK AND NOT AXK_ENABLE_SANITIZERS AND NOT AXK_ENABLE_THREAD_SANITIZER)
    add_test(
      NAME Package.SharedSdkExports
      COMMAND
        "${CMAKE_COMMAND}"
        "-DAXK_SHARED_LIBRARY=$<TARGET_FILE:axklib_shared>"
        "-DAXK_NM=${CMAKE_NM}"
        -P "${CMAKE_CURRENT_SOURCE_DIR}/cmake/CheckSdkExports.cmake"
    )
    add_test(
      NAME Package.BuildTreeConsumer
      COMMAND
        "${CMAKE_COMMAND}"
        "-DAXK_LIBRARY_BINARY_DIR=${CMAKE_CURRENT_BINARY_DIR}"
        "-DAXK_CONSUMER_SOURCE_DIR=${CMAKE_CURRENT_SOURCE_DIR}/tests/consumer"
        "-DAXK_TEST_ROOT=${CMAKE_CURRENT_BINARY_DIR}/build-tree-consumer-test"
        "-DAXK_TEST_FIXTURE=${AXK_REPOSITORY_ROOT}/tests/fixtures/images/sampler-authored/HD00_512_single_sbnk_authored.hds"
        "-DAXK_BUILD_CONFIG=$<CONFIG>"
        "-DAXK_GENERATOR=${CMAKE_GENERATOR}"
        "-DAXK_CHAINLOAD_TOOLCHAIN_FILE=${VCPKG_CHAINLOAD_TOOLCHAIN_FILE}"
        "-DAXK_OSX_ARCHITECTURES=${CMAKE_OSX_ARCHITECTURES}"
        "-DAXK_OSX_SYSROOT=${CMAKE_OSX_SYSROOT}"
        "-DAXK_OSX_DEPLOYMENT_TARGET=${CMAKE_OSX_DEPLOYMENT_TARGET}"
        -P "${CMAKE_CURRENT_SOURCE_DIR}/cmake/RunBuildTreeConsumerTest.cmake"
    )
    add_test(
      NAME Package.ExternalConsumer
      COMMAND
        "${CMAKE_COMMAND}"
        "-DAXK_BINARY_DIR=${CMAKE_BINARY_DIR}"
        "-DAXK_CONSUMER_SOURCE_DIR=${CMAKE_CURRENT_SOURCE_DIR}/tests/consumer"
        "-DAXK_TEST_ROOT=${CMAKE_CURRENT_BINARY_DIR}/consumer-test"
        "-DAXK_BUILD_CONFIG=$<CONFIG>"
        "-DAXK_GENERATOR=${CMAKE_GENERATOR}"
        "-DAXK_TOOLCHAIN_FILE=${CMAKE_TOOLCHAIN_FILE}"
        "-DAXK_VCPKG_INSTALLED_DIR=${VCPKG_INSTALLED_DIR}"
        "-DAXK_VCPKG_TARGET_TRIPLET=${VCPKG_TARGET_TRIPLET}"
        "-DAXK_VCPKG_OVERLAY_TRIPLETS=${VCPKG_OVERLAY_TRIPLETS}"
        "-DAXK_VCPKG_CHAINLOAD_TOOLCHAIN_FILE=${VCPKG_CHAINLOAD_TOOLCHAIN_FILE}"
        "-DAXK_OSX_ARCHITECTURES=${CMAKE_OSX_ARCHITECTURES}"
        "-DAXK_OSX_SYSROOT=${CMAKE_OSX_SYSROOT}"
        "-DAXK_OSX_DEPLOYMENT_TARGET=${CMAKE_OSX_DEPLOYMENT_TARGET}"
        "-DAXK_TEST_FIXTURE=${AXK_REPOSITORY_ROOT}/tests/fixtures/images/sampler-authored/HD00_512_single_sbnk_authored.hds"
        -P "${CMAKE_CURRENT_SOURCE_DIR}/cmake/RunConsumerTest.cmake"
    )
    set_tests_properties(Package.ExternalConsumer PROPERTIES FIXTURES_SETUP axk_installed_sdk)
  endif()
endif()

write_basic_package_version_file(
  "${CMAKE_CURRENT_BINARY_DIR}/axklibConfigVersion.cmake"
  VERSION "${PROJECT_VERSION}"
  COMPATIBILITY SameMajorVersion
)
configure_package_config_file(
  "${CMAKE_CURRENT_SOURCE_DIR}/cmake/axklibConfig.cmake.in"
  "${CMAKE_CURRENT_BINARY_DIR}/axklibConfig.cmake"
  INSTALL_DESTINATION "${CMAKE_INSTALL_LIBDIR}/cmake/axklib"
)

if(AXK_BUILD_SHARED_SDK)
  install(
    TARGETS axklib_shared
    EXPORT axklibTargets
    ARCHIVE DESTINATION "${CMAKE_INSTALL_LIBDIR}" COMPONENT sdk
    LIBRARY DESTINATION "${CMAKE_INSTALL_LIBDIR}" COMPONENT sdk NAMELINK_COMPONENT sdk
    RUNTIME DESTINATION "${CMAKE_INSTALL_BINDIR}" COMPONENT sdk
    INCLUDES DESTINATION "${CMAKE_INSTALL_INCLUDEDIR}"
  )
  install(FILES include/axklib/sdk.hpp DESTINATION "${CMAKE_INSTALL_INCLUDEDIR}/axklib"
          COMPONENT sdk)
  install(DIRECTORY include/axklib/sdk/ DESTINATION "${CMAKE_INSTALL_INCLUDEDIR}/axklib/sdk"
          COMPONENT sdk PATTERN "*.in" EXCLUDE)
  install(FILES "${CMAKE_CURRENT_BINARY_DIR}/generated/include/axklib/sdk/version.hpp"
          DESTINATION "${CMAKE_INSTALL_INCLUDEDIR}/axklib/sdk" COMPONENT sdk)
endif()
install(FILES "${AXK_REPOSITORY_ROOT}/LICENSE"
        DESTINATION "${CMAKE_INSTALL_DATADIR}/licenses/axklib" COMPONENT sdk)
foreach(package nlohmann-json libsndfile soxr utfcpp libflac libogg libvorbis opus fatfs)
  install(
    FILES "${VCPKG_INSTALLED_DIR}/${VCPKG_TARGET_TRIPLET}/share/${package}/copyright"
    DESTINATION "${CMAKE_INSTALL_DATADIR}/licenses/${package}"
    COMPONENT sdk
    OPTIONAL
  )
endforeach()
if(AXK_SBOM_FILE)
  install(FILES "${AXK_SBOM_FILE}" DESTINATION "${CMAKE_INSTALL_DATADIR}/axklib"
          RENAME "axklib.spdx.json" COMPONENT sdk)
endif()
if(AXK_BUILD_SHARED_SDK)
  install(
    EXPORT axklibTargets
    FILE axklibTargets.cmake
    NAMESPACE axklib::
    DESTINATION "${CMAKE_INSTALL_LIBDIR}/cmake/axklib"
    COMPONENT sdk
  )
  install(
    FILES
      "${CMAKE_CURRENT_BINARY_DIR}/axklibConfig.cmake"
      "${CMAKE_CURRENT_BINARY_DIR}/axklibConfigVersion.cmake"
    DESTINATION "${CMAKE_INSTALL_LIBDIR}/cmake/axklib"
    COMPONENT sdk
  )
  export(
    EXPORT axklibTargets
    FILE "${CMAKE_CURRENT_BINARY_DIR}/axklibTargets.cmake"
    NAMESPACE axklib::
  )
endif()

configure_file(cmake/Uninstall.cmake.in "${CMAKE_CURRENT_BINARY_DIR}/Uninstall.cmake" @ONLY)
add_custom_target(
  uninstall
  COMMAND "${CMAKE_COMMAND}" -P "${CMAKE_CURRENT_BINARY_DIR}/Uninstall.cmake"
  COMMENT "Remove files listed by the most recent install"
)
