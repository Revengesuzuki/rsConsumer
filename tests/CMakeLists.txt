add_executable(unit unit.cpp)
target_link_libraries(unit PRIVATE rsconsumer_core)
add_test(NAME unit COMMAND unit)
add_test(NAME names COMMAND ${CMAKE_COMMAND} -DROOT=${PROJECT_SOURCE_DIR} -P ${CMAKE_CURRENT_SOURCE_DIR}/names.cmake)

# Every case writes a small library, runs the real program on it and looks at
# the exit code and the kinds of findings.
add_executable(cases cases.cpp)
target_link_libraries(cases PRIVATE rsconsumer_core)
set(some_systems)
if(CMAKE_SYSTEM_NAME STREQUAL "Linux")
  # Elsewhere the file system usually ignores case and the package is found.
  list(APPEND some_systems wrong_config_name)
endif()
if(NOT WIN32)
  list(APPEND some_systems closed_pipe source_with_a_pipe package_registry healthy_makefiles prefix_by_link prefix_pc_files closed_output
    install_through_link install_folder_through_link install_through_two_links healthy_link_in_prefix)
else()
  list(APPEND some_systems package_registry_windows)
endif()
find_program(ninja ninja)
if(ninja)
  list(APPEND some_systems healthy_configs healthy_configs_debug healthy_own_config
    healthy_folder_per_config configs_macro_forgotten configs_macro_forgotten_debug configs_header_missing)
endif()
if(NOT MSVC)
  list(APPEND some_systems library_of_unknown_type named_library_lacks named_library_by_configuration
    c_header_of_cpp_library variables_and_private_library named_library_by_flag healthy_named_libraries named_library_split)
  # Visual Studio's compiler gives no finding for TOY_INT new; in a C header, see PLAN.md.
  list(APPEND some_systems type_forgotten_in_c_header)
endif()
if(WIN32)
  list(APPEND some_systems healthy_dll_by_hand dll_without_import_library dll_import_library_misspelled dll_not_installed healthy_window_program)
endif()
if(APPLE)
  list(APPEND some_systems healthy_framework healthy_framework_and_headers healthy_framework_headers_only_outside framework_without_headers
    healthy_plugin_bundle healthy_application healthy_application_with_plugins application_with_plugins_header_missing
    healthy_text_stub text_stub_too_late healthy_dylib_by_hand dylib_misspelled)
endif()
find_program(pkg_config NAMES pkg-config pkgconf)
if(pkg_config AND NOT MSVC)
  list(APPEND some_systems
    pc_healthy pc_healthy_alone pc_healthy_shared pc_and_previous pc_none pc_not_installed
    pc_wrong_folder pc_double_path pc_not_filled_in pc_copied pc_target_name pc_semicolons pc_unused_variable
    pc_undefined_variable pc_no_cflags pc_inner_folder pc_other_name pc_no_library_folder pc_no_libs
    pc_library_not_installed pc_undefined_symbols pc_private_library pc_macro pc_macro_alone pc_header_not_alone
    pc_requires_missing pc_requires_own pc_no_name pc_version pc_fixed_prefix pc_fixed_prefix_allowed
    pc_header_only pc_one_of_two pc_two pc_only_and_headers pc_odd_option pc_temp_folder_with_space pc_version_with_letter)
  if(CMAKE_SYSTEM_NAME STREQUAL "Linux")  # elsewhere every C program gets libm
    list(APPEND some_systems pc_c_library pc_c_library_private)
  endif()
else()
  message(STATUS "The tests of --pkg-config are left out")
endif()
if(CMAKE_GENERATOR MATCHES "Visual Studio")
  list(APPEND some_systems healthy_platform)
endif()
include(CheckCXXSourceCompiles)
set(CMAKE_REQUIRED_FLAGS -fsanitize=address)
check_cxx_source_compiles("int main() { return 0; }" have_sanitizer)
unset(CMAKE_REQUIRED_FLAGS)
if(have_sanitizer AND NOT MSVC)
  list(APPEND some_systems healthy_sanitizer)
