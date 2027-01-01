cmake_minimum_required(VERSION 3.22.1...3.28)

get_filename_component(AXK_REPOSITORY_ROOT "${CMAKE_CURRENT_SOURCE_DIR}/../.." ABSOLUTE)

find_package(Crow CONFIG REQUIRED)
find_package(nlohmann_json CONFIG REQUIRED)

set(AXK_SERVER_OPENAPI_BASE_PATH "${CMAKE_CURRENT_SOURCE_DIR}/contracts/openapi-v1.base.json")
set(AXK_SERVER_OPENAPI_PATH "${CMAKE_CURRENT_SOURCE_DIR}/contracts/openapi-v1.json")
set(AXK_SERVER_GENERATED_OPENAPI_PATH "${CMAKE_CURRENT_BINARY_DIR}/generated/openapi-v1.json")
set(AXK_SERVER_GENERATED_VALIDATION_PLAN_PATH
    "${CMAKE_CURRENT_BINARY_DIR}/generated/validation_plan.cpp")
set_property(
  DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS "${AXK_SERVER_OPENAPI_BASE_PATH}"
                                      "${AXK_SERVER_OPENAPI_PATH}"
)
file(READ "${AXK_SERVER_OPENAPI_BASE_PATH}" AXK_SERVER_OPENAPI_HEX HEX)
string(LENGTH "${AXK_SERVER_OPENAPI_HEX}" AXK_SERVER_OPENAPI_HEX_LENGTH)
math(EXPR AXK_SERVER_OPENAPI_SIZE "${AXK_SERVER_OPENAPI_HEX_LENGTH} / 2")
set(AXK_SERVER_OPENAPI_BYTES "")
set(AXK_SERVER_OPENAPI_HEX_OFFSET 0)
set(AXK_SERVER_OPENAPI_HEX_PER_LINE 64)
while(AXK_SERVER_OPENAPI_HEX_OFFSET LESS AXK_SERVER_OPENAPI_HEX_LENGTH)
  math(EXPR AXK_SERVER_OPENAPI_HEX_REMAINING
       "${AXK_SERVER_OPENAPI_HEX_LENGTH} - ${AXK_SERVER_OPENAPI_HEX_OFFSET}")
  if(AXK_SERVER_OPENAPI_HEX_REMAINING LESS AXK_SERVER_OPENAPI_HEX_PER_LINE)
    set(AXK_SERVER_OPENAPI_HEX_LINE_LENGTH "${AXK_SERVER_OPENAPI_HEX_REMAINING}")
  else()
    set(AXK_SERVER_OPENAPI_HEX_LINE_LENGTH "${AXK_SERVER_OPENAPI_HEX_PER_LINE}")
  endif()
  string(SUBSTRING "${AXK_SERVER_OPENAPI_HEX}" "${AXK_SERVER_OPENAPI_HEX_OFFSET}"
                   "${AXK_SERVER_OPENAPI_HEX_LINE_LENGTH}" AXK_SERVER_OPENAPI_HEX_LINE)
  string(REGEX REPLACE "([0-9a-fA-F][0-9a-fA-F])" "0x\\1, " AXK_SERVER_OPENAPI_BYTE_LINE
                       "${AXK_SERVER_OPENAPI_HEX_LINE}")
  string(APPEND AXK_SERVER_OPENAPI_BYTES "    ${AXK_SERVER_OPENAPI_BYTE_LINE}\n")
  math(EXPR AXK_SERVER_OPENAPI_HEX_OFFSET
       "${AXK_SERVER_OPENAPI_HEX_OFFSET} + ${AXK_SERVER_OPENAPI_HEX_LINE_LENGTH}")
endwhile()
configure_file(src/embedded_contract.cpp.in "${CMAKE_CURRENT_BINARY_DIR}/generated/embedded_contract.cpp" @ONLY)

