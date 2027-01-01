cmake_minimum_required(VERSION 3.22.1...3.28)

get_filename_component(AXK_REPOSITORY_ROOT "${CMAKE_CURRENT_SOURCE_DIR}/../.." ABSOLUTE)

find_package(nlohmann_json CONFIG REQUIRED)
find_package(OpenSSL REQUIRED COMPONENTS Crypto)
find_package(unofficial-hash-library CONFIG REQUIRED)
find_package(ICU REQUIRED COMPONENTS i18n uc)

add_library(axk_application STATIC src/alteration_journal.cpp src/alteration_journal_io.cpp src/application_operations.cpp src/audio_export_layout.cpp src/audio_operations.cpp src/audition_operations.cpp src/content_digest.cpp src/content_id.cpp src/corpus_audit_operations.cpp src/directory_archive_operations.cpp src/download_archives.cpp src/download_archive_storage.cpp
                                   src/extraction_operations.cpp src/extraction_selection.cpp
                                   src/file_coverage_operations.cpp src/file_coverage_support.cpp
                                   src/file_info_operations.cpp src/file_inventory_operations.cpp
                                   src/file_operations.cpp src/file_operations_support.cpp
                                   src/file_relationship_operations.cpp
                                   src/filesystem.cpp src/filesystem_directory.cpp src/natural_name_order.cpp
                                   src/filesystem_directory_publication.cpp src/filesystem_entry_mutations.cpp
                                   src/filesystem_edit_operations.cpp
                                   src/filesystem_session_mutation.cpp src/system_file_operations.cpp
                                   src/filesystem_export.cpp
                                   src/filesystem_export_plan.cpp
                                   src/filesystem_export_jobs.cpp
                                   src/operation_registry_filesystem.cpp
                                   src/image_filesystem_reader.cpp
                                   src/filesystem_edit_jobs.cpp
                                   src/su700_import_roots.cpp
                                   src/su700_import_operations.cpp src/image_su700_import.cpp
                                   src/filesystem_inputs.cpp
                                   src/filesystem_image_inputs.cpp
                                   src/image_filesystem_import.cpp
                                   src/filesystem_import_inspection.cpp
                                   src/filesystem_file_publication.cpp src/filesystem_native.cpp
                                   src/filesystem_native_publication.cpp src/filesystem_paths.cpp
                                   src/filesystem_roots.cpp src/filesystem_support.cpp src/filesystem_tree.cpp
                                   src/image_session_access.cpp src/image_session_allocation_map.cpp src/image_audio.cpp
                                   src/image_allocation_map.cpp
                                   src/image_filesystem.cpp src/image_filesystem_index.cpp src/image_filesystem_edits.cpp
                                   src/image_filesystem_attributes.cpp
                                   src/formats/a_series/floppy_set.cpp src/image_session_inspection.cpp
                                   src/formats/a_series/volume_capacity.cpp src/volume_capacity.cpp
                                   src/image_session_contracts.cpp src/image_session_operations.cpp
                                   src/formats/a_series/program_generation.cpp
                                   src/formats/a_series/program_assignment_cleanup.cpp
                                   src/formats/a_series/system_program_contexts.cpp
                                   src/formats/a_series/object_detail.cpp src/formats/a_series/object_reader.cpp src/image_session_open.cpp
                                   src/formats/a_series/pcm.cpp
                                   src/formats/a_series/projection.cpp src/formats/a_series/identity.cpp
                                   src/formats/a_series/support.cpp
                                   src/formats/a_series/capabilities.cpp src/formats/a_series/deletion.cpp
                                   src/formats/a_series/filesystem_bindings.cpp
                                   src/formats/a_series/session_read.cpp
                                   src/image_session_object_detail.cpp
                                   src/formats/a_series/sample_editor.cpp
                                   src/formats/a_series/program_editor.cpp src/formats/a_series/program_editor_catalog.cpp
                                   src/formats/a_series/program_context.cpp
                                   src/formats/a_series/bank_editor.cpp
                                   src/formats/a_series/sample_formats.cpp
                                   src/formats/a_series/program_formats.cpp
                                   src/formats/a_series/directory.cpp
                                   src/image_session_support.cpp src/image_sessions.cpp src/image_sources.cpp
                                   src/job_request_resources.cpp src/jobs.cpp src/operation_diagnostics.cpp src/midi_operations.cpp
                                   src/jobs_support.cpp
                                   src/operation_registry.cpp src/operation_registry_names.cpp
                                   src/operation_registry_program_assignments.cpp
                                   src/operation_registry_capacity.cpp
                                   src/package_filename.cpp src/package_operations.cpp
                                   src/package_operations_support.cpp src/session_package_import_plan.cpp
                                   src/session_package_operations.cpp
                                   src/session_import_plan.cpp
                                   src/floppy_import_operations.cpp src/floppy_import_directories.cpp
                                   src/operation_registry_floppy.cpp
                                   src/package_plan_store.cpp src/path_reservations.cpp
                                   src/private_storage.cpp src/relationship_diagnostic.cpp
                                   src/session_audio_export_operations.cpp src/session_extent_layout_repair_operations.cpp
                                   src/session_media_conversion_operations.cpp
                                   src/session_placement_operations.cpp src/session_placement_plan.cpp
                                   src/session_sequence_operations.cpp src/session_volume_package_operations.cpp
                                   src/session_volume_floppy_export_operations.cpp
                                   src/system_service.cpp
                                   src/secure_random.cpp src/uploads.cpp src/validation_allocation.cpp
                                   src/validation_exports.cpp src/validation_operations.cpp
                                   src/validation_operations_support.cpp src/validation_semantics.cpp src/volume_graph.cpp
                                   src/session_write_operations.cpp src/write_manifest_operations.cpp
                                   src/write_manifest_support.cpp src/write_operations.cpp src/write_plan_support.cpp)