endif()
set(CMAKE_REQUIRED_FLAGS --coverage)
check_cxx_source_compiles("int main() { return 0; }" have_coverage)
unset(CMAKE_REQUIRED_FLAGS)
if(have_coverage AND NOT MSVC)
  list(APPEND some_systems healthy_coverage healthy_coverage_release)
endif()
if(CMAKE_CXX_COMPILER_ID STREQUAL "GNU" AND CMAKE_SYSTEM_NAME STREQUAL "Linux")
  list(APPEND some_systems private_library_forgotten_lto)
endif()
if(CMAKE_SYSTEM_NAME STREQUAL "Linux")
  # What GNU's linker and ar do.
  list(APPEND some_systems thin_archive shared_library_left_behind shared_library_in_folder healthy_shared_in_folder
    shared_library_in_old_prefix shared_library_in_old_prefix_allowed
    shared_library_not_linked shared_library_not_linked_below dependency_of_a_dependency
    program_lacks_library program_library_in_folder program_library_in_old_prefix program_library_in_old_prefix_allowed
    plugin_lacks_library plugin_library_beside_it healthy_program_with_library healthy_library_in_lib healthy_program_by_script
    healthy_plugin_of_a_program
    c_library_lacks_libm named_libraries_in_wrong_order named_shared_library_lacks system_name_for_consumers)
  find_program(fortran gfortran)
  if(fortran)
    list(APPEND some_systems fortran_runtime)
  endif()
  if(ninja)
    list(APPEND some_systems configs_shared_left_behind)
  endif()
endif()
# The compilers that CMake can build modules with. It needs Ninja for that.
if(CMAKE_VERSION VERSION_GREATER_EQUAL 3.28 AND ninja AND
    (MSVC OR (CMAKE_CXX_COMPILER_ID STREQUAL "GNU" AND CMAKE_CXX_COMPILER_VERSION VERSION_GREATER_EQUAL 14) OR
     (CMAKE_CXX_COMPILER_ID STREQUAL "Clang" AND CMAKE_CXX_COMPILER_CLANG_SCAN_DEPS)))
  list(APPEND some_systems healthy_module_file_set module_file_set_needs_missing_header)