add_executable(axk_server_validation_plan_generator EXCLUDE_FROM_ALL src/validation_plan_generator.cpp)
target_compile_features(axk_server_validation_plan_generator PRIVATE cxx_std_23)
target_include_directories(axk_server_validation_plan_generator PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}/src")
target_link_libraries(axk_server_validation_plan_generator PRIVATE nlohmann_json::nlohmann_json)
axk_set_project_warnings(axk_server_validation_plan_generator)
axk_enable_sanitizers(axk_server_validation_plan_generator)
axk_enable_coverage(axk_server_validation_plan_generator)
add_custom_command(
  OUTPUT "${AXK_SERVER_GENERATED_VALIDATION_PLAN_PATH}"
  COMMAND "${CMAKE_COMMAND}" -E make_directory "${CMAKE_CURRENT_BINARY_DIR}/generated"
  COMMAND "$<TARGET_FILE:axk_server_validation_plan_generator>" "${AXK_SERVER_OPENAPI_PATH}"
          "${AXK_SERVER_GENERATED_VALIDATION_PLAN_PATH}"
  DEPENDS axk_server_validation_plan_generator "${AXK_SERVER_OPENAPI_PATH}"
          "${CMAKE_CURRENT_SOURCE_DIR}/src/validation_plan.hpp"
  COMMENT "Compiling the axklib-server OpenAPI validation plan"
  VERBATIM
)

add_library(
  axk_server_contract
  STATIC
  src/contract.cpp
  src/validation_plan.cpp
  "${AXK_SERVER_GENERATED_VALIDATION_PLAN_PATH}"
)
target_compile_features(axk_server_contract PUBLIC cxx_std_23)
target_include_directories(
  axk_server_contract
  PUBLIC "${CMAKE_CURRENT_SOURCE_DIR}/include"
  PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}/src"
)
target_link_libraries(
  axk_server_contract
  PUBLIC axklib::application nlohmann_json::nlohmann_json
)
axk_set_project_warnings(axk_server_contract)
axk_enable_sanitizers(axk_server_contract)
axk_enable_coverage(axk_server_contract)

add_executable(axk_server_contract_generator EXCLUDE_FROM_ALL src/contract_generator.cpp)
target_compile_features(axk_server_contract_generator PRIVATE cxx_std_23)
target_link_libraries(axk_server_contract_generator PRIVATE axk_server_contract)
axk_set_project_warnings(axk_server_contract_generator)
axk_enable_sanitizers(axk_server_contract_generator)
axk_enable_coverage(axk_server_contract_generator)
add_custom_command(
  OUTPUT "${AXK_SERVER_GENERATED_OPENAPI_PATH}"
  COMMAND "$<TARGET_FILE:axk_server_contract_generator>" "${AXK_SERVER_OPENAPI_BASE_PATH}"
          "${AXK_SERVER_GENERATED_OPENAPI_PATH}"
  COMMAND "${CMAKE_COMMAND}" -E compare_files "${AXK_SERVER_GENERATED_OPENAPI_PATH}"
          "${AXK_SERVER_OPENAPI_PATH}"
  DEPENDS axk_server_contract_generator "${AXK_SERVER_OPENAPI_BASE_PATH}" "${AXK_SERVER_OPENAPI_PATH}"
  COMMENT "Generating complete axklib-server OpenAPI contract from the operation registry"
  VERBATIM
)
add_custom_target(axk_server_openapi DEPENDS "${AXK_SERVER_GENERATED_OPENAPI_PATH}")