add_library(axklib::application ALIAS axk_application)
target_sources(axk_application PRIVATE src/read_diagnostics.cpp src/image_audition_access.cpp src/operation_read_scheduling.cpp src/image_read_jobs.cpp)
target_sources(axk_application PRIVATE src/operation_job_admission.cpp src/job_output_flusher.cpp src/job_submission.cpp)
target_sources(axk_application PRIVATE src/image_document_discovery.cpp src/image_document_browsing.cpp src/native_document_snapshot.cpp
  src/session_formats.cpp
  src/conversion_plan_store.cpp src/conversion_operations.cpp src/conversion_sources.cpp src/conversion_inspection.cpp src/companion_source_resolution.cpp src/companion_source_resolution_a_series.cpp src/prepared_session_commit.cpp
  src/image_source_read.cpp src/image_filesystem_workspace.cpp src/formats/a_series/admission.cpp
  src/native_document_state.cpp src/formats/typhoon/admission.cpp src/formats/typhoon/session_companions.cpp
  src/formats/tx16w/session_state.cpp src/formats/tx16w/audio.cpp src/formats/tx16w/admission.cpp
  src/external_process.cpp src/external_process_posix.cpp src/external_process_win32.cpp
  src/convert_with_moss_formats.cpp src/convert_with_moss_locator.cpp
  src/convert_with_moss_staging.cpp src/convert_with_moss_import_index.cpp
  src/convert_with_moss_import_operation.cpp
  src/convert_with_moss_export_operation.cpp)
set_target_properties(axk_application PROPERTIES POSITION_INDEPENDENT_CODE ON CXX_VISIBILITY_PRESET hidden VISIBILITY_INLINES_HIDDEN ON)
target_sources(axk_application PRIVATE src/device_provider.cpp src/device_xml.cpp src/device_source.cpp src/device_sessions.cpp
                                       src/device_content_inspection.cpp
                                       src/device_target_inspect.cpp
                                       src/device_sfs_view.cpp
                                       src/device_format_operations.cpp src/device_format_inspection.cpp
                                       src/device_format_execution.cpp src/device_format_support.cpp src/device_format_validation.cpp
                                       src/device_write_safety_rules.cpp
                                       src/device_image_transfer_support.cpp src/device_backup_execution.cpp
                                       src/device_write_inspection.cpp src/device_write_execution.cpp
                                       src/operation_registry_device_imaging.cpp
                                       src/device_patch_alignment.cpp src/device_transactions.cpp src/image_device_mutation.cpp
                                       src/operation_registry_devices.cpp)