endif()
foreach(name IN ITEMS ${some_systems}
    programs_in_current_folder odd_text_configure odd_text_package link_to_a_folder_of_the_user
    healthy healthy_static_dependency healthy_header_only healthy_components
    healthy_overwrites_dir healthy_install_code healthy_unreached_umbrella
    healthy_destdir healthy_separate_option healthy_debug healthy_no_build_type healthy_own_build_type
    healthy_toolchain healthy_toolchain_option healthy_module healthy_module_with_header
    missing_header generated_header_missing generated_header_missing_by_name wrong_include_path private_header_missing
    forgotten_dependency find_module_not_installed dependency_not_here
    build_path_leak leak_in_skipped_branch source_header_leak fixed_prefix fixed_prefix_allowed fixed_prefix_in_config
    include_dir_missing no_include_dir_first_run wrong_config_folder package_in_nested_prefix
    broken_config config_without_targets no_config_file library_by_bare_name one_bad_target
    private_library_forgotten hook_for_the_user sibling_library_forgotten
    split_library other_export_set_forgotten header_of_a_source_left_behind
    no_header_installed only_header_not_installed
    documented_header_missing documented_header_has_namesake documented_header_forgotten macro_forgotten standard_forgotten header_left_behind
    folder_left_behind sandbox_is_private generated_header_documented
    static_build_only build_type_ignored
    path_in_comment path_in_macro split_library_private comment_after_include folder_named_like_header
    dependency_too_old module_dependency_too_old package_asks_for_newer_version macro_forgotten_in_c
    path_behind_a_hash module_needs_missing_header variable_without_headers variable_with_two_folders
    include_dir_in_variable variable_and_missing_header variable_with_old_prefix
    external_header adapter_same_name absolute_destination rename_leaves_prefix code_changes_prefix code_sets_destdir
    script_changes_prefix script_includes_change healthy_rename_and_scripts install_option_off no_package broken_build
    config_reads_build_folder folder_outside_the_package components_not_given package_without_targets
    target_does_not_build target_only_on_request helper_config_file
    library_gone_from_components_folder component_never_loaded optional_dependency_and_error dependency_not_here_by_hand
    header_refuses_users header_alone_refuses_users header_asks_for_macro
    component_named component_unknown component_unknown_no_default component_broken
    package_without_components nobody_knows_components prefix_two_builds prefix_two_versions odd_temp_folder
    healthy_letters letters_missing_header
    private_library_with_namesakes hooks_with_odd_names split_library_in_three
    documented_header_in_longer_name documented_headers_of_options documented_header_at_another_path header_renamed
    paths_that_do_no_harm include_leak_in_other_files module_in_cpp_file
    macros_of_six_targets precompiled_header_forgotten headers_alone_lack_a_macro old_prefix_in_config
    find_modules_not_installed find_module_not_installed_quiet find_module_without_path component_unknown_and_optional_module
    library_file_gone library_file_misspelled mistake_in_linked_target mistakes_in_two_targets
    mistake_in_another_package private_dependency_in_header public_dependency_in_header adapter_in_a_test both_builds_fail
    adapter_in_a_test_library dependency_in_user_flags private_dependency_in_unity_build
    dependency_in_expression headers_in_another_include_dir
    include_dir_without_headers relative_prefix_path relative_package_dir prefix_relative prefix_inner_folder
    other_package_misspelled private_dependency_with_component pkg_config_module_not_here pkg_config_module_not_here_3_20 pkg_config_target_forgotten
    header_left_behind_and_needed module_of_a_component component_with_dependency component_with_macro component_with_macro_named component_forgets_macro
    component_gives_headers component_has_other_half components_with_one_macro dependency_of_a_component
    dependency_of_a_component_named dependency_under_a_condition headers_of_a_broken_target
    export_sets_in_wrong_order healthy_two_export_sets other_package_not_looked_for dependency_forgets_its_own
    header_of_another_target healthy_folder_for_each_target
    healthy_target_by_function target_by_function_without_folder target_under_a_condition target_of_targets_by_function
    dependency_in_a_list dependency_in_a_list_named dependency_not_in_the_list dependency_components_in_a_list
    header_of_a_target_by_function header_of_a_target_by_function_named find_module_not_installed_in_function
    healthy_version_folder version_folder_not_given documented_header_with_version header_that_no_target_gives
    prefix_one_of_two_packages other_package_forgotten version_file_refuses
    headers_alone_component headers_alone_component_named headers_alone_component_fails
    object_library_lacks toolchain_with_own_root toolchain_replaces_prefix_path toolchain_asks_for_variable
    healthy_shared healthy_shared_debug healthy_debug_information healthy_plugin_exported healthy_shared_and_program healthy_plugin_by_hand
    healthy_program healthy_program_by_hand program_not_there program_in_old_prefix program_never_included
    healthy_program_with_plugins program_with_plugins_forgets program_with_plugins_header_missing program_with_exports_only plugin_not_there
    healthy_version_file healthy_version_beta version_file_only_the_number version_file_not_filled_in version_file_not_looked_for
    version_file_with_wrong_name version_file_in_wrong_order version_file_in_another_folder version_file_not_installed version_file_only_in_source healthy_version_file_twice
    second_find_package healthy_second_find_package function_in_wrong_folder function_file_not_installed
    function_names_missing_target healthy_functions healthy_function_conditions
    config_changes_flags config_changes_standard config_changes_in_another_folder config_drops_module_path config_adds_definitions healthy_config_polite
    config_refuses_newer_standard healthy_version_for_the_config
    language_without_compiler config_needs_c config_asks_for_c_compiler healthy_config_enables_c source_for_consumers_in_c
    package_with_programs_only target_by_function_in_old_prefix
    healthy_c_header macro_forgotten_in_c_header healthy_macro_in_c_header
    config_of_the_build_folder source_folder_in_an_option source_folder_in_a_variable
    dependency_at_a_full_path full_path_as_a_hint dependency_in_own_folder dependency_in_own_folder_included
    dependency_in_own_folder_not_loaded
    dependency_in_own_folder_by_prefix_path dependency_in_own_folder_asks_for_component component_next_to_a_forgotten_header
    dependency_installed_too dependency_brought_along_too_old dependency_in_own_folder_too_old dependency_in_own_folder_with_version
    component_header_used_inside own_header_next_to_a_component
    toolchain_names_a_dependency toolchain_names_a_dependency_in_cache
    bundled_dependency_of_a_component bundled_dependency_under_a_condition bundled_dependency_too_late prefix_other_copy_named
    healthy_subfolder_projects header_of_a_subfolder_has_namesake header_installed_in_another_folder
    subfolder_installs_no_header subfolder_only_for_the_linker readme_of_a_subfolder
    healthy_parts healthy_parts_named part_forgets_another part_works_by_way_of_toy parts_in_folder_of_toy
    parts_beside_toy part_looks_in_wrong_folder
    parts_in_folder_always_loaded part_named_in_a_condition parts_in_folder_not_found part_misspelled part_left_behind part_named_left_behind
    foreign_package_with_similar_name healthy_pc_file paths_in_pc_flags paths_in_pc_description pc_file_needs_another
    pc_file_left_behind pc_file_in_wrong_folder healthy_external_project external_project_header_missing
    external_project_macro_forgotten external_project_private_dependency
    healthy_c_library c_header_lacks_macro c_header_lacks_include c_part_left_behind hook_in_a_sample healthy_variables
    healthy_variable_for_headers variables_and_missing_header variable_with_bare_name search_for_foreign_library
    search_for_wrapped_library file_read_first_outside file_read_first_by_name healthy_long_name
    search_misspelled search_for_library_left_behind search_refuses_component search_result_not_checked
    component_left_out component_with_everything_left_out component_with_a_header_left_out
    subproject_healthy subproject_source_dir subproject_module_path subproject_include_directories
    subproject_private_folder subproject_header_only_forgets subproject_part_without_headers
    subproject_other_name subproject_builds_tests subproject_healthy_tests
    subproject_changes_settings subproject_forces_build_type subproject_common_name subproject_only subproject_top_level_target
    subproject_program_breaks subproject_standard subproject_macro subproject_does_not_configure
    subproject_does_not_build subproject_no_library subproject_writes subproject_c_library subproject_header_not_alone
    subproject_bundled subproject_shared_and_static subproject_with_prefix_option
    previous_healthy previous_and_installed previous_target_renamed previous_target_kept previous_header_moved
    previous_private_header previous_header_not_alone previous_header_breaks previous_header_broken_before
    previous_target_breaks previous_version_refused previous_version_always_refused previous_version_file_gone
    previous_version_lower previous_new_major previous_new_major_nothing_lost previous_new_major_accepts
    previous_zero_version previous_package_renamed previous_package_breaks previous_component
    previous_component_kept previous_components_not_read previous_target_of_a_component previous_variable
    previous_function previous_dependency previous_standard previous_private_target previous_pc_file previous_pc_file_new_major
    previous_does_not_build previous_did_not_work previous_not_a_folder previous_nothing_there
    previous_only_alone previous_and_subproject previous_relative_dependency previous_variables previous_variables_gone previous_dependency_not_here previous_inside_the_source previous_installed
    options json_is_of_the_user json_of_the_user_meanwhile json_of_an_earlier_run c_compiler_missing short_timeout unknown_generator keep
    headers_alone prefix_mode prefix_with_space source_untouched)
  add_test(NAME case.${name} COMMAND cases $<TARGET_FILE:rsconsumer> ${name})
  set_tests_properties(case.${name} PROPERTIES TIMEOUT 300)
endforeach()