add_library(
  axk_server_adapter
  STATIC
  src/archive_download_budget.cpp
  src/authentication.cpp
  src/config.cpp
  src/diagnostic_log.cpp
  src/download_reader.cpp
  src/event_delivery_budget.cpp
  src/event_dispatcher.cpp
  src/event_routes.cpp
  src/event_tickets.cpp
  src/external_tools.cpp
  src/file_routes.cpp
  src/http_headers.cpp
  src/infrastructure_routes.cpp
  src/job_json.cpp
  src/native_companion_inspector.cpp
  src/operation_routes.cpp
  src/process_lifetime.cpp
  src/request_validation.cpp
  src/server.cpp
  src/server_allocation_map_response.cpp
  src/server_application.cpp
  src/server_external_tools_responses.cpp
  src/server_image_responses.cpp
  src/server_image_filesystem.cpp
  src/server_infrastructure_responses.cpp
  src/server_job_responses.cpp
  src/server_conversion_responses.cpp
  src/server_lifecycle.cpp
  src/server_route_binding.cpp
  src/server_support.cpp
  src/server_transfer_responses.cpp
  src/server_workspace_responses.cpp
  src/state_lease.cpp
  src/state_storage_paths.cpp
  src/telemetry.cpp
  src/transport.cpp
  src/workspaces.cpp
  "${CMAKE_CURRENT_BINARY_DIR}/generated/embedded_contract.cpp"
)
target_compile_features(axk_server_adapter PUBLIC cxx_std_23)
target_compile_definitions(axk_server_adapter PRIVATE CROW_ENFORCE_WS_SPEC)
target_include_directories(
  axk_server_adapter
  PUBLIC "${CMAKE_CURRENT_SOURCE_DIR}/include"
  PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}/src" "${AXK_REPOSITORY_ROOT}/library/internal"
)
target_link_libraries(
  axk_server_adapter
  PUBLIC axklib::application axk_server_contract
  PRIVATE Crow::Crow nlohmann_json::nlohmann_json
)
if(WIN32)
  target_compile_definitions(axk_server_adapter PRIVATE NOMINMAX _WIN32_WINNT=0x0A00)
  target_link_libraries(axk_server_adapter PRIVATE advapi32)
endif()
axk_set_project_warnings(axk_server_adapter)
axk_enable_sanitizers(axk_server_adapter)
axk_enable_coverage(axk_server_adapter)

include("${AXK_REPOSITORY_ROOT}/library/cmake/AxkHeaderSelfContainment.cmake")
file(GLOB_RECURSE AXK_SERVER_PUBLIC_HEADERS CONFIGURE_DEPENDS
     "${CMAKE_CURRENT_SOURCE_DIR}/include/axklib/server/*.hpp")
axk_add_header_self_containment_target(
  axk_server_header_self_containment
  CXX_STANDARD 23
  HEADERS ${AXK_SERVER_PUBLIC_HEADERS}
  INCLUDE_DIRECTORIES "${CMAKE_CURRENT_SOURCE_DIR}/include"
  LINK_LIBRARIES axk_server_adapter
)

if(AXK_BUILD_FUZZERS)
  add_executable(
    axk_server_request_validation_fuzz
    fuzz/request_validation_fuzz.cpp
    src/request_validation.cpp
  )
  target_compile_features(axk_server_request_validation_fuzz PRIVATE cxx_std_23)
  target_include_directories(axk_server_request_validation_fuzz
                             PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}/include")
  target_link_libraries(axk_server_request_validation_fuzz PRIVATE nlohmann_json::nlohmann_json)
  target_compile_options(axk_server_request_validation_fuzz PRIVATE -fsanitize=fuzzer,address,undefined)
  target_link_options(axk_server_request_validation_fuzz PRIVATE -fsanitize=fuzzer,address,undefined)
  axk_set_project_warnings(axk_server_request_validation_fuzz)

  set(AXK_SERVER_FUZZ_CORPUS "${CMAKE_BINARY_DIR}/fuzz-corpus/server_request_validation")
  add_custom_target(
    axk_server_request_validation_fuzz_smoke
    COMMAND "${CMAKE_COMMAND}" -E rm -rf "${AXK_SERVER_FUZZ_CORPUS}"
    COMMAND "${CMAKE_COMMAND}" -E copy_directory
            "${CMAKE_CURRENT_SOURCE_DIR}/fuzz/corpus/request_validation"
            "${AXK_SERVER_FUZZ_CORPUS}"
    COMMAND "$<TARGET_FILE:axk_server_request_validation_fuzz>" "${AXK_SERVER_FUZZ_CORPUS}"
            "-max_total_time=${AXK_FUZZ_SMOKE_SECONDS}" -timeout=5 -rss_limit_mb=512
            -max_len=1048576 -print_final_stats=1
    DEPENDS axk_server_request_validation_fuzz
    VERBATIM
  )
  add_dependencies(fuzz-local axk_server_request_validation_fuzz_smoke)
endif()