if(AXK_BUILD_DEVICES)
  target_compile_definitions(axk_application PRIVATE AXK_BUILD_DEVICES=1)
  target_link_libraries(axk_application PRIVATE axklib::devices)
endif()
target_compile_features(axk_application PUBLIC cxx_std_23)
target_include_directories(
  axk_application
  PUBLIC "${CMAKE_CURRENT_SOURCE_DIR}/include"
  PRIVATE "${AXK_REPOSITORY_ROOT}/library/internal"
          "${CMAKE_CURRENT_SOURCE_DIR}/src"
)
target_link_libraries(
  axk_application
  PUBLIC axklib::audio axklib::format_a_series axklib::conversion_profiles nlohmann_json::nlohmann_json
  PRIVATE axklib::conversion_tx16w_to_a_series OpenSSL::Crypto unofficial::hash-library ICU::i18n ICU::uc
)
if(WIN32)
  target_compile_definitions(axk_application PRIVATE NOMINMAX _WIN32_WINNT=0x0A00)
  target_link_libraries(axk_application PRIVATE advapi32 bcrypt ntdll)
endif()
axk_set_project_warnings(axk_application)
axk_enable_sanitizers(axk_application)
axk_enable_coverage(axk_application)

if(AXK_BUILD_BENCHMARKS)
  add_executable(axk_files_edit_benchmark benchmarks/files_edit_benchmark.cpp)
  target_link_libraries(axk_files_edit_benchmark PRIVATE axklib::application)
  axk_set_project_warnings(axk_files_edit_benchmark)
endif()

include("${AXK_REPOSITORY_ROOT}/library/cmake/AxkHeaderSelfContainment.cmake")
file(GLOB_RECURSE AXK_APPLICATION_PUBLIC_HEADERS CONFIGURE_DEPENDS
     "${CMAKE_CURRENT_SOURCE_DIR}/include/axklib/application/*.hpp")
axk_add_header_self_containment_target(
  axk_application_header_self_containment
  CXX_STANDARD 23
  HEADERS ${AXK_APPLICATION_PUBLIC_HEADERS}
  INCLUDE_DIRECTORIES "${CMAKE_CURRENT_SOURCE_DIR}/include"
  LINK_LIBRARIES axklib::application
)