add_executable(axklib_server src/main.cpp)
add_executable(axk_server ALIAS axklib_server)
set_target_properties(axklib_server PROPERTIES OUTPUT_NAME axklib-server CXX_EXTENSIONS OFF)
target_compile_features(axklib_server PRIVATE cxx_std_23)
target_link_libraries(axklib_server PRIVATE axk_server_adapter)
if(CMAKE_SYSTEM_NAME STREQUAL "Linux" AND CMAKE_CXX_COMPILER_ID MATCHES "Clang" AND
   NOT AXK_ENABLE_SANITIZERS AND NOT AXK_ENABLE_THREAD_SANITIZER)
  target_link_options(axklib_server PRIVATE -static-libstdc++)
endif()
if(TARGET axklib_helper)
  add_dependencies(axklib_server axklib_helper)
endif()
axk_set_project_warnings(axklib_server)
axk_enable_sanitizers(axklib_server)
axk_enable_coverage(axklib_server)

if(BUILD_TESTING)
  set(AXK_SERVER_PROCESS_TEST_TIMEOUT_SCALE 1)
  if(AXK_ENABLE_SANITIZERS OR AXK_ENABLE_THREAD_SANITIZER)
    set(AXK_SERVER_PROCESS_TEST_TIMEOUT_SCALE 5)
  endif()
  function(axk_configure_server_process_test test_name base_timeout)
    math(EXPR test_timeout "${base_timeout} * ${AXK_SERVER_PROCESS_TEST_TIMEOUT_SCALE}")
    set_tests_properties(
      "${test_name}"
      PROPERTIES
        TIMEOUT "${test_timeout}"
        LABELS "server-smoke;${ARGN}"
        ENVIRONMENT "AXK_SERVER_TEST_TIMEOUT_SCALE=${AXK_SERVER_PROCESS_TEST_TIMEOUT_SCALE}"
    )
  endfunction()

  find_package(GTest CONFIG REQUIRED)
  find_package(nlohmann_json_schema_validator CONFIG REQUIRED)
  find_package(Python3 COMPONENTS Interpreter REQUIRED)
  include(GoogleTest)
  add_executable(
    axk_server_tests
    tests/archive_download_budget_test.cpp
    tests/config_test.cpp
    tests/contract_test_support.cpp
    tests/download_reader_test.cpp
    tests/event_delivery_budget_test.cpp
    tests/event_dispatcher_test.cpp
    tests/event_tickets_test.cpp
    tests/external_tools_test.cpp
    tests/http_headers_test.cpp
    tests/path_parameters_test.cpp
    tests/image_session_contract_test.cpp
    tests/job_json_test.cpp
    tests/process_lifetime_test.cpp
    tests/request_validation_test.cpp
    tests/server_contract_test.cpp
    tests/state_lease_test.cpp
    tests/telemetry_test.cpp
    tests/diagnostic_log_test.cpp
    tests/workspaces_test.cpp
  )
  target_compile_features(axk_server_tests PRIVATE cxx_std_23)
  target_compile_definitions(axk_server_tests PRIVATE AXK_SOURCE_ROOT="${AXK_REPOSITORY_ROOT}")
  target_link_libraries(
    axk_server_tests
    PRIVATE axk_server_adapter GTest::gtest_main nlohmann_json_schema_validator::validator
  )
  target_include_directories(
    axk_server_tests PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}/src" "${AXK_REPOSITORY_ROOT}/library/internal"
  )
  axk_set_project_warnings(axk_server_tests)
  axk_enable_sanitizers(axk_server_tests)
  axk_enable_coverage(axk_server_tests)
  gtest_discover_tests(axk_server_tests DISCOVERY_TIMEOUT 60 PROPERTIES LABELS server)
  add_executable(axk_server_fixture tests/server_fixture.cpp tests/fixture_sampler.cpp)
  target_include_directories(axk_server_fixture PRIVATE "${AXK_REPOSITORY_ROOT}/apps/application/src")
  target_compile_features(axk_server_fixture PRIVATE cxx_std_23)
  target_link_libraries(axk_server_fixture PRIVATE axk_server_adapter)
  axk_set_project_warnings(axk_server_fixture)
  axk_enable_sanitizers(axk_server_fixture)
  axk_enable_coverage(axk_server_fixture)
  add_dependencies(axk_server_fixture axklib_cli)
  add_executable(axk_file_profile_fixture tests/fixture_file_profile_client.cpp tests/fixture_sfs_reads.cpp)
  target_include_directories(axk_file_profile_fixture PRIVATE "${AXK_REPOSITORY_ROOT}/library/internal")
  find_package(CLI11 CONFIG REQUIRED)
  target_link_libraries(axk_file_profile_fixture PRIVATE axklib::conversion_files axk_cli_adapter CLI11::CLI11)
  axk_set_project_warnings(axk_file_profile_fixture)
  axk_enable_sanitizers(axk_file_profile_fixture)
  axk_enable_coverage(axk_file_profile_fixture)
  set(axk_forward_control "${Python3_EXECUTABLE}" "${CMAKE_CURRENT_SOURCE_DIR}/tests/conversion_profile_test.py"
      "$<TARGET_FILE:axklib_server>" "$<TARGET_FILE:axklib_cli>"
      "${AXK_REPOSITORY_ROOT}/tests/fixtures/images/sampler-authored/HD00_512_single_sbnk_authored.hds")
  add_test(NAME FormatGeneralization.C1a COMMAND ${axk_forward_control} --registration
           "$<TARGET_FILE:axk_server_fixture>" "$<TARGET_FILE:axk_file_profile_fixture>")
  axk_configure_server_process_test(FormatGeneralization.C1a 60 server)
  add_test(NAME FormatGeneralization.C1b COMMAND ${axk_forward_control})
  axk_configure_server_process_test(FormatGeneralization.C1b 60 server)
  add_test(NAME FormatGeneralization.C2 COMMAND "${Python3_EXECUTABLE}"
           "${CMAKE_CURRENT_SOURCE_DIR}/tests/server_conversion_image_test.py" "$<TARGET_FILE:axk_server_fixture>"
           "$<TARGET_FILE:axk_file_profile_fixture>")
  axk_configure_server_process_test(FormatGeneralization.C2 60 server)
  add_test(NAME FormatGeneralization.ASeriesSelectionControl COMMAND "${Python3_EXECUTABLE}"
           "${CMAKE_CURRENT_SOURCE_DIR}/tests/server_wave_selection_test.py" "$<TARGET_FILE:axklib_server>"
           "$<TARGET_FILE:axklib_cli>")
  axk_configure_server_process_test(FormatGeneralization.ASeriesSelectionControl 60 server)
  add_test(NAME FormatGeneralization.ASeriesFileCatalog COMMAND "${Python3_EXECUTABLE}"
           "${CMAKE_CURRENT_SOURCE_DIR}/tests/server_wave_selection_test.py" --file "$<TARGET_FILE:axklib_cli>")
  set_tests_properties(FormatGeneralization.ASeriesFileCatalog PROPERTIES TIMEOUT 60)
  add_test(NAME FormatGeneralization.W3b COMMAND "${Python3_EXECUTABLE}"
           "${CMAKE_CURRENT_SOURCE_DIR}/tests/reverse_wave_disk_test.py" "$<TARGET_FILE:axklib_cli>"
           "$<TARGET_FILE:axk_file_profile_fixture>")
  set_tests_properties(FormatGeneralization.W3b PROPERTIES TIMEOUT 90)
  add_test(NAME FormatGeneralization.W3bBoundaries COMMAND "${Python3_EXECUTABLE}"
           "${CMAKE_CURRENT_SOURCE_DIR}/tests/reverse_boundaries_test.py" "$<TARGET_FILE:axklib_cli>"
           "$<TARGET_FILE:axklib_cli>")
  set_tests_properties(FormatGeneralization.W3bBoundaries PROPERTIES TIMEOUT 90)
  add_test(NAME FormatGeneralization.WaveDiskSetDelivery COMMAND "${Python3_EXECUTABLE}"
           "${CMAKE_CURRENT_SOURCE_DIR}/tests/reverse_image_set_delivery_test.py" "$<TARGET_FILE:axklib_server>"
           "$<TARGET_FILE:axklib_cli>")
  axk_configure_server_process_test(FormatGeneralization.WaveDiskSetDelivery 90 server)
  add_test(NAME FormatGeneralization.FreshASeriesDelivery COMMAND "${Python3_EXECUTABLE}"
           "${CMAKE_CURRENT_SOURCE_DIR}/tests/fresh_a_series_delivery_test.py" "$<TARGET_FILE:axklib_server>")
  axk_configure_server_process_test(FormatGeneralization.FreshASeriesDelivery 90 server)
  add_test(NAME FormatGeneralization.TyphoonKeyScaling COMMAND "${Python3_EXECUTABLE}"
           "${CMAKE_CURRENT_SOURCE_DIR}/tests/typhoon_key_scaling_test.py" "$<TARGET_FILE:axklib_cli>")
  axk_configure_server_process_test(FormatGeneralization.TyphoonKeyScaling 90 server)
  add_test(NAME FormatGeneralization.TyphoonGroupLevel COMMAND "${Python3_EXECUTABLE}"
           "${CMAKE_CURRENT_SOURCE_DIR}/tests/typhoon_group_level_test.py" "$<TARGET_FILE:axklib_cli>")
  axk_configure_server_process_test(FormatGeneralization.TyphoonGroupLevel 90 server)
  add_test(NAME FormatGeneralization.TyphoonHeldDecay COMMAND "${Python3_EXECUTABLE}"
           "${CMAKE_CURRENT_SOURCE_DIR}/tests/typhoon_held_decay_test.py" "$<TARGET_FILE:axklib_cli>")
  axk_configure_server_process_test(FormatGeneralization.TyphoonHeldDecay 90 server)
  add_test(NAME FormatGeneralization.TyphoonExpression COMMAND "${Python3_EXECUTABLE}"
           "${CMAKE_CURRENT_SOURCE_DIR}/tests/typhoon_expression_test.py" "$<TARGET_FILE:axklib_cli>")
  axk_configure_server_process_test(FormatGeneralization.TyphoonExpression 90 server)
  add_test(NAME FormatGeneralization.TyphoonSteepTouch COMMAND "${Python3_EXECUTABLE}"
           "${CMAKE_CURRENT_SOURCE_DIR}/tests/typhoon_steep_touch_test.py" "$<TARGET_FILE:axklib_cli>")
  axk_configure_server_process_test(FormatGeneralization.TyphoonSteepTouch 90 server)
  add_test(NAME FormatGeneralization.Tx16wFullRangeTouch COMMAND "${Python3_EXECUTABLE}"
           "${CMAKE_CURRENT_SOURCE_DIR}/tests/tx16w_full_range_touch_test.py" "$<TARGET_FILE:axklib_cli>")
  axk_configure_server_process_test(FormatGeneralization.Tx16wFullRangeTouch 90 server)
  add_test(NAME FormatGeneralization.TyphoonGroupFilter COMMAND "${Python3_EXECUTABLE}"
           "${CMAKE_CURRENT_SOURCE_DIR}/tests/typhoon_filter_test.py" "$<TARGET_FILE:axklib_cli>")
  axk_configure_server_process_test(FormatGeneralization.TyphoonGroupFilter 90 server)
  add_test(NAME FormatGeneralization.TyphoonPerformanceKeys COMMAND "${Python3_EXECUTABLE}"
           "${CMAKE_CURRENT_SOURCE_DIR}/tests/typhoon_performance_keys_test.py" "$<TARGET_FILE:axklib_cli>")
  axk_configure_server_process_test(FormatGeneralization.TyphoonPerformanceKeys 90 server)
  add_test(NAME FormatGeneralization.R1
    COMMAND "${Python3_EXECUTABLE}" "${CMAKE_CURRENT_SOURCE_DIR}/tests/server_format_reader_test.py"
            "$<TARGET_FILE:axk_server_fixture>")
  axk_configure_server_process_test(FormatGeneralization.R1 45 server)
  if(AXK_BUILD_SHARED_SDK AND NOT AXK_ENABLE_SANITIZERS AND NOT AXK_ENABLE_THREAD_SANITIZER)
    add_test(NAME FormatGeneralization.R2
      COMMAND "${Python3_EXECUTABLE}" "${CMAKE_CURRENT_SOURCE_DIR}/tests/server_native_set_test.py"
              "$<TARGET_FILE:axklib_server>" "$<TARGET_FILE:axklib_cli>"
              "${CMAKE_BINARY_DIR}/library/consumer-test")
    axk_configure_server_process_test(FormatGeneralization.R2 60 server)
    set_tests_properties(FormatGeneralization.R2 PROPERTIES FIXTURES_REQUIRED axk_installed_sdk)
    add_test(NAME FormatGeneralization.W3a COMMAND "${Python3_EXECUTABLE}"
             "${CMAKE_CURRENT_SOURCE_DIR}/tests/server_wave_conversion_selection_test.py"
             "$<TARGET_FILE:axk_server_fixture>" "$<TARGET_FILE:axklib_cli>" "$<TARGET_FILE:axk_file_profile_fixture>"
             "${CMAKE_BINARY_DIR}/library/consumer-test")
    axk_configure_server_process_test(FormatGeneralization.W3a 120 server)
    set_tests_properties(FormatGeneralization.W3a PROPERTIES FIXTURES_REQUIRED axk_installed_sdk)
    add_test(NAME FormatGeneralization.W3c COMMAND "${Python3_EXECUTABLE}"
             "${CMAKE_CURRENT_SOURCE_DIR}/tests/reverse_delivery_test.py" "$<TARGET_FILE:axklib_server>"
             "$<TARGET_FILE:axklib_cli>" "${CMAKE_BINARY_DIR}/library/consumer-test")
    axk_configure_server_process_test(FormatGeneralization.W3c 120 server)
    set_tests_properties(FormatGeneralization.W3c PROPERTIES FIXTURES_REQUIRED axk_installed_sdk)
  endif()
  add_executable(axk_server_direct_benchmark tests/server_direct_benchmark.cpp)
  target_compile_features(axk_server_direct_benchmark PRIVATE cxx_std_23)
  target_link_libraries(axk_server_direct_benchmark PRIVATE axklib::application)
  axk_set_project_warnings(axk_server_direct_benchmark)
  axk_enable_sanitizers(axk_server_direct_benchmark)
  axk_enable_coverage(axk_server_direct_benchmark)
  add_test(
    NAME Server.LoopbackIntegration
    COMMAND "${Python3_EXECUTABLE}" "${CMAKE_CURRENT_SOURCE_DIR}/tests/server_integration_test.py"
            --server "$<TARGET_FILE:axk_server_fixture>" --cli "$<TARGET_FILE:axklib_cli>"
            --fixture "${AXK_REPOSITORY_ROOT}/tests/fixtures/images/sampler-authored/HD00_512_single_sbnk_authored.hds"
  )
  axk_configure_server_process_test(Server.LoopbackIntegration 45 server)
  add_test(
    NAME Server.SampleEditIntegration
    COMMAND "${Python3_EXECUTABLE}" "${CMAKE_CURRENT_SOURCE_DIR}/tests/server_sample_edit_test.py"
            --server "$<TARGET_FILE:axklib_server>"
            --fixture "${AXK_REPOSITORY_ROOT}/tests/fixtures/images/sampler-authored/HD00_512_single_sbnk_authored.hds"
  )
  axk_configure_server_process_test(Server.SampleEditIntegration 45 server)
  add_test(
    NAME Server.PackageImportIntegration
    COMMAND "${Python3_EXECUTABLE}" "${CMAKE_CURRENT_SOURCE_DIR}/tests/server_package_import_test.py"
            --server "$<TARGET_FILE:axklib_server>" --cli "$<TARGET_FILE:axklib_cli>"
  )
  axk_configure_server_process_test(Server.PackageImportIntegration 45 server)
  add_test(NAME Server.ConversionIntegration
    COMMAND "${Python3_EXECUTABLE}" "${CMAKE_CURRENT_SOURCE_DIR}/tests/server_conversion_test.py"
            --server "$<TARGET_FILE:axklib_server>"
            --fixture "${AXK_REPOSITORY_ROOT}/tests/fixtures/images/sampler-authored/HD00_512_single_sbnk_authored.hds")
  axk_configure_server_process_test(Server.ConversionIntegration 45 server)
  add_test(
    NAME Server.ResilienceIntegration
    COMMAND "${Python3_EXECUTABLE}" "${CMAKE_CURRENT_SOURCE_DIR}/tests/server_resilience_test.py"
            --server "$<TARGET_FILE:axk_server_fixture>"
            --fixture "${AXK_REPOSITORY_ROOT}/tests/fixtures/images/sampler-authored/HD00_512_single_sbnk_authored.hds"
  )
  axk_configure_server_process_test(Server.ResilienceIntegration 45 server)
  add_test(
    NAME Server.ParentProcessLifetime
    COMMAND "${Python3_EXECUTABLE}" "${CMAKE_CURRENT_SOURCE_DIR}/tests/server_parent_lifetime_test.py"
            --server "$<TARGET_FILE:axk_server_fixture>"
  )
  axk_configure_server_process_test(Server.ParentProcessLifetime 15 server)
  add_test(
    NAME Server.StartupFailure
    COMMAND "${Python3_EXECUTABLE}" "${CMAKE_CURRENT_SOURCE_DIR}/tests/server_startup_failure_test.py"
            --server "$<TARGET_FILE:axk_server_fixture>"
  )
  axk_configure_server_process_test(Server.StartupFailure 25 server)
  add_test(
    NAME Server.PerformanceProfile
    COMMAND "${Python3_EXECUTABLE}" "${CMAKE_CURRENT_SOURCE_DIR}/tests/server_performance_test.py"
            --server "$<TARGET_FILE:axk_server_fixture>" --direct-benchmark
            "$<TARGET_FILE:axk_server_direct_benchmark>" --report
            "${CMAKE_CURRENT_BINARY_DIR}/server-performance.json"
  )
  axk_configure_server_process_test(Server.PerformanceProfile 45 "performance;server")
  add_test(NAME Server.VersionSmoke COMMAND axklib_server --print-version)
  set_tests_properties(Server.VersionSmoke PROPERTIES LABELS "server;server-smoke")
  add_test(
    NAME Server.CrowIsolation
    COMMAND "${CMAKE_COMMAND}" -DAXK_SOURCE_ROOT=${AXK_REPOSITORY_ROOT}
            -P "${CMAKE_CURRENT_SOURCE_DIR}/cmake/CheckCrowIsolation.cmake"
  )
  set_tests_properties(Server.CrowIsolation PROPERTIES LABELS server)