if(BUILD_TESTING)
  find_package(GTest CONFIG REQUIRED)
  include(GoogleTest)
  add_executable(axk_application_tests tests/alteration_journal_test.cpp tests/directory_shrink_journal_test.cpp tests/application_operations_test.cpp tests/audio_export_layout_test.cpp tests/audio_operations_test.cpp
                                       tests/a_series_bank_editor_test.cpp tests/a_series_sample_editor_test.cpp tests/content_id_test.cpp tests/image_allocation_map_test.cpp
                                       tests/download_archives_test.cpp
                                       tests/tx16w_companions_test.cpp
                                       tests/extraction_operations_test.cpp tests/export_parameter_ownership_test.cpp tests/file_operations_test.cpp
                                       tests/program_bitmap_reporting_test.cpp
                                       tests/program_formats_test.cpp
                                       tests/a_series_program_editor_test.cpp
                                       tests/filesystem_test.cpp tests/natural_name_order_test.cpp tests/image_filesystem_test.cpp tests/image_sessions_test.cpp tests/image_sources_test.cpp tests/jobs_test.cpp
                                       tests/filesystem_edit_operations_test.cpp
                                       tests/filesystem_fat_edit_test.cpp
                                       tests/filesystem_inputs_test.cpp
                                       tests/filesystem_image_inputs_test.cpp
                                       tests/su700_import_test.cpp
                                       tests/system_program_context_test.cpp
                                       tests/system_file_operations_test.cpp
                                       tests/filesystem_export_test.cpp
                                       tests/filesystem_export_profiles_test.cpp
                                       tests/midi_operations_test.cpp
                                       tests/operation_registry_test.cpp tests/package_operations_test.cpp
                                       tests/path_reservations_test.cpp
                                       tests/session_media_conversion_operations_test.cpp
                                       tests/session_volume_floppy_export_operations_test.cpp
                                       tests/secure_random_test.cpp tests/uploads_test.cpp
                                       tests/write_operations_test.cpp)
  target_compile_features(axk_application_tests PRIVATE cxx_std_23)
  target_sources(axk_application_tests PRIVATE tests/conversion_plan_store_test.cpp tests/conversion_operations_test.cpp)
  target_sources(axk_application_tests PRIVATE tests/conversion_source_verification_test.cpp)
  target_sources(axk_application_tests PRIVATE tests/format_generalization_test.cpp)
  target_sources(axk_application_tests PRIVATE tests/device_sessions_test.cpp tests/device_guard_reads_test.cpp tests/device_platform_test.cpp)
  target_sources(axk_application_tests PRIVATE tests/device_content_inspection_test.cpp)
  target_sources(axk_application_tests PRIVATE tests/device_prefix_test.cpp)
  target_sources(axk_application_tests PRIVATE tests/job_admission_test.cpp)
  target_sources(axk_application_tests PRIVATE tests/job_submission_concurrency_test.cpp)
  target_sources(axk_application_tests PRIVATE tests/journal_forward_admission_test.cpp)
  target_sources(axk_application_tests PRIVATE tests/device_format_test.cpp tests/device_image_transfer_test.cpp)
  target_sources(axk_application_tests PRIVATE tests/read_diagnostics_test.cpp tests/read_job_scheduling_test.cpp)
  add_executable(axk_external_process_test_helper tests/external_process_test_helper.cpp)
  target_compile_features(axk_external_process_test_helper PRIVATE cxx_std_23)
  axk_set_project_warnings(axk_external_process_test_helper)
  axk_enable_sanitizers(axk_external_process_test_helper)
  target_sources(axk_application_tests PRIVATE tests/external_process_test.cpp tests/convert_with_moss_locator_test.cpp
                                               tests/convert_with_moss_operations_test.cpp)
  target_compile_definitions(axk_application_tests PRIVATE AXK_EXTERNAL_PROCESS_TEST_HELPER="$<TARGET_FILE:axk_external_process_test_helper>")
  add_dependencies(axk_application_tests axk_external_process_test_helper)
  if(AXK_BUILD_DEVICES)
    target_compile_definitions(axk_application_tests PRIVATE AXK_BUILD_DEVICES=1)
    target_sources(axk_application_tests PRIVATE tests/device_candidates_test.cpp tests/device_errors_test.cpp)
    target_link_libraries(axk_application_tests PRIVATE axklib::devices)
  endif()
  target_compile_definitions(axk_application_tests PRIVATE AXK_SOURCE_ROOT="${AXK_REPOSITORY_ROOT}")
  target_include_directories(
    axk_application_tests
    PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}/src" "${AXK_REPOSITORY_ROOT}/library/internal"
  )
  target_link_libraries(
    axk_application_tests
    PRIVATE axklib::application GTest::gtest_main
  )
  if(WIN32)
    target_compile_definitions(axk_application_tests PRIVATE NOMINMAX _WIN32_WINNT=0x0A00)
  endif()
  axk_set_project_warnings(axk_application_tests)
  axk_enable_sanitizers(axk_application_tests)
  axk_enable_coverage(axk_application_tests)
  gtest_discover_tests(axk_application_tests DISCOVERY_TIMEOUT 60 PROPERTIES LABELS application TIMEOUT 120)
  if(CMAKE_SYSTEM_NAME STREQUAL "Linux" AND NOT AXK_ENABLE_SANITIZERS AND NOT AXK_ENABLE_THREAD_SANITIZER)
    # Sanitizers reserve large virtual address ranges incompatible with this hard address-space ceiling.
    add_executable(axk_export_memory_test tests/export_parameter_ownership_test.cpp)
    target_compile_features(axk_export_memory_test PRIVATE cxx_std_23)
    target_compile_definitions(axk_export_memory_test PRIVATE AXK_EXPORT_MEMORY_TEST)
    target_link_libraries(axk_export_memory_test PRIVATE axklib::application GTest::gtest)
    axk_set_project_warnings(axk_export_memory_test)
    axk_enable_coverage(axk_export_memory_test)
    add_test(NAME Application.ExportParameterMemory COMMAND axk_export_memory_test)
    set_tests_properties(Application.ExportParameterMemory PROPERTIES LABELS "application;memory" TIMEOUT 120)
  endif()
endif()