endif()

install(TARGETS axklib_server RUNTIME DESTINATION "${CMAKE_INSTALL_BINDIR}" COMPONENT server)
install(FILES "${AXK_REPOSITORY_ROOT}/LICENSE"
        DESTINATION "${CMAKE_INSTALL_DATADIR}/licenses/axklib" COMPONENT server)
foreach(package crow asio hash-library icu openssl nlohmann-json libsndfile soxr utfcpp
                libflac libogg libvorbis opus fatfs)
  install(
    FILES "${VCPKG_INSTALLED_DIR}/${VCPKG_TARGET_TRIPLET}/share/${package}/copyright"
    DESTINATION "${CMAKE_INSTALL_DATADIR}/licenses/${package}"
    COMPONENT server
    OPTIONAL
  )
endforeach()
install(FILES "${AXK_SERVER_OPENAPI_PATH}"
        DESTINATION "${CMAKE_INSTALL_DATADIR}/axklib/server" COMPONENT server)
install(FILES "${AXK_REPOSITORY_ROOT}/docs/axklib/server.md"
        DESTINATION "${CMAKE_INSTALL_DATADIR}/doc/axklib" COMPONENT server)
if(AXK_SERVER_SBOM_FILE)
  install(FILES "${AXK_SERVER_SBOM_FILE}" DESTINATION "${CMAKE_INSTALL_DATADIR}/axklib"
          RENAME "axklib-server.spdx.json" COMPONENT server)
endif()
